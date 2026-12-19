#include "zip.h"
#include <array>
#include <cstring>
#include <fstream>

namespace core::zip {
namespace {
uint16_t u16(std::string_view a, size_t at) {
    if (at + 2 > a.size()) throw Damaged("The archive ends too soon.");
    return static_cast<uint16_t>(static_cast<uint8_t>(a[at]) | static_cast<uint8_t>(a[at + 1]) << 8);
}
uint32_t u32(std::string_view a, size_t at) { return u16(a, at) | static_cast<uint32_t>(u16(a, at + 2)) << 16; }

const std::array<uint32_t, 256> crc_table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t n = 0; n < 256; ++n) {
        uint32_t c = n;
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        t[n] = c;
    }
    return t;
}();

// Deflate, as RFC 1951 says: bits from the least significant first, Huffman codes from canonical lengths.
struct Bits {
    const uint8_t* data;
    size_t size, pos = 0;
    uint32_t buffer = 0;
    int count = 0;
    uint32_t take(int n) {
        while (count < n) {
            if (pos >= size) throw Damaged("A packed file ends too soon.");
            buffer |= static_cast<uint32_t>(data[pos++]) << count;
            count += 8;
        }
        uint32_t v = buffer & ((1u << n) - 1);
        buffer >>= n;
        count -= n;
        return v;
    }
};
struct Huffman {
    std::array<uint16_t, 16> counts{};
    std::array<uint16_t, 320> symbols{};
    void build(const uint8_t* lengths, int n) {
        counts.fill(0);
        for (int i = 0; i < n; ++i) ++counts[lengths[i]];
        counts[0] = 0;
        int left = 1;  // codes not yet used; a table that uses more than there are is wrong
        for (int len = 1; len < 16; ++len) {
            left = left * 2 - counts[len];
            if (left < 0) throw Damaged("A packed file has a wrong code table.");
        }
        std::array<uint16_t, 16> next{};
        uint16_t sum = 0;
        for (int len = 1; len < 16; ++len) { next[len] = sum; sum = static_cast<uint16_t>(sum + counts[len]); }
        for (int i = 0; i < n; ++i)
            if (lengths[i]) symbols[next[lengths[i]]++] = static_cast<uint16_t>(i);
    }
    int decode(Bits& b) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= static_cast<int>(b.take(1));
            const int count = counts[len];
            if (code - count < first) return symbols[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        throw Damaged("A packed file has a code that is not in its table.");
    }
};
const uint16_t length_base[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t length_extra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t distance_base[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
                                  2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t distance_extra[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void codes(Bits& b, std::vector<uint8_t>& out, const Huffman& lit, const Huffman& dist, size_t expected) {
    for (;;) {
        int sym = lit.decode(b);
        if (sym < 256) {
            if (out.size() >= expected) throw Damaged("A packed file is longer than it says.");
            out.push_back(static_cast<uint8_t>(sym));
        } else if (sym == 256) {
            return;
        } else {
            sym -= 257;
            if (sym >= 29) throw Damaged("A packed file has a wrong length.");
            size_t len = length_base[sym] + b.take(length_extra[sym]);
            int d = dist.decode(b);
            if (d >= 30) throw Damaged("A packed file has a wrong distance.");
            size_t back = distance_base[d] + b.take(distance_extra[d]);
            if (back > out.size()) throw Damaged("A packed file reaches back before its start.");
            if (out.size() + len > expected) throw Damaged("A packed file is longer than it says.");
            size_t from = out.size() - back;
            for (size_t i = 0; i < len; ++i) out.push_back(out[from + i]);
        }
    }
}

bool safe_name(const std::string& name) {
    if (name.empty() || name.size() > 400 || name[0] == '/' || name.find('\\') != std::string::npos || name.find(':') != std::string::npos)
        return false;
    for (unsigned char c : name)
        if (c < 32 || std::strchr("<>\"|?*", c)) return false;
    size_t from = 0;
    while (from <= name.size()) {
        auto slash = name.find('/', from);
        auto part = name.substr(from, slash == std::string::npos ? std::string::npos : slash - from);
        if (part == ".." || part == "." || (part.empty() && slash != std::string::npos && slash + 1 != name.size())) return false;
        if (!part.empty() && (part.back() == ' ' || part.back() == '.')) return false;
        if (slash == std::string::npos) break;
        from = slash + 1;
    }
    return true;
}
}

uint32_t crc32(const void* data, size_t size, uint32_t crc) {
    crc = ~crc;
    auto p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) crc = crc_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

std::vector<uint8_t> inflate(const uint8_t* data, size_t size, size_t expected) {
    std::vector<uint8_t> out;
    out.reserve(expected);
    Bits b{data, size};
    bool last = false;
    while (!last) {
        last = b.take(1);
        const uint32_t type = b.take(2);
        if (type == 0) {
            b.buffer = 0;
            b.count = 0;
            if (b.pos + 4 > size) throw Damaged("A packed file ends too soon.");
            const uint16_t len = static_cast<uint16_t>(data[b.pos] | data[b.pos + 1] << 8);
            const uint16_t nlen = static_cast<uint16_t>(data[b.pos + 2] | data[b.pos + 3] << 8);
            b.pos += 4;
            if (len != static_cast<uint16_t>(~nlen) || b.pos + len > size || out.size() + len > expected)
                throw Damaged("A packed file has a wrong stored block.");
            out.insert(out.end(), data + b.pos, data + b.pos + len);
            b.pos += len;
        } else if (type == 1) {
            uint8_t lengths[320];
            int i = 0;
            for (; i < 144; ++i) lengths[i] = 8;
            for (; i < 256; ++i) lengths[i] = 9;
            for (; i < 280; ++i) lengths[i] = 7;
            for (; i < 288; ++i) lengths[i] = 8;
            Huffman lit, dist;
            lit.build(lengths, 288);
            uint8_t d[30];
            std::memset(d, 5, sizeof d);
            dist.build(d, 30);
            codes(b, out, lit, dist, expected);
        } else if (type == 2) {
            const int hlit = static_cast<int>(b.take(5)) + 257, hdist = static_cast<int>(b.take(5)) + 1, hclen = static_cast<int>(b.take(4)) + 4;
            static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            uint8_t code_lengths[19]{};
            for (int i = 0; i < hclen; ++i) code_lengths[order[i]] = static_cast<uint8_t>(b.take(3));
            Huffman lens;
            lens.build(code_lengths, 19);
            uint8_t lengths[320]{};
            for (int i = 0; i < hlit + hdist;) {
                int sym = lens.decode(b);
                if (sym < 16) { lengths[i++] = static_cast<uint8_t>(sym); continue; }
                int repeat = 0;
                uint8_t value = 0;
                if (sym == 16) {
                    if (!i) throw Damaged("A packed file repeats nothing.");
                    value = lengths[i - 1];
                    repeat = 3 + static_cast<int>(b.take(2));
                } else if (sym == 17) {
                    repeat = 3 + static_cast<int>(b.take(3));
                } else {
                    repeat = 11 + static_cast<int>(b.take(7));
                }
                if (i + repeat > hlit + hdist) throw Damaged("A packed file has too many code lengths.");
                while (repeat--) lengths[i++] = value;
            }
            if (!lengths[256]) throw Damaged("A packed file has no end code.");
            Huffman lit, dist;
            lit.build(lengths, hlit);
            dist.build(lengths + hlit, hdist);
            codes(b, out, lit, dist, expected);
        } else {
            throw Damaged("A packed file has a wrong block.");
        }
    }
    if (out.size() != expected) throw Damaged("A packed file is shorter than it says.");
    return out;
}

std::vector<Member> members(std::string_view a) {
    if (a.size() < 22) throw Damaged("The archive is too short.");
    size_t end = a.size() - 22;
    for (;;) {
        if (u32(a, end) == 0x06054b50) break;
        if (end == 0 || a.size() - end > 22 + 65535) throw Damaged("The archive has no directory.");
        --end;
    }
    const uint16_t count = u16(a, end + 10);
    size_t at = u32(a, end + 16);
    std::vector<Member> out;
    for (uint16_t i = 0; i < count; ++i) {
        if (u32(a, at) != 0x02014b50) throw Damaged("The archive's directory is damaged.");
        Member m;
        const uint16_t flags = u16(a, at + 8);
        m.method = u16(a, at + 10);
        m.crc = u32(a, at + 16);
        m.packed = u32(a, at + 20);
        m.size = u32(a, at + 24);
        const uint16_t name_len = u16(a, at + 28), extra = u16(a, at + 30), comment = u16(a, at + 32);
        m.offset = u32(a, at + 42);
        if (at + 46 + name_len > a.size()) throw Damaged("The archive's directory is damaged.");
        m.name = std::string(a.substr(at + 46, name_len));
        if (flags & 1) throw Damaged("The archive is encrypted.");
        if (m.method != 0 && m.method != 8) throw Damaged("The archive uses a way of packing the launcher does not read.");
        m.folder = !m.name.empty() && m.name.back() == '/';
        if (!safe_name(m.name)) throw Damaged("The archive names a file outside its folder: " + m.name);
        out.push_back(m);
        at += 46 + name_len + extra + comment;
    }
    return out;
}

std::vector<uint8_t> read(std::string_view a, const Member& m) {
    if (u32(a, m.offset) != 0x04034b50) throw Damaged("The archive's member is damaged: " + m.name);
    const size_t data = m.offset + 30 + u16(a, m.offset + 26) + u16(a, m.offset + 28);
    if (data + m.packed > a.size()) throw Damaged("The archive ends too soon: " + m.name);
    auto start = reinterpret_cast<const uint8_t*>(a.data()) + data;
    std::vector<uint8_t> bytes = m.method == 0 ? std::vector<uint8_t>(start, start + m.packed) : inflate(start, m.packed, m.size);
    if (bytes.size() != m.size || crc32(bytes.data(), bytes.size()) != m.crc) throw Damaged("The archive's member is damaged: " + m.name);
    return bytes;
}

void unpack(std::string_view archive, const fs::path& folder, uint32_t largest) {
    auto list = members(archive);
    fs::create_directories(folder);
    for (const auto& m : list) {
        auto target = folder / fs::path(std::u8string(m.name.begin(), m.name.end()));
        if (m.folder) { fs::create_directories(target); continue; }
        if (m.size > largest) throw Damaged("The archive's member is too large: " + m.name);
        auto bytes = read(archive, m);
        fs::create_directories(target.parent_path());
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out.flush()) throw std::runtime_error("Could not write " + m.name);
    }
}
}
