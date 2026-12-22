#include "PluginTypeResolver.hpp"
#include "StringUtil.hpp"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <vector>

using namespace std;
namespace fs = std::filesystem;

namespace {

constexpr size_t HEADER_SIZE = 24;
constexpr uint32_t LOCAL_FORM_ID_MASK = 0x00FFFFFFU;
constexpr uint32_t COMPRESSED_RECORD_FLAG = 0x00040000U;
// Real Bethesda records are at most a few MB decompressed - this just bounds a corrupt/crafted
// "decompressed size" field from driving an enormous allocation before uncompress() ever runs.
constexpr uint32_t MAX_SANE_DECOMPRESSED_SIZE = 64U * 1024U * 1024U;

auto readU32LE(const uint8_t* p) -> uint32_t
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8U)
        | (static_cast<uint32_t>(p[2]) << 16U) | (static_cast<uint32_t>(p[3]) << 24U);
}

auto readU16LE(const uint8_t* p) -> uint16_t
{
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8U));
}

// Walks a byte range containing top-level records/groups, calling visit(tag, formId, flags,
// payload, payloadSize) once per non-GRUP record. Iterative (an explicit stack of ranges still to
// process) rather than recursive: a GRUP only needs its 24-byte header to queue up another one, so
// a crafted or merely corrupted plugin file could otherwise nest deep enough to overflow the call
// stack - this parses arbitrary binary files from the user's mod folder, not trusted input.
// Record header (24 bytes): Signature(4) DataSize:u32LE(4) Flags:u32LE(4) FormID:u32LE(4)
// VersionControlInfo(4, skipped) FormVersion+Unknown(4, skipped).
// Group header (24 bytes): "GRUP"(4) GroupSize:u32LE(4, INCLUDES this header)
// label/type/stamp(16, skipped) - payload size to recurse into = GroupSize - 24.
template <typename Visitor>
void walkRecords(const uint8_t* data, size_t size, Visitor&& visit)
{
    struct Range {
        const uint8_t* data;
        size_t size;
    };
    vector<Range> pending {{data, size}};

    while (!pending.empty()) {
        const auto [rangeData, rangeSize] = pending.back();
        pending.pop_back();

        size_t offset = 0;
        while (offset + HEADER_SIZE <= rangeSize) {
            const uint8_t* header = rangeData + offset;
            string tag(reinterpret_cast<const char*>(header), 4);

            if (tag == "GRUP") {
                const uint32_t groupSize = readU32LE(header + 4);
                if (groupSize < HEADER_SIZE || offset + groupSize > rangeSize) {
                    break; // malformed/truncated - stop rather than misread the rest of the file
                }
                pending.push_back({rangeData + offset + HEADER_SIZE, groupSize - HEADER_SIZE});
                offset += groupSize;
            } else {
                const uint32_t dataSize = readU32LE(header + 4);
                const uint32_t flags = readU32LE(header + 8);
                const uint32_t formId = readU32LE(header + 12);
                if (offset + HEADER_SIZE + dataSize > rangeSize) {
                    break; // malformed/truncated
                }
                visit(tag, formId, flags, rangeData + offset + HEADER_SIZE, static_cast<size_t>(dataSize));
                offset += HEADER_SIZE + dataSize;
            }
        }
    }
}

auto toLowerAscii(string s) -> string
{
    ranges::transform(s, s.begin(), [](char c) { return static_cast<char>(tolower(static_cast<unsigned char>(c))); });
    return s;
}

auto readWholeFile(const fs::path& file) -> vector<uint8_t>
{
    ifstream f(file, ios::binary);
    if (!f.is_open()) {
        return {};
    }

    f.seekg(0, ios::end);
    const auto fileSize = f.tellg();
    if (fileSize <= 0) {
        return {};
    }
    f.seekg(0, ios::beg);

    vector<uint8_t> data(static_cast<size_t>(fileSize));
    f.read(reinterpret_cast<char*>(data.data()), fileSize);
    return data;
}

