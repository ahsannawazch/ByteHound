#include "store.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace bh {
namespace {

void PutU16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xff));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xff));
}

void PutU32(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xff));
}

void PutU64(std::vector<uint8_t>& out, uint64_t value) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xff));
}

uint16_t ReadU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t ReadU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t ReadU64(const uint8_t* p) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<uint64_t>(p[i]) << (8 * i);
    return value;
}

const std::array<uint32_t, 256>& CrcTable() {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    return table;
}

bool ReadWholeFile(HANDLE file, uint64_t expectedSize, std::vector<uint8_t>& out) {
    if (expectedSize > 64ULL * 1024ULL * 1024ULL) return false;
    out.resize(static_cast<size_t>(expectedSize));
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) return false;
    size_t offset = 0;
    while (offset < out.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - offset, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(file, out.data() + offset, chunk, &got, nullptr) || got == 0) return false;
        offset += got;
    }
    return true;
}

}  // namespace

uint64_t LoadedSession::up() const {
    uint64_t total = 0;
    for (const auto& item : usage) total += item.second.up;
    return total;
}

uint64_t LoadedSession::down() const {
    uint64_t total = 0;
    for (const auto& item : usage) total += item.second.down;
    return total;
}

uint64_t LoadedSession::total() const { return up() + down(); }

uint64_t LoadedDay::up() const {
    uint64_t total = 0;
    for (const auto& item : sessions) total += item.second.up();
    return total;
}

uint64_t LoadedDay::down() const {
    uint64_t total = 0;
    for (const auto& item : sessions) total += item.second.down();
    return total;
}

uint64_t LoadedDay::total() const { return up() + down(); }

uint64_t LoadedDay::sessionCount() const {
    uint64_t count = 0;
    for (const auto& item : sessions) {
        if (item.second.total() > 0) ++count;
    }
    return count;
}

uint32_t Crc32(const uint8_t* data, size_t length) {
    const auto& table = CrcTable();
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < length; ++i) crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
    return crc ^ 0xffffffffu;
}

bool LoadDayFile(const std::wstring& path, uint32_t expectedDayKey, LoadedDay& out) {
    out = LoadedDay{};
    out.dayKey = expectedDayKey;

    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    out.exists = true;

    LARGE_INTEGER size{};
    std::vector<uint8_t> data;
    bool ok = GetFileSizeEx(file, &size) && ReadWholeFile(file, static_cast<uint64_t>(size.QuadPart), data);
    CloseHandle(file);
    if (!ok) return false;
    out.fileSize = static_cast<uint64_t>(size.QuadPart);
    if (data.size() < kFileHeaderSize) return true;
    if (ReadU32(data.data()) != kFileMagic || ReadU16(data.data() + 4) != kFileVersion ||
        ReadU16(data.data() + 6) != kFileHeaderSize) {
        return true;
    }
    uint32_t dayKey = ReadU32(data.data() + 8);
    if (expectedDayKey == 0) out.dayKey = dayKey;
    if (expectedDayKey != 0 && dayKey != expectedDayKey) return true;

    size_t offset = kFileHeaderSize;
    while (offset + kRecordHeaderSize <= data.size()) {
        uint32_t length = ReadU32(data.data() + offset);
        uint32_t crc = ReadU32(data.data() + offset + 4);
        if (length == 0 || length > kMaxRecordPayload) break;
        if (offset + kRecordHeaderSize + length > data.size()) break;
        const uint8_t* payload = data.data() + offset + kRecordHeaderSize;
        if (Crc32(payload, length) != crc) break;

        uint8_t type = payload[0];
        bool good = false;
        if (type == kRecApp && length >= 5) {
            uint16_t appId = ReadU16(payload + 1);
            uint16_t nameLen = ReadU16(payload + 3);
            if (appId != 0 && static_cast<size_t>(nameLen) + 5 == length && nameLen > 0) {
                out.appNames[appId] = std::string(reinterpret_cast<const char*>(payload + 5), nameLen);
                good = true;
            }
        } else if (type == kRecSessionStart && length == 13) {
            uint32_t id = ReadU32(payload + 1);
            uint64_t start = ReadU64(payload + 5);
            if (id != 0 && start != 0) {
                LoadedSession& session = out.sessions[id];
                session.id = id;
                session.startFt = start;
                session.lastFt = std::max(session.lastFt, start);
                good = true;
            }
        } else if (type == kRecUsage && length == 25) {
            uint32_t id = ReadU32(payload + 1);
            uint16_t appId = ReadU16(payload + 5);
            uint64_t up = ReadU64(payload + 9);
            uint64_t down = ReadU64(payload + 17);
            auto it = out.sessions.find(id);
            if (it != out.sessions.end() && appId != 0) {
                it->second.usage[appId].up += up;
                it->second.usage[appId].down += down;
                good = true;
            }
        } else if (type == kRecSessionEnd && length == 13) {
            uint32_t id = ReadU32(payload + 1);
            uint64_t end = ReadU64(payload + 5);
            auto it = out.sessions.find(id);
            if (it != out.sessions.end()) {
                it->second.ended = true;
                it->second.endFt = end;
                if (end > it->second.lastFt) it->second.lastFt = end;
                good = true;
            }
        } else if (type == kRecHeartbeat && length == 13) {
            uint32_t id = ReadU32(payload + 1);
            uint64_t last = ReadU64(payload + 5);
            auto it = out.sessions.find(id);
            if (it != out.sessions.end()) {
                if (last > it->second.lastFt) it->second.lastFt = last;
                good = true;
            }
        }
        if (!good) break;
        offset += kRecordHeaderSize + length;
    }
    out.valid = true;
    out.validSize = offset;
    return true;
}

