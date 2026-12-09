#pragma once

// A test's own folder in the system's temporary one, named with the
// process's id: ctest runs some tests twice at once (without and with the
// installed content), and one run's clean-up used to delete the other's
// files mid-way (2026-12-08).

#include <filesystem>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace openrts::tests {

[[nodiscard]] inline std::filesystem::path test_temp_folder(const std::string_view name) {
#ifdef _WIN32
    const auto id = _getpid();
#else
    const auto id = getpid();
#endif
    return std::filesystem::temp_directory_path() / (std::string(name) + "-" + std::to_string(id));
}

} // namespace openrts::tests
