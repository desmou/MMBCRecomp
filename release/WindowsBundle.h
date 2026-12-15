#pragma once
#include <windows.h>
#include <filesystem>
#include <string>

namespace bundle {
std::filesystem::path executable();
std::wstring quote(const std::wstring& argument);
// An empty mode opens the location dialog. Cancelling returns an empty path.
std::filesystem::path install(const std::wstring& mode = {}, const std::filesystem::path& folder = {});
void open_launcher(const std::filesystem::path& exe, const std::filesystem::path& disc = {});
}