bool LoadDay(const std::wstring& dataDir, uint32_t dayKey, LoadedDay& out) {
    return LoadDayFile(DayFilePath(dataDir, dayKey), dayKey, out);
}

DayWriter::~DayWriter() { Close(); }

void DayWriter::Close() {
    if (file_ != INVALID_HANDLE_VALUE) {
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
    }
}

bool DayWriter::WriteRaw(const uint8_t* data, size_t length) {
    if (failed_ || file_ == INVALID_HANDLE_VALUE) return false;
    size_t offset = 0;
    while (offset < length) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(length - offset, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(file_, data + offset, chunk, &written, nullptr) || written == 0) {
            failed_ = true;
            return false;
        }
        offset += written;
    }
    dataBytes_ += length;
    return true;
}

bool DayWriter::WriteRecord(const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> frame;
    frame.reserve(kRecordHeaderSize + payload.size());
    PutU32(frame, static_cast<uint32_t>(payload.size()));
    PutU32(frame, Crc32(payload.data(), payload.size()));
    frame.insert(frame.end(), payload.begin(), payload.end());
    return WriteRaw(frame.data(), frame.size());
}

bool DayWriter::Open(const std::wstring& dataDir, uint32_t dayKey, std::wstring& error) {
    Close();
    failed_ = false;
    dayKey_ = dayKey;
    maxAppId_ = 0;
    maxSessionId_ = 0;
    dataBytes_ = 0;
    appIds_.clear();
    if (!EnsureDirectory(dataDir)) {
        error = L"Unable to create data directory: " + dataDir;
        return false;
    }
    path_ = DayFilePath(dataDir, dayKey);
    file_ = CreateFileW(path_.c_str(), GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {
        error = FormatW(L"Unable to open %s (Win32 error %lu)", path_.c_str(), GetLastError());
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file_, &size)) {
        error = L"Unable to size day journal";
        Close();
        return false;
    }
    bool fresh = size.QuadPart == 0;
    if (!fresh) {
        LoadedDay loaded;
        std::vector<uint8_t> bytes;
        bool parsed = ReadWholeFile(file_, static_cast<uint64_t>(size.QuadPart), bytes) &&
                      LoadDayFile(path_, dayKey, loaded) && loaded.valid;
        if (!parsed) {
            // Never destroy an unreadable journal, but do not let it block all
            // recording for the rest of the day either. Preserve it alongside.
            Close();
            std::wstring quarantine = path_ + FormatW(L".corrupt-%llu", NowFileTime());
            if (!MoveFileExW(path_.c_str(), quarantine.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                error = L"Day journal is not a valid BHG1 file and could not be quarantined: " + path_;
                return false;
            }
            LogMessage(L"Quarantined unreadable journal as " + quarantine);
            file_ = CreateFileW(path_.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file_ == INVALID_HANDLE_VALUE) {
                error = FormatW(L"Unable to create a fresh journal %s (Win32 error %lu)",
                                path_.c_str(), GetLastError());
                return false;
            }
            fresh = true;
        } else {
            if (static_cast<uint64_t>(size.QuadPart) > loaded.validSize) {
                LARGE_INTEGER pos{};
                pos.QuadPart = static_cast<LONGLONG>(loaded.validSize);
                if (!SetFilePointerEx(file_, pos, nullptr, FILE_BEGIN) || !SetEndOfFile(file_)) {
                    error = L"Unable to repair an incomplete journal tail";
                    Close();
                    return false;
                }
                size.QuadPart = static_cast<LONGLONG>(loaded.validSize);
            }
            for (const auto& item : loaded.appNames) {
                if (item.first > maxAppId_) maxAppId_ = item.first;
                std::string name = item.second;
                std::transform(name.begin(), name.end(), name.begin(),
                               [](unsigned char ch) { return static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch); });
                appIds_.emplace(name, item.first);
            }
            for (const auto& item : loaded.sessions) {
                if (item.first > maxSessionId_) maxSessionId_ = item.first;
            }
            dataBytes_ = loaded.validSize;
        }
    }
    if (fresh) {
        std::vector<uint8_t> header;
        header.reserve(kFileHeaderSize);
        PutU32(header, kFileMagic);
        PutU16(header, kFileVersion);
        PutU16(header, static_cast<uint16_t>(kFileHeaderSize));
        PutU32(header, dayKey);
        PutU32(header, 0);
        if (!WriteRaw(header.data(), header.size())) {
            error = L"Unable to write day journal header";
            Close();
            return false;
        }
    }
    LARGE_INTEGER end{};
    if (!SetFilePointerEx(file_, end, nullptr, FILE_END)) {
        error = L"Unable to seek to end of day journal";
        Close();
        return false;
    }
    return true;
}

