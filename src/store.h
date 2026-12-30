#pragma once

#include "common.h"

#include <map>

namespace bh {

// ByteHound day journal, format BHG1. All integers are little-endian.
// File header (16 bytes): "BHG1", u16 version=1, u16 headerSize=16, u32 dayKey, u32 reserved.
// Every following record: u32 payloadLength, u32 crc32(payload), payload.
// Payload starts with a u8 type:
//   1 APP            u16 appId, u16 nameLen, utf8 name[nameLen]
//   2 SESSION_START  u32 sessionId, u64 startFiletime
//   3 USAGE          u32 sessionId, u16 appId, u16 reserved, u64 upload, u64 download
//   4 SESSION_END    u32 sessionId, u64 lastActivityFiletime
//   5 HEARTBEAT      u32 sessionId, u64 lastActivityFiletime
constexpr uint32_t kFileMagic = 0x31474842;  // "BHG1"
constexpr uint16_t kFileVersion = 1;
constexpr uint32_t kFileHeaderSize = 16;
constexpr uint32_t kRecordHeaderSize = 8;
constexpr uint32_t kMaxRecordPayload = 65536;

enum RecordType : uint8_t {
    kRecApp = 1,
    kRecSessionStart = 2,
    kRecUsage = 3,
    kRecSessionEnd = 4,
    kRecHeartbeat = 5,
};

struct UsagePair {
    uint64_t up = 0;
    uint64_t down = 0;
    uint64_t total() const { return up + down; }
};

struct LoadedSession {
    uint32_t id = 0;
    uint64_t startFt = 0;
    uint64_t lastFt = 0;
    uint64_t endFt = 0;
    bool ended = false;
    std::map<uint16_t, UsagePair> usage;

    uint64_t up() const;
    uint64_t down() const;
    uint64_t total() const;
};

struct LoadedDay {
    uint32_t dayKey = 0;
    bool exists = false;
    bool valid = false;
    uint64_t fileSize = 0;
    uint64_t validSize = 0;
    std::map<uint16_t, std::string> appNames;
    std::map<uint32_t, LoadedSession> sessions;

    uint64_t up() const;
    uint64_t down() const;
    uint64_t total() const;
    uint64_t sessionCount() const;
};

bool LoadDayFile(const std::wstring& path, uint32_t expectedDayKey, LoadedDay& out);
bool LoadDay(const std::wstring& dataDir, uint32_t dayKey, LoadedDay& out);

uint32_t Crc32(const uint8_t* data, size_t length);

class DayWriter {
public:
    DayWriter() = default;
    ~DayWriter();
    DayWriter(const DayWriter&) = delete;
    DayWriter& operator=(const DayWriter&) = delete;

    bool Open(const std::wstring& dataDir, uint32_t dayKey, std::wstring& error);
    void Close();
    bool IsOpen() const { return file_ != INVALID_HANDLE_VALUE && !failed_; }
    bool Failed() const { return failed_; }
    uint32_t dayKey() const { return dayKey_; }
    uint32_t NextSessionId();

    uint16_t GetOrCreateAppId(const std::string& appName);
    bool WriteSessionStart(uint32_t sessionId, uint64_t startFt);
    bool WriteUsage(uint32_t sessionId, uint16_t appId, uint64_t up, uint64_t down);
    bool WriteSessionEnd(uint32_t sessionId, uint64_t lastFt);
    bool WriteHeartbeat(uint32_t sessionId, uint64_t lastFt);
    bool Flush();

    uint64_t bytesWritten() const { return dataBytes_; }
    const std::wstring& path() const { return path_; }

private:
    bool WriteRecord(const std::vector<uint8_t>& payload);
    bool WriteRaw(const uint8_t* data, size_t length);

    HANDLE file_ = INVALID_HANDLE_VALUE;
    uint32_t dayKey_ = 0;
    uint32_t maxAppId_ = 0;
    uint32_t maxSessionId_ = 0;
    uint64_t dataBytes_ = 0;
    bool failed_ = false;
    std::wstring path_;
    std::map<std::string, uint16_t> appIds_;
};

}  // namespace bh
