@echo off
rem Build and run the tests of the candidate window position in vertical writing (縦書き). Called from build_test.bat (needs cl on the path)
setlocal
set ROOT=%~dp0..\..
set CORE=%ROOT%\desktop\core
set WIN=%ROOT%\desktop\windows
rem cand_window.cpp が使う窓 (提案中の PR の meaning_window.cpp など) も一緒に入れる
set OUT=%~dp0..\build\test_vertical
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\entry\src\main\cpp" /Fo"%OUT%\\" /Fe"%OUT%\vertical_pos_test.exe" ^
  "%~dp0vertical_pos_test.cpp" "%WIN%\*_window.cpp" "%WIN%\theme_ui.cpp" "%WIN%\strings.cpp" "%CORE%\text.cpp" "%CORE%\settings.cpp" "%CORE%\store.cpp" ^
  /link user32.lib gdi32.lib ole32.lib oleaut32.lib uuid.lib advapi32.lib dwmapi.lib gdiplus.lib imm32.lib || exit /b 1
"%OUT%\vertical_pos_test.exe" || exit /b 1
exit /b 0
