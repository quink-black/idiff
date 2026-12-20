#include "app/platform/platform.h"

#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <cstdlib>
#include <filesystem>

namespace idiff {
namespace platform {

static bool run_desktop_command(std::vector<std::string> args) {
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid;
    if (posix_spawnp(&pid, argv.front(), nullptr, nullptr, argv.data(), environ)) return false;
    int status;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string reveal_file(const std::filesystem::path& path) {
    // Encode the raw path bytes, including dbus-send's array delimiter (comma).
    std::string uri = "array:string:file://";
    constexpr char hex[] = "0123456789ABCDEF";
    for (unsigned char c : path.native()) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '/' || c == '.' || c == '-' || c == '_') {
            uri += c;
        } else {
            uri += '%';
            uri += hex[c >> 4];
            uri += hex[c & 15];
        }
    }
    if (run_desktop_command({"dbus-send", "--session", "--print-reply", "--reply-timeout=2000",
            "--dest=org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
            "org.freedesktop.FileManager1.ShowItems", uri, "string:"})) return {};
    if (run_desktop_command({"xdg-open", path.parent_path().string()})) return {};
    return "Could not reveal file or open its folder with xdg-open";
}

float get_dpi_scale() {
    return 1.0f;
}

std::string get_resource_path() {
    return "";
}

std::filesystem::path get_executable_path() {
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) return p;
    return {};
}

} // namespace platform
} // namespace idiff