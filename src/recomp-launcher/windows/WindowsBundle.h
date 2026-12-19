#pragma once
#include <windows.h>
#include <filesystem>
#include <string>

namespace bundle {
std::filesystem::path executable();
std::wstring quote(const std::wstring& argument);
void open_launcher(const std::filesystem::path& exe, const std::filesystem::path& disc = {});
// Where a Standard installation is registered in the Windows account, and its launcher's window class (also the name of
// its one-window lock): install::account() says, which <ENV>_TEST_ACCOUNT moves aside for tests.
std::filesystem::path test_account();
std::wstring registry_key();
std::wstring window_class();
}
