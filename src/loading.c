/*
 * Resident loading for Mega Man Battle & Chase (SLES-00766, PAL).
 *
 * The game reads every data file through one loader (PAL ROCKBC.EXE):
 *
 *   FUN_8001dfa0(index, dest) / FUN_8001dfec(index, dest)   start / load-and-wait
 *   FUN_8001e0d0  per-frame task, state byte 0x800BD8C8:
 *       0  look up LBA and size in the file table (0x8009F4A8, 12-byte entries)
 *       1  CdControl(Setloc)
 *       2  CdRead((size + 0x7FF) >> 11, dest, 0x80)     PsyQ libcd, FUN_8008db10
 *       3  CdReadSync(1): 0 -> done (0x801371BC = 1), -1 -> retry from 1
 *
 * libcd's CdRead keeps its state at 0x800B845C..0x800B8484 and copies each
 * sector in its DataReady callback FUN_8008d714 (whole-sector mode 0xA0: a
 * 12-byte header checked against the expected position, then 2048 bytes).
 * When the count reaches zero that callback restores the saved callbacks,
 * sends CdControlB(Pause) and calls the user read callback.
 *
 * The adapter has two halves. At the end of libcd's CD interrupt dispatcher
 * (after the real ReadN acknowledgement has been handled, before any sector
 * arrives) it asks the shared resident store to deliver the whole file:
 * psx_mod_resident_cd_read() accepts only in exactly that state, writes the
 * verified sectors through the CD-DMA RAM path and leaves the last sector in
 * the drive buffer; the adapter sets libcd to "one sector left, at the last
 * position". (The loader task itself polls only once a frame, by which time
 * the drive has already delivered sectors.) On the task's next run, its entry
 * hook runs the game's own DataReady callback once: it
 * re-reads that last sector, checks its header, copies it, and does the
 * original completion (callbacks restored, Pause sent and acknowledged by the
 * controller, user callback). The task's own CdReadSync then returns 0 and it
 * finishes as it always does. XA streams, the game's decompression and every
 * consumer of the data are untouched.
 *
 * Declines (the original drive read continues, nothing changed) when the
 * loader or libcd code differs from stock, the file is not a stock catalogued
 * data file, a sector has already arrived, or the controller is not in the
 * exact just-acknowledged state the helper requires.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "mod_plugins.h"
#include "mod_resident.h"
#include "loading_files.h"

#define PLUGIN_ID      "sles-00766.loading"

#define TASK_ENTRY     0x8001E0D0u
#define TASK_STATE     0x800BD8C8u   /* byte */
#define TASK_LBA       0x800BD8ACu   /* file table entry copy: LBA, size */
#define TASK_SIZE      0x800BD8B0u
#define TASK_DEST      0x801371C0u

#define CD_NSECTORS    0x800B845Cu
#define CD_BUF         0x800B8460u
#define CD_PTR         0x800B8464u
#define CD_MODE        0x800B8468u
#define CD_WORDS       0x800B846Cu
#define CD_REMAINING   0x800B8470u
#define CD_POS         0x800B847Cu
#define CD_READY_CB    0x800B850Cu
#define CD_READY_FN    0x8008D714u
#define CD_READY_RESULT 0x800CE520u
#define CD_DATA_READY  1u
#define CD_IO_INDEX_PTR   0x800B87CCu   /* libcd: -> 0x1F801800 */
#define CD_IO_REQUEST_PTR 0x800B87D8u   /* libcd: -> 0x1F801803 */
#define CD_IRQ_DONE    0x8008FB64u   /* lw ra,0x1C(sp) in FUN_8008faa0 */
#define CD_IRQ_DONE_WORD 0x8FBF001Cu

/* Loader (FUN_8001df38..FUN_8001e280), libcd read (FUN_8008d714..FUN_8008dce4),
 * libcd's CD interrupt dispatcher (FUN_8008faa0) and the file table, as on the
 * original disc. */
static const PSXResidentRange kContract[] = {
    {0x8001DF38u, 0x8001E280u},
    {0x8008D714u, 0x8008DCE4u},
    {0x8008FAA0u, 0x8008FB80u},
    {0x8009F4A8u, 0x8009F4A8u + 328u * 12u},
};
#define CONTRACT_SHA "032709abd53e6f6f72868a7a933d44dec046986699e1b5adff5dd9f2ae9a02ea"

