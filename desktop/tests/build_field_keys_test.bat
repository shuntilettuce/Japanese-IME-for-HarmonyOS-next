@echo off
rem Build and run field_keys_test.exe against a built DLL (default: desktop\build\dist\shunti_ime_x64.dll). Run windows\build.bat first.
setlocal
set VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build
if not exist "%VCVARS%\vcvarsall.bat" for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VCVARS=%%i\VC\Auxiliary\Build"
where cl >nul 2>nul || call "%VCVARS%\vcvars64.bat" >nul || exit /b 1
set ROOT=%~dp0..\..
set OUT=%~dp0..\build\test_keys
set DLL=%~1
if "%DLL%"=="" set DLL=%~dp0..\build\dist\shunti_ime_x64.dll
if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%\user" || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\entry\src\main\cpp" /Fo"%OUT%\\" /Fe"%OUT%\field_keys_test.exe" ^
  "%~dp0field_keys_test.cpp" /link user32.lib ole32.lib oleaut32.lib uuid.lib || exit /b 1
rem The DLL alone in its folder: it must not start the clipboard or voice programs next to it
mkdir "%OUT%\dll"
copy /y "%DLL%" "%OUT%\dll\shunti_ime_x64.dll" >nul || exit /b 1
> "%OUT%\user\settings.json" echo {"shortcuts_v": 4, "clip_history": false, "mode_tip": false, "shortcuts": ["Henkan=ime_on", "Muhenkan=ime_off", "Ctrl+Space=ime_toggle"]}
> "%OUT%\user\clip_rules.json" echo {"enabled": false}
set SHUNTI_IME_DATA_DIR=%OUT%\user
set SHUNTI_DATA_DIR=%ROOT%\entry\src\main\resources\rawfile
"%OUT%\field_keys_test.exe" "%OUT%\dll\shunti_ime_x64.dll"
exit /b %ERRORLEVEL%
