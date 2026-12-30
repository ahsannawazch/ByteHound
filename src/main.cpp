#include "service.h"
#include "ui.h"

#include <shellapi.h>
#include <cstdlib>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;

    int result = 1;
    if (argc >= 2 && wcscmp(argv[1], L"--service") == 0) {
        result = bh::RunServiceDispatcher();
    } else if (argc >= 5 && wcscmp(argv[1], L"--probe") == 0) {
        result = bh::RunProbe(_wtoi(argv[2]), argv[3], argv[4]);
    } else {
        result = bh::RunUiApp(instance, argc, argv);
    }
    LocalFree(argv);
    return result;
}