static const PSXResidentPack* s_pack;
static uint32_t s_tried_lba = 0xFFFFFFFFu;   /* one decline record per read */

/* A file delivered from the interrupt hook, waiting for the task to run the
 * game's own completion. Host-only: a savestate or reset clears it, and libcd's
 * own no-progress timeout then retries the read from the drive. */
typedef struct {
    int      active;
    uint32_t lba, nsec, dest, file;
} Pending;
static Pending s_pending;

/* MMBC_LOADING_LOG=1 prints each decision to stderr. */
static int log_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("MMBC_LOADING_LOG"); on = e && *e == '1'; }
    return on;
}
#define LOGF(...) do { if (log_on()) { fprintf(stderr, "[loading] " __VA_ARGS__); fflush(stderr); } } while (0)

static void on_activate(void)
{
    static const PSXResidentSpec spec = {
        sizeof(PSXResidentSpec), "MegaManBattleChaseRecomp", "mmbc-loading-1",
        kFiles, MMBC_FILE_COUNT, PSX_RESIDENT_REQUIRE_STOCK, 0, 0, 0, 0};
    s_pack = psx_resident_prepare(&spec);
    s_tried_lba = 0xFFFFFFFFu;
    s_pending.active = 0;
}

static void forget(void)
{
    s_tried_lba = 0xFFFFFFFFu;
    s_pending.active = 0;
}

static void decline(uint32_t lba, uint32_t bytes)
{
    if (s_tried_lba == lba) return;
    s_tried_lba = lba;
    psx_resident_record("mmbc.cdread", UINT32_MAX, lba, bytes, 0);
}

/* End of libcd's CD interrupt dispatcher (FUN_8008faa0, before its epilogue):
 * every pending CD interrupt, including the ReadN acknowledgement, has been
 * handled and acknowledged. Deliver the file if no sector has arrived yet. */
static void on_cd_irq_done(struct CPUState* cpu, uint32_t address)
{
    (void)cpu; (void)address;
    if (!s_pack || s_pending.active) return;
    const uint8_t state = psx_mod_read_byte(TASK_STATE);
    LOGF("irq state %u lba %u nsec %u rem %u ptr %08x buf %08x mode %x words %x pos %u cb %08x\n",
         state, psx_mod_read_word(TASK_LBA), psx_mod_read_word(CD_NSECTORS),
         psx_mod_read_word(CD_REMAINING), psx_mod_read_word(CD_PTR), psx_mod_read_word(CD_BUF),
         psx_mod_read_word(CD_MODE), psx_mod_read_word(CD_WORDS), psx_mod_read_word(CD_POS),
         psx_mod_read_word(CD_READY_CB));
    if (state != 2 && state != 3) return;

    const uint32_t nsec = psx_mod_read_word(CD_NSECTORS);
    const uint32_t dest = psx_mod_read_word(CD_BUF);
    const uint32_t lba = psx_mod_read_word(TASK_LBA);
    const uint32_t size = psx_mod_read_word(TASK_SIZE);

    /* libcd must hold exactly this task's read, with no sector taken yet. */
    if (!nsec || nsec != (size + 0x7FFu) >> 11 ||
        dest != psx_mod_read_word(TASK_DEST) ||
        psx_mod_read_word(CD_REMAINING) != nsec ||
        psx_mod_read_word(CD_PTR) != dest ||
        psx_mod_read_word(CD_MODE) != 0xA0u ||
        psx_mod_read_word(CD_WORDS) != 0x200u ||
        psx_mod_read_word(CD_POS) != lba ||
        psx_mod_read_word(CD_READY_CB) != CD_READY_FN)
        return;
    if (s_tried_lba == lba) return;   /* already declined this read */

    uint32_t file = UINT32_MAX;
    const uint8_t* data = psx_resident_find_lba(s_pack, lba, nsec * 2048u, &file);
    if (!data || !psx_resident_file_stock(s_pack, file) ||
        !psx_resident_guest_ranges_match(kContract,
            sizeof kContract / sizeof kContract[0], CONTRACT_SHA)) {
        decline(lba, nsec * 2048u);
        return;
    }
    /* Not this interrupt (Setloc's, or the ReadN acknowledgement still to
     * come) or the controller is busy: nothing changed, try the next one. */
    if (!psx_mod_resident_cd_read(dest, data, lba, nsec)) {
        LOGF("  helper declined lba %u\n", lba);
        return;
    }
    LOGF("  delivered lba %u (%u sectors) -> %08x\n", lba, nsec, dest);

    /* One sector left, the last one, at its own position. */
    psx_mod_write_word(CD_REMAINING, 1u);
    psx_mod_write_word(CD_PTR, dest + (nsec - 1u) * 2048u);
    psx_mod_write_word(CD_POS, lba + nsec - 1u);
    s_pending.active = 1;
    s_pending.lba = lba;
    s_pending.nsec = nsec;
    s_pending.dest = dest;
    s_pending.file = file;
}

