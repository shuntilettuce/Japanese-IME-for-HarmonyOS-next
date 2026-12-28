@echo off
rem Build and run the tests of the table that re-chooses words of the same reading (kkc_context.bin). Called from build_test.bat (needs cl on the path)
setlocal
set ROOT=%~dp0..\..
set CORE=%ROOT%\desktop\core
set ENG=%ROOT%\entry\src\main\cpp
set RAW=%ROOT%\entry\src\main\resources\rawfile
set OUT=%~dp0..\build\test_context
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /c /O2 /EHsc /std:c++17 /utf-8 /W3 /arch:AVX2 /Fo"%OUT%\engine_avx2.obj" "%ENG%\engine_avx2.cpp" || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ENG%" /Fo"%OUT%\\" /Fe"%OUT%\context_words_test.exe" "%~dp0context_words_test.cpp" ^
  "%CORE%\converter.cpp" "%CORE%\style.cpp" "%CORE%\store.cpp" "%CORE%\text.cpp" "%CORE%\settings.cpp" "%ENG%\engine.cpp" "%ENG%\glide.cpp" "%ENG%\glide_nn.cpp" "%OUT%\engine_avx2.obj" || exit /b 1
"%OUT%\context_words_test.exe" "%RAW%\kkc_lex.bin" "%RAW%\kkc_model.bin" "%ROOT%\desktop\data\kkc_context.bin" || exit /b 1
exit /b 0
