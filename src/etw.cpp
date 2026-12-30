#include "etw.h"

#include <evntcons.h>
#include <evntrace.h>
#include <tdh.h>

#include <climits>
#include <cstring>
#include <vector>

namespace bh {
namespace {

constexpr GUID kKernelNetworkProvider = {
    0x7dd42a49, 0x5329, 0x4832, {0x8d, 0xfd, 0x43, 0xd9, 0x79, 0x15, 0x3a, 0x88}};
constexpr GUID kKernelProcessProvider = {
    0x22fb2cd6, 0x0e7b, 0x422b, {0xa0, 0xc7, 0x2f, 0xad, 0x1f, 0xd0, 0xe7, 0x16}};
constexpr ULONGLONG kKeywordIPv4 = 0x10;
constexpr ULONGLONG kKeywordIPv6 = 0x20;
constexpr ULONGLONG kKeywordProcess = 0x10;

std::vector<uint8_t> MakeProperties() {
    const size_t nameBytes = (wcslen(kEtwSessionName) + 1) * sizeof(wchar_t);
    std::vector<uint8_t> buffer(sizeof(EVENT_TRACE_PROPERTIES) + nameBytes + 2 * sizeof(void*), 0);
    auto* props = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(buffer.data());
    props->Wnode.BufferSize = static_cast<ULONG>(buffer.size());
    props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props->BufferSize = 64;       // 64 KB per ETW buffer
    props->MinimumBuffers = 8;    // 512 KB minimum tracing footprint
    props->MaximumBuffers = 48;   // bounded burst capacity; idle buffers are not allocated
    props->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    props->FlushTimer = 1;
    props->LoggerNameOffset = static_cast<ULONG>(sizeof(EVENT_TRACE_PROPERTIES));
    props->LogFileNameOffset = 0;
    memcpy(buffer.data() + props->LoggerNameOffset, kEtwSessionName, (wcslen(kEtwSessionName) + 1) * sizeof(wchar_t));
    return buffer;
}

void HandleNetworkEvent(PEVENT_RECORD record) {
    const uint16_t id = record->EventHeader.EventDescriptor.Id;
    bool ipv6 = false;
    switch (id) {
        case 10: case 11: case 42: case 43: break;
        case 26: case 27: case 58: case 59: ipv6 = true; break;
        default: return;
    }
    const size_t addressLen = ipv6 ? 16 : 4;
    if (record->UserDataLength < 8 + 2 * addressLen) return;
    const uint8_t* data = static_cast<const uint8_t*>(record->UserData);
    uint32_t pid = 0, size = 0;
    memcpy(&pid, data, sizeof(pid));
    memcpy(&size, data + 4, sizeof(size));
    const uint8_t* daddr = data + 8;
    const uint8_t* saddr = daddr + addressLen;
    // TCP send/receive and UDP send carry the remote endpoint in daddr.
    // UDP receive (43 IPv4, 59 IPv6) carries the remote endpoint in saddr.
    const uint8_t* remote = (id == 43 || id == 59) ? saddr : daddr;
    auto* collector = static_cast<Collector*>(record->UserContext);
    if (!collector) return;
    const uint64_t timestamp = static_cast<uint64_t>(record->EventHeader.TimeStamp.QuadPart);
    collector->OnNetworkEvent(id, pid, size, remote, timestamp);
}

void HandleProcessEvent(PEVENT_RECORD record) {
    auto* collector = static_cast<Collector*>(record->UserContext);
    if (!collector || record->UserDataLength < sizeof(uint32_t)) return;
    const uint16_t id = record->EventHeader.EventDescriptor.Id;
    if (id != 1 && id != 15) return;  // ProcessStart versions; ProcessRundown
    uint32_t pid = 0;
    memcpy(&pid, record->UserData, sizeof(pid));

    static const wchar_t kImageName[] = L"ImageName";
    PROPERTY_DATA_DESCRIPTOR descriptor{};
    descriptor.PropertyName = static_cast<ULONGLONG>(reinterpret_cast<uintptr_t>(kImageName));
    descriptor.ArrayIndex = ULONG_MAX;
    ULONG size = 0;
    if (TdhGetPropertySize(record, 0, nullptr, 1, &descriptor, &size) != ERROR_SUCCESS ||
        size < sizeof(wchar_t) || size > 65536) {
        return;
    }
    std::vector<wchar_t> buffer(size / sizeof(wchar_t) + 2, L'\0');
    if (TdhGetProperty(record, 0, nullptr, 1, &descriptor, size,
                       reinterpret_cast<PBYTE>(buffer.data())) != ERROR_SUCCESS) {
        return;
    }
    size_t length = 0;
    const size_t capacity = size / sizeof(wchar_t);
    while (length < capacity && buffer[length] != L'\0') ++length;
    if (length > 0) collector->OnProcessStart(pid, std::wstring(buffer.data(), length));
}

VOID WINAPI EtwEventCallback(PEVENT_RECORD record) {
    if (!record || !record->UserData) return;
    const GUID& provider = record->EventHeader.ProviderId;
    if (memcmp(&provider, &kKernelNetworkProvider, sizeof(GUID)) == 0) {
        HandleNetworkEvent(record);
    } else if (memcmp(&provider, &kKernelProcessProvider, sizeof(GUID)) == 0) {
        HandleProcessEvent(record);
    }
}

}  // namespace

void StopCollectorSession() {
    std::vector<uint8_t> properties = MakeProperties();
    auto* props = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(properties.data());
    ControlTraceW(0, kEtwSessionName, props, EVENT_TRACE_CONTROL_STOP);
}

bool RunCollectorSession(Collector& collector, std::wstring& error, HANDLE abortEvent) {
    std::vector<uint8_t> properties = MakeProperties();
    auto* props = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(properties.data());
    TRACEHANDLE session = 0;
    ULONG status = StartTraceW(&session, kEtwSessionName, props);
    if (status == ERROR_ALREADY_EXISTS) {
        StopCollectorSession();
        properties = MakeProperties();
        props = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(properties.data());
        status = StartTraceW(&session, kEtwSessionName, props);
    }
    if (status != ERROR_SUCCESS) {
        error = FormatW(L"StartTraceW failed (%lu). ByteHound needs administrator rights to read per-app traffic.",
                        status);
        return false;
    }

    status = EnableTraceEx2(session, &kKernelNetworkProvider, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                            TRACE_LEVEL_VERBOSE, kKeywordIPv4 | kKeywordIPv6, 0, 0, nullptr);
    if (status != ERROR_SUCCESS) {
        StopCollectorSession();
        error = FormatW(L"EnableTraceEx2(Kernel-Network) failed (%lu)", status);
        return false;
    }
    // Process-start events are tiny and infrequent, and let us name short-lived
    // programs even when ETW delivers their final network bytes after exit.
    EnableTraceEx2(session, &kKernelProcessProvider, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                   TRACE_LEVEL_INFORMATION, kKeywordProcess, 0, 0, nullptr);
    if (abortEvent && WaitForSingleObject(abortEvent, 0) == WAIT_OBJECT_0) {
        // A stop arrived between the SCM RUNNING report and trace creation.
        StopCollectorSession();
        return true;
    }

    EVENT_TRACE_LOGFILEW logfile{};
    logfile.LoggerName = const_cast<LPWSTR>(kEtwSessionName);
    logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    logfile.EventRecordCallback = &EtwEventCallback;
    logfile.Context = &collector;
    TRACEHANDLE trace = OpenTraceW(&logfile);
    if (trace == INVALID_PROCESSTRACE_HANDLE) {
        DWORD openError = GetLastError();
        StopCollectorSession();
        error = FormatW(L"OpenTraceW failed (Win32 error %lu)", openError);
        return false;
    }
    if (abortEvent && WaitForSingleObject(abortEvent, 0) == WAIT_OBJECT_0) {
        CloseTrace(trace);
        StopCollectorSession();
        return true;
    }

    status = ProcessTrace(&trace, 1, nullptr, nullptr);
    CloseTrace(trace);
    StopCollectorSession();
    if (status != ERROR_SUCCESS && status != ERROR_CANCELLED) {
        error = FormatW(L"ProcessTrace failed (%lu)", status);
        return false;
    }
    return true;
}

}  // namespace bh