// Calls visit(tag, data, size) for each subrecord of one record's (already-decompressed) data.
// Subrecord header: 4-byte signature + 2-byte size:u16LE (6 bytes), followed by that many bytes.
// The "XXXX" large-subrecord extension (only for subrecords over 65535 bytes) isn't handled:
// encountering one means every subsequent offset in this record is unknowable without decoding it,
// so parsing simply stops for this record rather than risk reading garbage.
template <typename Visitor>
void walkSubrecords(const uint8_t* data, size_t size, Visitor&& visit)
{
    size_t offset = 0;
    while (offset + 6 <= size) {
        const string subTag(reinterpret_cast<const char*>(data + offset), 4);
        const uint16_t subLen = readU16LE(data + offset + 4);
        if (subTag == "XXXX" || offset + 6 + subLen > size) {
            return;
        }
        visit(subTag, data + offset + 6, static_cast<size_t>(subLen));
        offset += 6 + subLen;
    }
}

auto toZString(const uint8_t* data, size_t size) -> string
{
    string value(reinterpret_cast<const char*>(data), size);
    if (const auto end = value.find('\0'); end != string::npos) {
        value.resize(end);
    }
    return value;
}

auto findEdid(const uint8_t* data, size_t size) -> optional<string>
{
    optional<string> edid;
    walkSubrecords(data, size, [&](const string& tag, const uint8_t* sub, size_t subSize) {
        if (tag == "EDID" && !edid) {
            if (auto value = toZString(sub, subSize); !value.empty()) {
                edid = std::move(value);
            }
        }
    });
    return edid;
}

// Points data/size at the record's subrecords, inflating into storage first if it is compressed.
// False if the compressed data is corrupt.
auto recordBody(uint32_t flags, const uint8_t* payload, size_t payloadSize, vector<uint8_t>& storage,
    const uint8_t*& data, size_t& size) -> bool
{
    data = payload;
    size = payloadSize;
    if ((flags & COMPRESSED_RECORD_FLAG) == 0) {
        return true;
    }
    if (payloadSize < 4) {
        return false; // malformed - no room for the decompressed-size prefix
    }
    const uint32_t decompressedSize = readU32LE(payload);
    if (decompressedSize == 0 || decompressedSize > MAX_SANE_DECOMPRESSED_SIZE) {
        return false; // corrupt or absurd - refuse rather than allocate blindly
    }
    storage.resize(decompressedSize);
    auto destLen = static_cast<uLongf>(decompressedSize);
    const int result
        = uncompress(storage.data(), &destLen, payload + 4, static_cast<uLong>(payloadSize - 4));
    if (result != Z_OK || destLen != decompressedSize) {
        return false;
    }
    data = storage.data();
    size = storage.size();
    return true;
}

} // namespace

auto PluginTypeResolver::buildIndex(const fs::path& pluginFile) -> PluginIndex
{
    PluginIndex index;
    const auto data = readWholeFile(pluginFile);
    if (data.empty()) {
        return index;
    }

    walkRecords(data.data(), data.size(), [&](const string& tag, uint32_t formId, uint32_t /*flags*/,
                                                const uint8_t* /*payload*/, size_t /*payloadSize*/) {
        if (formId != 0) {
            index.formIdToType[formId & LOCAL_FORM_ID_MASK] = tag;
        }
    });
    return index;
}

auto PluginTypeResolver::getOrBuildIndex(const fs::path& dataDir, const string& pluginName) -> const PluginIndex*
{
    const string key = toLowerAscii(pluginName);

    if (const auto it = m_cache.find(key); it != m_cache.end()) {
        return &it->second;
    }

    const auto pluginFile = dataDir / StringUtil::utf8ToUtf16(pluginName);
    if (!fs::exists(pluginFile)) {
        return nullptr;
    }

    const auto [it, inserted] = m_cache.emplace(key, buildIndex(pluginFile));
    return &it->second;
}

auto PluginTypeResolver::resolveType(const fs::path& dataDir, const string& pluginName, uint32_t localFormId)
    -> optional<string>
{
    const auto* index = getOrBuildIndex(dataDir, pluginName);
    if (index == nullptr) {
        return nullopt;
    }

    const auto it = index->formIdToType.find(localFormId & LOCAL_FORM_ID_MASK);
    if (it == index->formIdToType.end()) {
        return nullopt;
    }

    return it->second;
}