/* Loader task entry: finish a delivered file with the game's own DataReady
 * callback, which re-reads the last sector from the drive buffer, checks its
 * header, copies it, restores the callbacks, sends Pause and calls the user
 * callback. The task body then sees CdReadSync() == 0 and completes. */
static void on_task(struct CPUState* cpu, uint32_t address)
{
    (void)address;
    const uint8_t state = psx_mod_read_byte(TASK_STATE);
    if (state != 2 && state != 3) s_tried_lba = 0xFFFFFFFFu;
    if (!s_pending.active) return;
    s_pending.active = 0;
    if (state != 3 ||
        psx_mod_read_word(CD_REMAINING) != 1u ||
        psx_mod_read_word(CD_PTR) != s_pending.dest + (s_pending.nsec - 1u) * 2048u ||
        psx_mod_read_word(CD_POS) != s_pending.lba + s_pending.nsec - 1u ||
        psx_mod_read_word(CD_READY_CB) != CD_READY_FN) {
        /* Not as left: libcd's timeout retries the read from the drive. */
        psx_resident_record("mmbc.cdread", s_pending.file, s_pending.lba,
                            s_pending.nsec * 2048u, 0);
        return;
    }
    const uint32_t io_index = psx_mod_read_word(CD_IO_INDEX_PTR);
    const uint32_t io_request = psx_mod_read_word(CD_IO_REQUEST_PTR);
    if ((io_index & 0x1FFFFFFFu) != 0x1F801800u ||
        (io_request & 0x1FFFFFFFu) != 0x1F801803u) {
        psx_resident_record("mmbc.cdread", s_pending.file, s_pending.lba,
                            s_pending.nsec * 2048u, 0);
        return;
    }
    /* What libcd's interrupt handler does for each DataReady before calling
     * the callback (FUN_8008e480, case 1): register index 0, request register
     * 0. CdGetSector's own BFRD write then reloads the retained last sector. */
    psx_mod_write_byte(io_index, 0);
    psx_mod_write_byte(io_request, 0);
    psx_mod_call_guest(cpu, CD_READY_FN, TASK_ENTRY, CD_DATA_READY,
                       CD_READY_RESULT, 0, 0);
    LOGF("  completed lba %u, remaining %u\n", s_pending.lba,
         psx_mod_read_word(CD_REMAINING));
    psx_resident_record("mmbc.cdread", s_pending.file, s_pending.lba,
                        s_pending.nsec * 2048u, 1);
}

PSX_MOD_CONSTRUCTOR(mmbc_register_loading) {
    (void)psx_mod_register_activation_plugin(PLUGIN_ID, on_activate);
    (void)psx_mod_register_function_entry_plugin(PLUGIN_ID, TASK_ENTRY, on_task);
    (void)psx_mod_register_instruction_plugin(PLUGIN_ID, CD_IRQ_DONE,
                                              CD_IRQ_DONE_WORD, on_cd_irq_done);
    (void)psx_mod_register_savestate_plugin(PLUGIN_ID, forget);
    (void)psx_mod_register_session_reset_plugin(PLUGIN_ID, forget);
}
