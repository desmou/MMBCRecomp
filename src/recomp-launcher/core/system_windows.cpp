// Windows: folder junctions (no administrator needed), and renames that tell another drive from a file in use.
#define WIN32_LEAN_AND_MEAN
#include "move.h"
#include <windows.h>
#include <winioctl.h>
#include <system_error>
#include <vector>

namespace core::system {
namespace {
struct Handle {
    HANDLE h;
    ~Handle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
std::wstring full(const fs::path& path) {
    auto text = fs::absolute(path).lexically_normal().wstring();
    for (auto& c : text) if (c == L'/') c = L'\\';
    while (text.size() > 3 && text.back() == L'\\') text.pop_back();
    return text;
}
}

void link_folder(const fs::path& at, const fs::path& target) {
    std::error_code ec;
    fs::create_directory(at, ec);
    if (ec || !fs::is_empty(at, ec)) throw Busy(at);
    Handle file{CreateFileW(full(at).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (file.h == INVALID_HANDLE_VALUE) throw Busy(at);
    const std::wstring print = full(target), substitute = L"\\??\\" + print;
    const WORD sub_bytes = static_cast<WORD>(substitute.size() * sizeof(wchar_t));
    const WORD print_bytes = static_cast<WORD>(print.size() * sizeof(wchar_t));
    // REPARSE_DATA_BUFFER for a mount point: tag, length, reserved, then four offsets and the two names, each ended by
    // a zero.
    const size_t names = sub_bytes + sizeof(wchar_t) + print_bytes + sizeof(wchar_t);
    std::vector<BYTE> buffer(8 + 8 + names);
    auto word = [&](size_t at_byte, WORD value) { memcpy(buffer.data() + at_byte, &value, sizeof value); };
    const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
    memcpy(buffer.data(), &tag, sizeof tag);
    word(4, static_cast<WORD>(8 + names));
    word(6, 0);
    word(8, 0);
    word(10, sub_bytes);
    word(12, static_cast<WORD>(sub_bytes + sizeof(wchar_t)));
    word(14, print_bytes);
    memcpy(buffer.data() + 16, substitute.c_str(), sub_bytes + sizeof(wchar_t));
    memcpy(buffer.data() + 16 + sub_bytes + sizeof(wchar_t), print.c_str(), print_bytes + sizeof(wchar_t));
    DWORD returned = 0;
    if (!DeviceIoControl(file.h, FSCTL_SET_REPARSE_POINT, buffer.data(), static_cast<DWORD>(buffer.size()), nullptr, 0,
                         &returned, nullptr)) {
        CloseHandle(file.h);
        file.h = INVALID_HANDLE_VALUE;
        RemoveDirectoryW(full(at).c_str());
        throw Busy(at);
    }
}

bool is_link(const fs::path& at) {
    const DWORD attributes = GetFileAttributesW(full(at).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

void remove_link(const fs::path& at) {
    // RemoveDirectory on a junction removes the junction, never what it leads to.
    if (!RemoveDirectoryW(full(at).c_str()) && !DeleteFileW(full(at).c_str())) throw Busy(at);
}

bool rename(const fs::path& from, const fs::path& to, bool& across) {
    across = false;
    if (MoveFileExW(full(from).c_str(), full(to).c_str(), MOVEFILE_WRITE_THROUGH)) return true;
    if (GetLastError() == ERROR_NOT_SAME_DEVICE) {
        across = true;
        return false;
    }
    throw Busy(from);
}
}
