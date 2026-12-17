// portable_data_import.h - Explicit import of the legacy %LOCALAPPDATA%\Pulse
// folder into the portable PulseData root. Nothing is moved or deleted.
#pragma once

#include <cstdint>
#include <string>

namespace pulse::app {

struct PortableImportResult {
    uint64_t files = 0;
    uint64_t bytes = 0;
    uint64_t skipped_existing_runtime_logs = 0;
};

// The legacy per-user data folder. Uses USERPROFILE so a test fixture's
// LOCALAPPDATA override cannot silently point the source at the fixture.
std::wstring LegacyPulseDataDirectory();

// True when source exists and contains something and target only contains
// directories/files produced by the current startup under Diagnostics.
bool CanImportLegacyPulseData(const std::wstring& target, const std::wstring& source,
                              std::wstring* error);

// Copies all legacy content into target without overwriting anything. Existing
// files under Diagnostics\Runtime belong to the running process and are kept;
// all other conflicts fail. The legacy directory is never modified or removed.
bool ImportLegacyPulseData(const std::wstring& target, const std::wstring& source,
                           PortableImportResult& result, std::wstring* error);

} // namespace pulse::app
