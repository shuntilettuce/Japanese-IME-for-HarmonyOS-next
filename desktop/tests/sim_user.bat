@echo off
rem Build sim_user.exe (simulated typists driving the desktop core) and run it: sim_user.bat <cases.tsv> [examples.tsv]
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set ROOT=%~dp0..\..
set OUT=%~dp0..\build\sim
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /c /O2 /EHsc /std:c++17 /utf-8 /W3 /arch:AVX2 /Fo"%OUT%\engine_avx2.obj" "%ROOT%\entry\src\main\cpp\engine_avx2.cpp" || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\entry\src\main\cpp" /Fo"%OUT%\\" /Fe"%OUT%\sim_user.exe" ^
  "%~dp0sim_user.cpp" "%ROOT%\desktop\core\text.cpp" "%ROOT%\desktop\core\romaji.cpp" "%ROOT%\desktop\core\store.cpp" ^
  "%ROOT%\desktop\core\converter.cpp" "%ROOT%\desktop\core\style.cpp" "%ROOT%\desktop\core\release_info.cpp" "%ROOT%\desktop\core\composer.cpp" "%ROOT%\desktop\core\unknown_words.cpp" "%ROOT%\desktop\core\flow.cpp" "%ROOT%\desktop\core\layout.cpp" "%ROOT%\desktop\core\typo_alts.cpp" "%ROOT%\desktop\core\datetime.cpp" "%ROOT%\entry\src\main\cpp\engine.cpp" "%OUT%\engine_avx2.obj" || exit /b 1
"%OUT%\sim_user.exe" "%ROOT%\entry\src\main\resources\rawfile\kkc_lex.bin" "%ROOT%\entry\src\main\resources\rawfile\kkc_model.bin" %*