void PluginTypeResolver::indexPluginEditorIds(const fs::path& pluginFile)
{
    const auto data = readWholeFile(pluginFile);
    if (data.empty()) {
        return;
    }

    walkRecords(data.data(), data.size(),
        [&](const string& tag, uint32_t /*formId*/, uint32_t flags, const uint8_t* payload, size_t payloadSize) {
            vector<uint8_t> decompressed;
            const uint8_t* subData = nullptr;
            size_t subSize = 0;
            if (!recordBody(flags, payload, payloadSize, decompressed, subData, subSize)) {
                return; // corrupt compressed data - skip this record
            }

            if (const auto edid = findEdid(subData, subSize)) {
                // First plugin indexed wins a collision - real load orders keep EditorIDs unique,
                // so this is a rare, accepted tie-break rather than a real ambiguity to resolve.
                m_edidToType.try_emplace(toLowerAscii(*edid), tag);
            }
        });
}

void PluginTypeResolver::ensureEdidIndexBuilt(const fs::path& dataDir)
{
    if (m_edidIndexBuilt) {
        return;
    }
    m_edidIndexBuilt = true; // set first - a partial/failed build this run should not retry per-key

    if (!fs::exists(dataDir) || !fs::is_directory(dataDir)) {
        return;
    }

    for (const auto& entry : fs::directory_iterator(dataDir)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const auto ext = StringUtil::toLowerW(entry.path().extension().wstring());
        if (ext != L".esp" && ext != L".esm" && ext != L".esl") {
            continue;
        }
        indexPluginEditorIds(entry.path());
    }
}

auto PluginTypeResolver::resolveTypeByEditorId(const fs::path& dataDir, const string& editorId) -> optional<string>
{
    ensureEdidIndexBuilt(dataDir);

    const auto it = m_edidToType.find(toLowerAscii(editorId));
    if (it == m_edidToType.end()) {
        return nullopt;
    }
    return it->second;
}

auto PluginTypeResolver::refKey(const FormRef& ref) -> string
{
    if (!ref.editorId.empty()) {
        return "edid:" + toLowerAscii(ref.editorId);
    }
    return toLowerAscii(ref.plugin) + "|" + to_string(ref.localId);
}

