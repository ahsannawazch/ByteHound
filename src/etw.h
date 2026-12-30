#pragma once

#include "collector.h"

namespace bh {

// Runs a private real-time ETW session subscribed to Microsoft-Windows-Kernel-Network.
// Blocks the calling thread until the session is stopped (including by StopCollectorSession).
// Requires administrator or Performance Log Users rights.
bool RunCollectorSession(Collector& collector, std::wstring& error, HANDLE abortEvent = nullptr);

// Thread-safe request to stop the ByteHound trace session. Also cleans up an orphaned session
// left behind by a previous crashed collector.
void StopCollectorSession();

}  // namespace bh
