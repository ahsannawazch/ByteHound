#pragma once

#include "common.h"

namespace bh {

// Runs the tray-resident ByteHound dashboard UI on the calling thread.
// Hidden launch flags: --startup (HKCU Run login launch) and --tray.
// Without either flag the dashboard is shown (or the existing instance is
// activated through a cross-process window message).
int RunUiApp(HINSTANCE instance, int argc, wchar_t** argv);

}  // namespace bh
