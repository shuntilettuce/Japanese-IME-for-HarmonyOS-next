@echo off
rem Build and run the desktop core test (core_test.exe) with MSVC (Visual Studio 2022 Build Tools)
rem Usage: build_test.bat x64 or build_test.bat arm64 (default: x64)
setlocal
set VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build
rem Build Tools が無い所 (GitHub の runner など) では vswhere で Visual Studio を探す
if not exist "%VCVARS%\vcvarsall.bat" for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VCVARS=%%i\VC\Auxiliary\Build"
if /I "%~1"=="arm64" goto arm64
call "%VCVARS%\vcvars64.bat" >nul || exit /b 1
rem 縦書きの欄での候補の窓の位置
call "%~dp0build_vertical_test.bat" || (echo FAIL vertical & exit /b 1)
rem タスクバーのアイコンの右クリックのメニューの位置
call "%~dp0build_tray_menu_test.bat" || (echo FAIL tray menu & exit /b 1)
set ROOT=%~dp0..\..
set OUT=%~dp0..\build\test
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /c /O2 /EHsc /std:c++17 /utf-8 /W3 /arch:AVX2 /Fo"%OUT%\engine_avx2.obj" "%ROOT%\entry\src\main\cpp\engine_avx2.cpp" || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\entry\src\main\cpp" /Fo"%OUT%\\" /Fe"%OUT%\core_test.exe" ^
  "%~dp0core_test.cpp" "%ROOT%\desktop\core\text.cpp" "%ROOT%\desktop\core\romaji.cpp" "%ROOT%\desktop\core\store.cpp" ^
  "%ROOT%\desktop\core\converter.cpp" "%ROOT%\desktop\core\style.cpp" "%ROOT%\desktop\core\release_info.cpp" "%ROOT%\desktop\core\composer.cpp" "%ROOT%\desktop\core\unknown_words.cpp" "%ROOT%\desktop\core\flow.cpp" "%ROOT%\desktop\core\layout.cpp" "%ROOT%\desktop\core\typo_alts.cpp" "%ROOT%\desktop\core\datetime.cpp" "%ROOT%\desktop\core\rephrase.cpp" "%ROOT%\desktop\core\settings.cpp" "%ROOT%\entry\src\main\cpp\engine.cpp" "%ROOT%\entry\src\main\cpp\glide.cpp" "%ROOT%\entry\src\main\cpp\glide_nn.cpp" "%OUT%\engine_avx2.obj" || exit /b 1
rem 追加の辞書 (userdict.d、issue #86)
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Fo"%OUT%\\" /Fe"%OUT%\userdict_extra_test.exe" "%~dp0userdict_extra_test.cpp" "%ROOT%\desktop\core\store.cpp" "%ROOT%\desktop\core\text.cpp" >nul || exit /b 1
rem 設定・辞書・学習の書き出しと読み込み (12/29)
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Fo"%OUT%\\" /Fe"%OUT%\backup_test.exe" "%~dp0backup_test.cpp" "%ROOT%\desktop\core\backup.cpp" "%ROOT%\desktop\core\flow.cpp" "%ROOT%\desktop\core\store.cpp" "%ROOT%\desktop\core\settings.cpp" "%ROOT%\desktop\core\unknown_words.cpp" "%ROOT%\desktop\core\text.cpp" >nul || exit /b 1
"%OUT%\backup_test.exe" "%OUT%\backupwork" >nul || (echo FAIL backup_test & exit /b 1)
"%OUT%\userdict_extra_test.exe" "%OUT%\udwork" >nul || (echo FAIL userdict_extra_test & exit /b 1)
"%OUT%\core_test.exe" "%ROOT%\entry\src\main\resources\rawfile\kkc_lex.bin" "%ROOT%\entry\src\main\resources\rawfile\kkc_model.bin" "%OUT%\work"
exit /b %ERRORLEVEL%

:arm64
rem ARM64: AVX2 は使わないので engine_avx2.obj をビルドしない (engine.cpp は scalar の経路)
rem Arm の PC では Arm のままのコンパイラ、x64 の PC では x64 から Arm 向けに作るコンパイラ
if /I "%PROCESSOR_ARCHITECTURE%"=="ARM64" (call "%VCVARS%\vcvarsarm64.bat" >nul || exit /b 1) else (call "%VCVARS%\vcvarsamd64_arm64.bat" >nul || exit /b 1)
set ROOT=%~dp0..\..
set OUT=%~dp0..\build\test_arm64
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\entry\src\main\cpp" /Fo"%OUT%\\" /Fe"%OUT%\core_test.exe" ^
  "%~dp0core_test.cpp" "%ROOT%\desktop\core\text.cpp" "%ROOT%\desktop\core\romaji.cpp" "%ROOT%\desktop\core\store.cpp" ^
  "%ROOT%\desktop\core\converter.cpp" "%ROOT%\desktop\core\style.cpp" "%ROOT%\desktop\core\release_info.cpp" "%ROOT%\desktop\core\composer.cpp" "%ROOT%\desktop\core\unknown_words.cpp" "%ROOT%\desktop\core\flow.cpp" "%ROOT%\desktop\core\layout.cpp" "%ROOT%\desktop\core\typo_alts.cpp" "%ROOT%\desktop\core\datetime.cpp" "%ROOT%\desktop\core\rephrase.cpp" "%ROOT%\desktop\core\settings.cpp" "%ROOT%\entry\src\main\cpp\engine.cpp" "%ROOT%\entry\src\main\cpp\glide.cpp" "%ROOT%\entry\src\main\cpp\glide_nn.cpp" || exit /b 1
"%OUT%\core_test.exe" "%ROOT%\entry\src\main\resources\rawfile\kkc_lex.bin" "%ROOT%\entry\src\main\resources\rawfile\kkc_model.bin" "%OUT%\work"
exit /b %ERRORLEVEL%
