#pragma once

#include "common.h"

namespace bh {

int RunServiceDispatcher();
int RunProbe(int seconds, const std::wstring& dataDir, const std::wstring& reportPath);

}  // namespace bh
