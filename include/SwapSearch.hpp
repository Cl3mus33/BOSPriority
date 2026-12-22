#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

/// Lets the user find which *_SWAP.ini line touches a given object - by FormID, EditorID, plugin,
/// file name, or by the mesh (.nif) name of the object, which never appears in the ini itself and
/// has to be read from the plugins.
namespace SwapSearch {

/// One data line of one *_SWAP.ini.
struct Line {
    std::string sourceFile;
    std::string section;
    std::string text;
    /// One entry per referenced object that could be read from a plugin: "EditorID (mesh.nif)".
    std::vector<std::string> objects;
    /// Local (plugin-less) FormIDs this line points at, including the base object behind a
    /// reference - lets a FormID copied from the in-game console match despite its prefix.
    std::vector<uint32_t> localFormIds;
    /// Everything above, lowercased with '/' turned into '\', for substring matching.
    std::string haystack;
};

/// Reads every line of every *_SWAP.ini BOS would load from gameDir and resolves the referenced
/// objects from the plugins in <gameDir>/Data. Can take a while on a large modlist.
[[nodiscard]] auto buildIndex(const std::filesystem::path& gameDir) -> std::vector<Line>;

/// Indices of the lines matching query. An empty query matches everything.
[[nodiscard]] auto find(const std::vector<Line>& lines, const std::string& query) -> std::vector<size_t>;

} // namespace SwapSearch
