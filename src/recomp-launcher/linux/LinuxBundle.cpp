// SPDX-License-Identifier: GPL-3.0-only
#include "LinuxBundle.h"
#include "channel.h"
#include "game_linux.h"
#include "linux_assets.h"
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace bundle {
fs::path executable() {
    std::error_code ec;
    const fs::path self = fs::read_symlink("/proc/self/exe", ec);
    if (ec || self.empty()) throw std::runtime_error("Linux could not locate the launcher.");
    return self;
}

std::string carried() {
    const char* const broken = "This launcher's embedded files are damaged. Download it again.";
    std::ifstream self(executable(), std::ios::binary | std::ios::ate);
    if (!self) throw std::runtime_error("The launcher could not read its own file.");
    const auto end = static_cast<uint64_t>(self.tellg());
    constexpr char mark[] = LAUNCHER_TAIL;
    static_assert(sizeof(mark) == 9, "the tail mark is 8 letters");
    unsigned char tail[16];
    if (end < 16 || !self.seekg(std::streamoff(end - 16)) || !self.read(reinterpret_cast<char*>(tail), 16) ||
        std::memcmp(tail + 8, mark, 8) != 0)
        throw std::runtime_error("This launcher is missing its embedded files. Download it again.");
    uint64_t size = 0;
    for (int i = 7; i >= 0; --i) size = size << 8 | tail[i];
    if (size < 22 || size > end - 16 || size > (512u << 20)) throw std::runtime_error(broken);
    std::string zip(size_t(size), '\0');
    if (!self.seekg(std::streamoff(end - 16 - size)) || !self.read(zip.data(), std::streamsize(size)))
        throw std::runtime_error(broken);
    return zip;
}

fs::path on_path(const std::string& name) {
    const char* value = std::getenv("PATH");
    const std::string list = value ? value : "/usr/local/bin:/usr/bin:/bin";
    size_t start = 0;
    while (start <= list.size()) {
        size_t end = list.find(':', start);
        if (end == std::string::npos) end = list.size();
        const fs::path candidate = fs::path(list.substr(start, end - start)) / name;
        if (end > start && access(candidate.c_str(), X_OK) == 0) return candidate;
        start = end + 1;
    }
    return {};
}

namespace {
// Runs a program detached: a child that starts its own session and forks again, so nothing waits for what it starts.
void detached(const std::vector<std::string>& args, bool quiet) {
    std::vector<char*> argv;
    for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    const pid_t first = fork();
    if (first < 0) throw std::runtime_error("Linux could not start " + args[0] + ".");
    if (first == 0) {
        setsid();
        if (fork() != 0) _exit(0);
        if (quiet) {
            const int null = ::open("/dev/null", O_RDWR);
            if (null >= 0) {
                dup2(null, 0);
                dup2(null, 1);
                dup2(null, 2);
            }
        }
        execv(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    while (waitpid(first, &status, 0) < 0 && errno == EINTR) {}
}
} // namespace

void open_outside(const std::string& what) {
    const fs::path opener = on_path("xdg-open");
    if (opener.empty()) throw std::runtime_error("Nothing here opens files for the launcher (xdg-open). It is " + what);
    detached({opener.string(), what}, true);
}

// (a window of its own, which tells the player in message boxes: it does not keep the terminal or a caller's pipes)
void open(const fs::path& program, const std::vector<std::string>& args) {
    std::vector<std::string> all{program.string()};
    all.insert(all.end(), args.begin(), args.end());
    detached(all, true);
}
} // namespace bundle

namespace install {
namespace {
fs::path home() {
    const char* value = std::getenv("HOME");
    if (!value || *value != '/') throw std::runtime_error("HOME is not set: the launcher cannot tell where your home folder is.");
    return value;
}
fs::path xdg(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return value && *value == '/' ? fs::path(value) : home() / fallback;
}
void write_file(const fs::path& path, const void* data, size_t size, mode_t mode) {
    fs::create_directories(path.parent_path());
    fs::path temp = path;
    temp += "." + std::to_string(getpid()) + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(data), std::streamsize(size));
        out.close();
        if (!out) throw std::runtime_error("Could not write " + path.string());
    }
    chmod(temp.c_str(), mode);
    std::error_code ec;
    fs::rename(temp, path, ec);
    if (ec) {
        fs::remove(temp, ec);
        throw std::runtime_error("Could not write " + path.string() + ". If the launcher is running from there, close it first.");
    }
}
// A value of a .desktop file's Exec line: in double quotes, with the characters it gives a meaning to escaped
// (Desktop Entry Specification, "The Exec key").
std::string exec_argument(const std::string& value) {
    std::string out = "\"";
    for (char ch : value) {
        if (ch == '"' || ch == '`' || ch == '$' || ch == '\\') out += "\\\\";
        if (ch == '%') out += '%';
        out += ch;
    }
    return out + "\"";
}
fs::path entry_file() { return data_home() / "applications" / (GAME_ID ".desktop"); }
fs::path icon_file() { return data_home() / "icons/hicolor/256x256/apps" / (GAME_ID ".png"); }
} // namespace

fs::path bin_home() { return home() / ".local/bin"; }
fs::path data_home() { return xdg("XDG_DATA_HOME", ".local/share"); }
fs::path cache_home() { return xdg("XDG_CACHE_HOME", ".cache"); }
fs::path standard_program() { return bin_home() / GAME_ID; }

fs::path standard() {
    const fs::path program = standard_program(), self = bundle::executable();
    std::error_code ec;
    if (!fs::equivalent(self, program, ec)) {
        std::ifstream in(self, std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (bytes.empty()) throw std::runtime_error("The launcher could not read its own file.");
        write_file(program, bytes.data(), bytes.size(), 0755);
    }
    shortcut(program);
    return program;
}

void shortcut(const fs::path& program) {
    write_file(icon_file(), launcher_icon_png, launcher_icon_png_size, 0644);
    const std::string entry = "[Desktop Entry]\nType=Application\nName=" GAME_APP "\n"
                              "Comment=" GAME_TITLE ", built from your own " GAME_SYSTEM " disc\n"
                              "Exec=" + exec_argument(program.string()) + "\nIcon=" GAME_ID "\nTerminal=false\n"
                              "Categories=Game;\nStartupWMClass=" GAME_ID "\n";
    write_file(entry_file(), entry.data(), entry.size(), 0644);
    if (const auto refresh = bundle::on_path("update-desktop-database"); !refresh.empty())
        bundle::open(refresh, {entry_file().parent_path().string()});
}

void remove_shortcut() {
    std::error_code ec;
    fs::remove(entry_file(), ec);
    fs::remove(icon_file(), ec);
}
} // namespace install
