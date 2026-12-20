#include "app/platform/platform.h"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

#include <cstdlib>
#include <filesystem>

namespace idiff {
namespace platform {

std::string reveal_file(const std::filesystem::path& path) {
    PIDLIST_ABSOLUTE item = nullptr;
    HRESULT result = SHParseDisplayName(path.c_str(), nullptr, &item, 0, nullptr);
    if (SUCCEEDED(result)) {
        result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        CoTaskMemFree(item);
    }
    if (FAILED(result)) return "Cannot reveal file in Explorer: " +
        std::system_category().message(HRESULT_CODE(result));
    return {};
}

float get_dpi_scale() {
#ifdef _WIN32
    return static_cast<float>(GetDpiForSystem()) / 96.0f;
#else
    return 1.0f;
#endif
}

std::string get_resource_path() {
    return "";
}

std::filesystem::path get_executable_path() {
    wchar_t buf[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) return std::filesystem::path(buf);
    return {};
}

} // namespace platform
} // namespace idiff
