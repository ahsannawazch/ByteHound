#include "service.h"

#include <windows.h>
#include <shellapi.h>
#include <cstdlib>
#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 5) {
        if (argv) LocalFree(argv);
        return 3;
    }
    int seconds = _wtoi(argv[2]);
    int result = bh::RunProbe(seconds, argv[3], argv[4]);
    LocalFree(argv);
    return result;
}
