@echo off
setlocal
cd /d "%~dp0.."
where cl >nul 2>nul
if errorlevel 1 (
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat"
)
cl /nologo /std:c11 /O2 /W3 /utf-8 /MT /D_CRT_SECURE_NO_WARNINGS windows\main.c /Fe:MouseBlur.exe /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib
exit /b %errorlevel%
