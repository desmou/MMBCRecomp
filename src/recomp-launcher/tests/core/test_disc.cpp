// Disc images that tests/test_core.py makes (discs()), read back: "test_disc <folder>".
#include "disc.h"
#include <cstdio>
#include <string>

namespace fs = std::filesystem;
using namespace core::disc;
static int checks = 0, failed = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failed; std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const fs::path d = argv[1];
    auto id = identify(d / "saturn/Game (Disc 1).cue");
    CHECK(id.console == "saturn" && id.product == "T-9999H" && id.version == "V1.001" && id.number == 1 && id.count == 4);
    CHECK(id.title == "EXAMPLE QUEST");
    auto t = track(d / "saturn/Game (Disc 1).cue");
    CHECK(t && t->sector == 2352 && t->data == 16 && t->start == 0 && t->file.filename() == "Game (Disc 1).bin");
    CHECK(identify(d / "saturn/Game (Disc 2).iso").number == 2);
    CHECK(identify(d / "saturn/inside/Game (Disc 3).cue").number == 3);
    CHECK(identify(d / "beside/Game (Disc 4).mds").number == 4);
    CHECK(identify(d / "saturn/Other.iso").product == "T-9997G");
    id = identify(d / "ps2/game.iso");
    CHECK(id.console == "ps2" && id.product == "TEST-12345" && id.version == "1.00");
    id = identify(d / "ps1/movies.cue");
    CHECK(id.console == "ps1" && id.product == "TSTP-99999");
    t = track(d / "ps1/movies.cue");
    CHECK(t && t->data == 24 && t->start == 2352 * 150);  // a pregap before INDEX 01
    CHECK(identify(d / "ps1/lower.cue").product == "TSTP-99999");  // FILE in other case than on disk
    CHECK(identify(d / "saturn/game.chd").console.empty() && !track(d / "saturn/game.chd"));
    CHECK(identify(d / "saturn/missing.cue").console.empty());
    CHECK(system_cnf("BOOT2 = cdrom0:\\ABCD_123.45;1\r\nVER=1.01").product == "ABCD-12345");
    CHECK(system_cnf("BOOT = cdrom:ABCE_000.01;1").console == "ps1");

    const std::string formats[] = {"cue", "iso", "mds", "chd"};
    auto list = beside(d / "saturn/Game (Disc 1).cue", formats);
    // Its folder (5), the folder inside it, then the folders beside it: beside, elsewhere, ps1 (2), ps2.
    CHECK(list.size() == 11 && list.front().filename() == "Game (Disc 1).cue" && list[5].filename() == "Game (Disc 3).cue" &&
          list[6].filename() == "Game (Disc 4).mds" && list.back().filename() == "game.iso");
    const Want four[] = {{"disc1", {}, 1}, {"disc2", {}, 2}, {"disc3", {}, 3}, {"disc4", {}, 4}};
    auto placed = place(d / "saturn/Game (Disc 2).iso", four, {}, formats);
    CHECK(placed.size() == 4);
    if (placed.size() == 4) {
        CHECK(placed[0].name == "disc1" && placed[0].image.filename() == "Game (Disc 1).cue");
        CHECK(placed[1].name == "disc2" && placed[1].image.filename() == "Game (Disc 2).iso");
        CHECK(placed[2].image.filename() == "Game (Disc 3).cue" && placed[3].image.filename() == "Game (Disc 4).mds");
    }
    // A disc chosen by hand goes first; one of another game is left out.
    const fs::path hand[] = {d / "elsewhere/Game (Disc 3) copy.iso", d / "saturn/Other.iso"};
    placed = place(d / "saturn/Game (Disc 1).cue", four, hand, formats);
    CHECK(placed.size() == 4 && placed[2].by_hand && placed[2].image.filename() == "Game (Disc 3) copy.iso");
    // Other games' discs by their product (a PlayStation disc beside a Saturn game's); an unreadable chosen image still
    // takes the first place.
    const Want kinds[] = {{"game", {"T-9999H"}, 0}, {"movies", {"TSTP-99999"}, 0}, {"voices", {"T-9998G"}, 0}};
    const fs::path ps1[] = {d / "ps1/movies.cue"};
    placed = place(d / "saturn/Game (Disc 1).cue", kinds, ps1, formats);
    CHECK(placed.size() == 2 && placed[1].name == "movies");
    placed = place(d / "saturn/game.chd", kinds, {}, formats);
    CHECK(!placed.empty() && placed[0].name == "game" && placed[0].image.filename() == "game.chd");
    std::printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
