#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/flight_recorder.h"

namespace {

std::wstring GetFuzzBreadcrumbPath() {
    static const std::wstring path = []() {
        const std::filesystem::path dir =
            std::filesystem::temp_directory_path() / "stereix_libfuzzer_flight";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return (dir / ("fuzz_" + std::to_string(::GetCurrentProcessId()) + ".mmf")).wstring();
    }();
    return path;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (!data) {
        return 0;
    }

    const std::wstring path = GetFuzzBreadcrumbPath();
    {
        std::ofstream ofs(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return 0;
        }
        if (size > 0) {
            ofs.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        }
    }

    vrinject::FlightRecorderRecord out{};
    (void)vrinject::FlightRecorder::ReadFromFile(path, out);
    return 0;
}
