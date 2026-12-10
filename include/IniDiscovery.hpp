#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

/// Finds BOS's *_SWAP.ini files the same way BOS itself does at runtime: non-recursive, filtered by
/// suffix, sorted alphabetically (last wins).
namespace IniDiscovery {

/// Every file directly under <gameDir>/Data whose name ends in suffixLower (case-insensitive,
/// e.g. L"_swap" or L"_distr") before the .ini extension, sorted alphabetically - the same
/// discovery-and-ordering rule BOS uses at runtime (verified against BOS's real Manager.cpp).
[[nodiscard]] auto findFiles(const std::filesystem::path& gameDir, const std::wstring& suffixLower)
    -> std::vector<std::filesystem::path>;

/// Same discovery/ordering as findFiles(), but for an arbitrary folder (BOS 4.x reads its
/// *_SWAP.ini from <Data>/BaseObjectSwapper instead of Data itself). Non-recursive.
[[nodiscard]] auto findFilesIn(const std::filesystem::path& folder, const std::wstring& suffixLower)
    -> std::vector<std::filesystem::path>;

/// Several real-world ini exports start with a UTF-8 BOM (EF BB BF). Left unhandled, it glues
/// itself to the first line's first byte, silently breaking any check like "line.front() == '['"
/// or "line.front() == ';'" on the file's first real line. Must be called right after opening the
/// stream, before any getline().
void skipUtf8Bom(std::ifstream& f);

} // namespace IniDiscovery
