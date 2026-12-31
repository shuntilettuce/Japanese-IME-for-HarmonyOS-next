@echo off
rem Build and run the tests of the taskbar icon menu position. Called from build_test.bat (needs cl on the path)
setlocal
set OUT=%~dp0..\build\test_tray_menu
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo"%OUT%\\" /Fe"%OUT%\tray_menu_test.exe" ^
  "%~dp0tray_menu_test.cpp" /link user32.lib || exit /b 1
"%OUT%\tray_menu_test.exe" || exit /b 1
exit /b 0
