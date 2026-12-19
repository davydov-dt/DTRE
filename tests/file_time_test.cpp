// A file's time on the system clock without clock_cast (core/file_time.hpp):
// the same time as clock_cast gives where Windows has its icu.dll, and a
// file written now reads as now.
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include <openrts/core/file_time.hpp>

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

} // namespace

int main() {
    using namespace std::chrono;
    namespace fs = std::filesystem;
    const auto file = fs::temp_directory_path() / "openrts_file_time_test.tmp";
    { std::ofstream(file) << "x"; }
    std::error_code error;
    const auto written = fs::last_write_time(file, error);
    check(!error, "the file's time is read");
    const auto ours = openrts::core::file_time_to_system(written);
    const auto off_now = duration_cast<milliseconds>(system_clock::now() - ours).count();
    check(off_now >= -2000 && off_now <= 10000, "a file written now is now (" + std::to_string(off_now) + " ms)");
    // An old time too: a day and a year back.
    for (const auto back : {hours(24), hours(24 * 365)}) {
        const auto then = openrts::core::file_time_to_system(written - back);
        const auto off = duration_cast<milliseconds>((ours - then) - back).count();
        check(off >= -1 && off <= 1, "a time " + std::to_string(back.count()) + " h back keeps its distance");
    }
    // As clock_cast (it needs the time zone database: here it has one).
    try {
        const auto theirs = clock_cast<system_clock>(written);
        const auto off = duration_cast<milliseconds>(ours - theirs).count();
        check(off >= -50 && off <= 50, "as clock_cast (" + std::to_string(off) + " ms)");
        check(openrts::core::file_time_to_time_t(written) == system_clock::to_time_t(theirs)
                  || openrts::core::file_time_to_time_t(written) == system_clock::to_time_t(theirs) + 1
                  || openrts::core::file_time_to_time_t(written) + 1 == system_clock::to_time_t(theirs),
              "time_t as clock_cast's");
    } catch (const std::exception& e) {
        std::cout << "clock_cast not available here (" << e.what() << "): only the own conversion checked\n";
    }
    fs::remove(file, error);
    if (failures == 0) std::cout << "file time: ok\n";
    return failures == 0 ? 0 : 1;
}
