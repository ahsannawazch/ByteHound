@echo off
setlocal
rem ByteHound uninstaller wrapper.
rem Uninstall.ps1 self-elevates through UAC when needed; accept the prompt to continue.
rem Usage: Uninstall.cmd [-RemoveData] [-Quiet] [-InstallDir "C:\path\ByteHound"]
rem By default usage journals and logs under %ProgramData%\ByteHound are kept.

set "NL_PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
rem If this cmd.exe is 32-bit on 64-bit Windows, use the native 64-bit PowerShell
rem so the default install folder is the real Program Files.
if defined PROCESSOR_ARCHITEW6432 set "NL_PS=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"

"%NL_PS%" -NoProfile -ExecutionPolicy Bypass -File "%~dp0Uninstall.ps1" %*
set "NL_RC=%ERRORLEVEL%"
if not "%NL_RC%"=="0" echo ByteHound uninstall did not complete with exit code %NL_RC%. 1>&2
exit /b %NL_RC%