auto PluginTypeResolver::describe(const fs::path& dataDir, const vector<FormRef>& refs)
    -> unordered_map<string, FormDetails>
{
    // A placed reference only says which base object it places, so resolving happens in rounds:
    // the first finds the named records, the next one the base objects they pointed at.
    struct Request {
        unordered_map<uint32_t, vector<string>> ids; // local id -> result keys waiting for it
        string pluginName;
    };

    unordered_map<string, FormDetails> result;
    unordered_map<string, Request> pending; // lowercased plugin name -> wanted records
    unordered_map<string, vector<string>> wantedEdids; // lowercased EditorID -> result keys

    for (const auto& ref : refs) {
        const auto key = refKey(ref);
        if (!ref.editorId.empty()) {
            auto& keys = wantedEdids[toLowerAscii(ref.editorId)];
            if (keys.empty()) {
                keys.push_back(key);
            }
        } else {
            auto& request = pending[toLowerAscii(ref.plugin)];
            request.pluginName = ref.plugin;
            auto& keys = request.ids[ref.localId];
            if (keys.empty()) {
                keys.push_back(key);
            }
        }
    }

    unordered_map<string, Request> next;

    // Fills the results waiting on one record; a placed reference queues its base object instead.
    const auto resolve = [&](const string& tag, const uint8_t* data, size_t size, const vector<string>& keys,
                             const string& pluginName, const vector<string>& masters) {
        string editorId;
        string model;
        optional<uint32_t> baseFormId;
        walkSubrecords(data, size, [&](const string& subTag, const uint8_t* sub, size_t subSize) {
            if (subTag == "EDID") {
                editorId = toZString(sub, subSize);
            } else if (subTag == "MODL" && model.empty()) {
                // Some record types reuse MODL for a FormID - only keep real mesh paths.
                if (auto value = toZString(sub, subSize); toLowerAscii(value).ends_with(".nif")) {
                    model = std::move(value);
                }
            } else if (subTag == "NAME" && (tag == "REFR" || tag == "ACHR") && subSize == 4) {
                baseFormId = readU32LE(sub);
            }
        });

        if (baseFormId) {
            const size_t master = *baseFormId >> 24U;
            const string& basePlugin = master < masters.size() ? masters[master] : pluginName;
            const uint32_t baseLocalId = *baseFormId & LOCAL_FORM_ID_MASK;
            auto& request = next[toLowerAscii(basePlugin)];
            request.pluginName = basePlugin;
            auto& waiting = request.ids[baseLocalId];
            waiting.insert(waiting.end(), keys.begin(), keys.end());
            for (const auto& key : keys) {
                result[key].baseLocalId = baseLocalId;
            }
            return;
        }

        for (const auto& key : keys) {
            result[key].editorId = editorId;
            result[key].model = model;
        }
    };

    // Walks one plugin, handing visit() each record together with the plugin's master list.
    const auto walkPlugin = [](const fs::path& pluginFile, const auto& visit) {
        const auto data = readWholeFile(pluginFile);
        vector<string> masters;
        walkRecords(data.data(), data.size(),
            [&](const string& tag, uint32_t formId, uint32_t flags, const uint8_t* payload, size_t payloadSize) {
                if (tag == "TES4") {
                    walkSubrecords(payload, payloadSize, [&](const string& subTag, const uint8_t* sub, size_t subSize) {
                        if (subTag == "MAST") {
                            masters.push_back(toZString(sub, subSize));
                        }
                    });
                    return;
                }
                visit(tag, formId, flags, payload, payloadSize, masters);
            });
    };

    // EditorIDs don't say which plugin defines them, so every plugin has to be read once.
    if (!wantedEdids.empty() && fs::is_directory(dataDir)) {
        for (const auto& entry : fs::directory_iterator(dataDir)) {
            const auto ext = StringUtil::toLowerW(entry.path().extension().wstring());
            if (!entry.is_regular_file() || (ext != L".esp" && ext != L".esm" && ext != L".esl")) {
                continue;
            }
            const string pluginName = StringUtil::utf16ToUtf8(entry.path().filename().wstring());
            walkPlugin(entry.path(), [&](const string& tag, uint32_t /*formId*/, uint32_t flags,
                                          const uint8_t* payload, size_t payloadSize, const vector<string>& masters) {
                vector<uint8_t> storage;
                const uint8_t* body = nullptr;
                size_t bodySize = 0;
                if (!recordBody(flags, payload, payloadSize, storage, body, bodySize)) {
                    return;
                }
                const auto edid = findEdid(body, bodySize);
                if (!edid) {
                    return;
                }
                if (const auto it = wantedEdids.find(toLowerAscii(*edid)); it != wantedEdids.end()) {
                    resolve(tag, body, bodySize, it->second, pluginName, masters);
                }
            });
        }
    }

    for (auto& [plugin, request] : next) {
        auto& target = pending[plugin];
        target.pluginName = request.pluginName;
        for (auto& [id, keys] : request.ids) {
            target.ids[id].insert(target.ids[id].end(), keys.begin(), keys.end());
        }
    }
    next.clear();

    // Two rounds cover reference -> base object; the bound just stops a malformed loop.
    for (int round = 0; round < 3 && !pending.empty(); ++round) {
        for (const auto& [unused, request] : pending) {
            const auto pluginFile = dataDir / StringUtil::utf8ToUtf16(request.pluginName);
            if (!fs::exists(pluginFile)) {
                continue;
            }
            walkPlugin(pluginFile, [&](const string& tag, uint32_t formId, uint32_t flags, const uint8_t* payload,
                                        size_t payloadSize, const vector<string>& masters) {
                // An override of a master's record can share the low bytes with one of this
                // plugin's own records; an ini naming this plugin means its own.
                if ((formId >> 24U) < masters.size()) {
                    return;
                }
                const auto it = request.ids.find(formId & LOCAL_FORM_ID_MASK);
                if (it == request.ids.end()) {
                    return;
                }
                vector<uint8_t> storage;
                const uint8_t* body = nullptr;
                size_t bodySize = 0;
                if (recordBody(flags, payload, payloadSize, storage, body, bodySize)) {
                    resolve(tag, body, bodySize, it->second, request.pluginName, masters);
                }
            });
        }
        pending = std::move(next);
        next.clear();
    }

    return result;
}