uint32_t DayWriter::NextSessionId() {
    ++maxSessionId_;
    if (maxSessionId_ == 0) ++maxSessionId_;
    return maxSessionId_;
}

uint16_t DayWriter::GetOrCreateAppId(const std::string& appName) {
    std::string key = appName;
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) {
        if (ch >= 'A' && ch <= 'Z') return static_cast<char>(ch + 32);
        return static_cast<char>(ch);
    });
    auto it = appIds_.find(key);
    if (it != appIds_.end()) return it->second;
    if (maxAppId_ >= 0xffffu || key.empty() || key.size() > 60000) return 0;
    uint16_t id = static_cast<uint16_t>(maxAppId_ + 1);
    std::vector<uint8_t> payload;
    payload.reserve(5 + key.size());
    payload.push_back(kRecApp);
    PutU16(payload, id);
    PutU16(payload, static_cast<uint16_t>(key.size()));
    payload.insert(payload.end(), key.begin(), key.end());
    if (!WriteRecord(payload)) return 0;
    appIds_[key] = id;
    maxAppId_ = id;
    return id;
}

bool DayWriter::WriteSessionStart(uint32_t sessionId, uint64_t startFt) {
    std::vector<uint8_t> p;
    p.reserve(13);
    p.push_back(kRecSessionStart);
    PutU32(p, sessionId);
    PutU64(p, startFt);
    return WriteRecord(p);
}

bool DayWriter::WriteUsage(uint32_t sessionId, uint16_t appId, uint64_t up, uint64_t down) {
    if (up == 0 && down == 0) return true;
    std::vector<uint8_t> p;
    p.reserve(25);
    p.push_back(kRecUsage);
    PutU32(p, sessionId);
    PutU16(p, appId);
    PutU16(p, 0);
    PutU64(p, up);
    PutU64(p, down);
    return WriteRecord(p);
}

bool DayWriter::WriteSessionEnd(uint32_t sessionId, uint64_t lastFt) {
    std::vector<uint8_t> p;
    p.reserve(13);
    p.push_back(kRecSessionEnd);
    PutU32(p, sessionId);
    PutU64(p, lastFt);
    return WriteRecord(p);
}

bool DayWriter::WriteHeartbeat(uint32_t sessionId, uint64_t lastFt) {
    std::vector<uint8_t> p;
    p.reserve(13);
    p.push_back(kRecHeartbeat);
    PutU32(p, sessionId);
    PutU64(p, lastFt);
    return WriteRecord(p);
}

bool DayWriter::Flush() {
    if (file_ == INVALID_HANDLE_VALUE || failed_) return !failed_;
    if (!FlushFileBuffers(file_)) {
        failed_ = true;
        return false;
    }
    return true;
}

}  // namespace bh
