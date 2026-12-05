@echo off
rem Build typo_cache_check.exe (checks that the typo window cache in engine.cpp does not change any conversion). Usage is at the top of the .cpp
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set ROOT=%~dp0..\..
set OUT=%~dp0..\build\perf
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /c /O2 /EHsc /std:c++17 /utf-8 /W3 /arch:AVX2 /Fo"%OUT%\engine_avx2.obj" "%ROOT%\entry\src\main\cpp\engine_avx2.cpp" || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\entry\src\main\cpp" /Fo"%OUT%\\" /Fe"%OUT%\typo_cache_check.exe" ^
  "%~dp0typo_cache_check.cpp" "%ROOT%\desktop\core\text.cpp" "%ROOT%\desktop\core\store.cpp" "%ROOT%\desktop\core\converter.cpp" "%ROOT%\desktop\core\style.cpp" ^
  "%ROOT%\entry\src\main\cpp\engine.cpp" "%ROOT%\entry\src\main\cpp\glide.cpp" "%ROOT%\entry\src\main\cpp\glide_nn.cpp" "%OUT%\engine_avx2.obj" || exit /b 1
