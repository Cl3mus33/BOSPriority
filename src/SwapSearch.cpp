#include "SwapSearch.hpp"

#include "BOSIniMerger.hpp"
#include "IniDiscovery.hpp"
#include "PluginTypeResolver.hpp"
#include "StringUtil.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <optional>

using namespace std;
namespace fs = std::filesystem;

namespace SwapSearch {

namespace {

auto normalize(string s) -> string
{
    for (auto& c : s) {
        c = c == '/' ? '\\' : static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

auto trim(const string& s) -> string
{
    const auto first = s.find_first_not_of(" \t\r");
    if (first == string::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

auto split(const string& s, char separator) -> vector<string>
{
    vector<string> parts;
    size_t start = 0;
    while (true) {
        const auto end = s.find(separator, start);
        parts.push_back(trim(s.substr(start, end == string::npos ? string::npos : end - start)));
        if (end == string::npos) {
            return parts;
        }
        start = end + 1;
    }
}

auto parseHex(string s) -> optional<uint32_t>
{
    if (s.size() > 1 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s = s.substr(2);
    }
    if (s.empty() || s.size() > 8) {
        return nullopt;
    }
    uint32_t value = 0;
    const auto [ptr, error] = from_chars(s.data(), s.data() + s.size(), value, 16);
    if (error != errc {} || ptr != s.data() + s.size()) {
        return nullopt;
    }
    return value;
}

/// The objects a line names: field 0 is what gets swapped, field 1 the replacement - both may be
/// comma-separated lists. In [Transforms]/[Properties] field 1 is "posA(...)"-style data instead.
auto parseReferences(const string& line) -> vector<PluginTypeResolver::FormRef>
{
    vector<PluginTypeResolver::FormRef> refs;
    const auto fields = split(line.substr(0, line.find(';')), '|');

    for (size_t i = 0; i < fields.size() && i < 2; ++i) {
        if (fields[i].find('(') != string::npos) {
            continue;
        }
        for (const auto& token : split(fields[i], ',')) {
            if (token.empty() || normalize(token) == "none") {
                continue;
            }
            if (const auto tilde = token.find('~'); tilde != string::npos) {
                if (const auto id = parseHex(trim(token.substr(0, tilde)))) {
                    refs.push_back({trim(token.substr(tilde + 1)), *id & 0x00FFFFFFU, {}});
                }
            } else if (token.starts_with("0x") || token.starts_with("0X")) {
                // No plugin named: only the base game's ids (load order byte 00) are unambiguous.
                if (const auto id = parseHex(token); id && *id <= 0x00FFFFFFU) {
                    refs.push_back({"Skyrim.esm", *id, {}});
                }
            } else {
                refs.push_back({{}, 0, token});
            }
        }
    }
    return refs;
}

} // namespace

auto buildIndex(const fs::path& gameDir) -> vector<Line>
{
    vector<Line> lines;
    vector<vector<PluginTypeResolver::FormRef>> lineRefs; // parallel to lines
    vector<PluginTypeResolver::FormRef> allRefs;

    const auto folder = BOSIniMerger::sourceFolder(gameDir, BOSIniMerger::detectLayout(gameDir));
    for (const auto& file : IniDiscovery::findFilesIn(folder, L"_swap")) {
        ifstream f(file);
        if (!f.is_open()) {
            continue;
        }
        IniDiscovery::skipUtf8Bom(f);

        const string fileName = StringUtil::utf16ToUtf8(file.filename().wstring());
        string section;
        string raw;
        while (getline(f, raw)) {
            const string text = trim(raw);
            if (text.empty() || text.front() == ';') {
                continue;
            }
            if (text.front() == '[') {
                if (const auto close = text.find(']'); close != string::npos) {
                    section = text.substr(0, close + 1);
                    continue;
                }
            }
            if (section.empty()) {
                continue;
            }
            auto refs = parseReferences(text);
            allRefs.insert(allRefs.end(), refs.begin(), refs.end());
            lines.push_back({fileName, section, text, {}, {}, {}});
            lineRefs.push_back(std::move(refs));
        }
    }

    PluginTypeResolver resolver;
    const auto details = resolver.describe(gameDir / L"Data", allRefs);

    for (size_t i = 0; i < lines.size(); ++i) {
        auto& line = lines[i];
        string searchable = line.sourceFile + '\n' + line.section + '\n' + line.text;

        for (const auto& ref : lineRefs[i]) {
            if (ref.editorId.empty()) {
                line.localFormIds.push_back(ref.localId);
            }
            const auto it = details.find(PluginTypeResolver::refKey(ref));
            if (it == details.end()) {
                continue;
            }
            const auto& info = it->second;
            if (info.baseLocalId) {
                line.localFormIds.push_back(*info.baseLocalId);
            }
            if (info.editorId.empty() && info.model.empty()) {
                continue;
            }
            string label = info.editorId.empty() ? string("(no EditorID)") : info.editorId;
            if (!info.model.empty()) {
                label += " (" + info.model + ")";
            }
            searchable += '\n' + label;
            line.objects.push_back(std::move(label));
        }
        line.haystack = normalize(std::move(searchable));
    }

    return lines;
}

auto find(const vector<Line>& lines, const string& query) -> vector<size_t>
{
    const string needle = normalize(trim(query));

    // "0001A2B3" / "FE012ABC" as shown by the console never appear verbatim in an ini, which
    // writes the plugin-local id ("0x1A2B3~Plugin.esm"), so also compare those numerically.
    optional<uint32_t> localId;
    const bool hasPrefix = needle.starts_with("0x");
    if (const auto value = parseHex(needle); value && (hasPrefix || needle.size() >= 6)) {
        localId = needle.size() == 8 && needle.starts_with("fe") ? (*value & 0xFFFU) : (*value & 0x00FFFFFFU);
    }

    vector<size_t> matches;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (needle.empty() || lines[i].haystack.find(needle) != string::npos
            || (localId && ranges::find(lines[i].localFormIds, *localId) != lines[i].localFormIds.end())) {
            matches.push_back(i);
        }
    }
    return matches;
}

} // namespace SwapSearch
