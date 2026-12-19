// The ZIP reader: unpacks an archive tests/test_core.py made with Python's zipfile and compares each file with the one it
// was made from. "test_zip <archive> <folder> <made from>" exits 0 when they agree; "test_zip <archive> --refused" exits
// 0 when the archive is refused as damaged.
#include "zip.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
static std::string file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const auto archive = file(argv[1]);
    if (std::string(argv[2]) == "--refused") {
        try {
            core::zip::unpack(archive, fs::path(argv[1]).parent_path() / "refused");
        } catch (const core::zip::Damaged& e) {
            std::printf("refused: %s\n", e.what());
            return 0;
        }
        return 1;
    }
    const fs::path folder = argv[2], source = argv[3];
    core::zip::unpack(archive, folder);
    int files = 0, wrong = 0;
    for (auto& e : fs::recursive_directory_iterator(source)) {
        if (!e.is_regular_file()) continue;
        ++files;
        auto there = folder / fs::relative(e.path(), source);
        if (file(e.path()) != file(there)) { std::fprintf(stderr, "differs: %s\n", there.string().c_str()); ++wrong; }
    }
    const char text[] = "123456789";
    if (core::zip::crc32(text, 9) != 0xCBF43926u) ++wrong;
    std::printf("%d files, %d wrong\n", files, wrong);
    return wrong ? 1 : 0;
}
