// Linux: symbolic links, and renames that tell another file system from a file that cannot be moved.
#include "move.h"
#include <cerrno>
#include <cstdio>
#include <system_error>
#include <unistd.h>

namespace core::system {
void link_folder(const fs::path& at, const fs::path& target) {
    std::error_code ec;
    fs::create_directory_symlink(fs::absolute(target), at, ec);
    if (ec) throw Busy(at);
}

bool is_link(const fs::path& at) {
    std::error_code ec;
    return fs::is_symlink(fs::symlink_status(at, ec));
}

void remove_link(const fs::path& at) {
    if (::unlink(at.c_str()) != 0) throw Busy(at);
}

bool rename(const fs::path& from, const fs::path& to, bool& across) {
    across = false;
    if (std::rename(from.c_str(), to.c_str()) == 0) return true;
    if (errno == EXDEV) {
        across = true;
        return false;
    }
    throw Busy(from);
}
}
