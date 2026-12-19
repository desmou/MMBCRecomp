// Reading the launcher's embedded files: a ZIP archive (stored or deflated members, no ZIP64), checked member by member.
// Both launchers unpack it into local's Source/<16 digits> with this; nothing else is needed (no zlib).
#pragma once
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace core::zip {
namespace fs = std::filesystem;

struct Damaged : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Member {
    std::string name;            // as the archive has it: forward slashes, UTF-8
    uint32_t crc = 0, size = 0, packed = 0, offset = 0;
    uint16_t method = 0;         // 0 stored, 8 deflated
    bool folder = false;
};

uint32_t crc32(const void* data, size_t size, uint32_t crc = 0);
// RFC 1951: the raw deflate stream's bytes, which must come to `size`.
std::vector<uint8_t> inflate(const uint8_t* data, size_t size, size_t expected);

// The archive's members, read from its central directory. Names that could reach outside the folder they are unpacked
// into (absolute, .., a drive, a backslash) or have characters Windows refuses throw Damaged.
std::vector<Member> members(std::string_view archive);
// One member's bytes, checked against its CRC.
std::vector<uint8_t> read(std::string_view archive, const Member&);
// Every member below `folder`, which must not exist yet (the caller renames it into place once it is whole).
// A member over `largest` bytes throws Damaged.
void unpack(std::string_view archive, const fs::path& folder, uint32_t largest = 64u << 20);
}
