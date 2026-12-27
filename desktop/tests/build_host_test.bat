@echo off
rem Build host_test.exe (connects to shunti_host.exe over the pipe) into desktop\build\dist_debug. Run build.bat debug first.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set ROOT=%~dp0..\..
set X64=%~dp0..\build\obj_x64_debug
set OUT=%~dp0..\build\host_test
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /DSHUNTI_INPUT_LOG /I"%ROOT%\entry\src\main\cpp" /Fo"%OUT%\\" ^
  "%~dp0host_test.cpp" "%X64%\globals.obj" "%X64%\input_log.obj" "%X64%\composer_api.obj" "%X64%\text.obj" "%X64%\romaji.obj" "%X64%\store.obj" "%X64%\settings.obj" ^
  "%X64%\converter.obj" "%X64%\style.obj" "%X64%\composer.obj" "%X64%\flow.obj" "%X64%\layout.obj" "%X64%\typo_alts.obj" "%X64%\datetime.obj" "%X64%\rephrase.obj" "%X64%\meanings.obj" ^
  "%X64%\engine.obj" "%X64%\glide.obj" "%X64%\glide_nn.obj" "%X64%\engine_avx2.obj" /Fe"%~dp0..\build\dist_debug\host_test.exe" ^
  /link ole32.lib shell32.lib advapi32.lib user32.lib || exit /b 1
