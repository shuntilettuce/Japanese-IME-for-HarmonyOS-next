@echo off
rem Build the Windows version (TSF text service DLL + settings app) with MSVC (Visual Studio 2022 Build Tools).
rem x64, x86 and ARM64X DLLs are needed (x64 apps, 32-bit apps and ARM64/x64 apps each load their own).
rem The x64 settings app is built as-is; the helper exes also get ARM64 builds (suffix _arm64).
rem   build.bat         release build into desktop\build\dist (no input log code at all). package.ps1 makes the zip from dist only.
rem   build.bat debug   debug build WITH the input log (SHUNTI_INPUT_LOG) into desktop\build\dist_debug. Never distribute it.
setlocal
set HERE=%~dp0
set ROOT=%HERE%..\..
set DIST=%HERE%..\build\dist
set DEFS=
set SUFFIX=
if /I "%~1"=="debug" (
  set DIST=%HERE%..\build\dist_debug
  set DEFS=/DSHUNTI_INPUT_LOG
  set SUFFIX=_debug
)
set VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build
set CORE=%ROOT%\desktop\core
if not exist "%DIST%" mkdir "%DIST%"

call :build x64 vcvars64.bat || exit /b 1
call :build x86 vcvarsamd64_x86.bat || exit /b 1
call :build arm64 vcvarsamd64_arm64.bat || exit /b 1
call :settings || exit /b 1
call :settings_arm64 || exit /b 1

rem dictionary and model (copied only when changed)
xcopy /D /Y /Q "%ROOT%\entry\src\main\resources\rawfile\kkc_lex.bin" "%DIST%\" >nul
xcopy /D /Y /Q "%ROOT%\entry\src\main\resources\rawfile\kkc_model.bin" "%DIST%\" >nul
xcopy /D /Y /Q "%ROOT%\entry\src\main\resources\rawfile\kkc_variants.tsv" "%DIST%\" >nul
xcopy /D /Y /Q "%ROOT%\entry\src\main\resources\rawfile\kkc_register.bin" "%DIST%\" >nul
xcopy /D /Y /Q "%ROOT%\entry\src\main\resources\rawfile\kkc_synonyms.tsv" "%DIST%\" >nul
xcopy /D /Y /Q "%ROOT%\entry\src\main\resources\rawfile\kkc_proof.tsv" "%DIST%\" >nul
rem light / high conversion models (models\, fetched by tools\fetch_ai_assets.py; optional)
if exist "%ROOT%\models\kkc_model_light.bin" xcopy /D /Y /Q "%ROOT%\models\kkc_model_light.bin" "%DIST%\" >nul
if exist "%ROOT%\models\kkc_model_s2.bin" copy /Y "%ROOT%\models\kkc_model_s2.bin" "%DIST%\" >nul
if exist "%ROOT%\models\kkc_model_m5.bin" copy /Y "%ROOT%\models\kkc_model_m5.bin" "%DIST%\" >nul
rem clean set (PureXS + clean dictionary, 2026-11-12): model, dictionary and variants go together
if exist "%ROOT%\models\kkc_model_pure.bin" xcopy /D /Y /Q "%ROOT%\models\kkc_model_pure.bin" "%DIST%\" >nul
if exist "%ROOT%\models\kkc_lex_clean.bin" xcopy /D /Y /Q "%ROOT%\models\kkc_lex_clean.bin" "%DIST%\" >nul
if exist "%ROOT%\models\kkc_variants_clean.tsv" xcopy /D /Y /Q "%ROOT%\models\kkc_variants_clean.tsv" "%DIST%\" >nul
rem voice input parts (optional, not in git): models\voice_trie.bin (辞書の読みの発音の木) and models\voice_e1.bin (音響モデル)
rem 音声入力 (β、11/23): E2plus2 の音素 (voice_e2ph.bin)・音素の辞書 (voice_lex_ph.bin)・XS2L (voice_xs2l.bin)・聞き間違いの表・表記ゆれの表
if exist "%ROOT%\models\voice_hear_ops.tsv" xcopy /D /Y /Q "%ROOT%\models\voice_hear_ops.tsv" "%DIST%\" >nul
if exist "%ROOT%\models\voice_variants.tsv" xcopy /D /Y /Q "%ROOT%\models\voice_variants.tsv" "%DIST%\" >nul
rem 声の入力 (12/01): E3b の音素とキメラ音素 (voice_e3.bin)・XS3L0 (voice_xs3l0.bin)。あれば文節ツリーの画面 (辞書と表は上と同じ)
rem 12/09: voice input uses only voice_e3.bin (ES4, int8) + voice_xs3l0.bin (XS4L BD). voice_lex_ph.bin is built from kkc_lex.bin on first use
if exist "%ROOT%\models\voice_e3.bin" xcopy /D /Y /Q "%ROOT%\models\voice_e3.bin" "%DIST%\" >nul
if exist "%ROOT%\models\voice_xs3l0.bin" xcopy /D /Y /Q "%ROOT%\models\voice_xs3l0.bin" "%DIST%\" >nul
copy /Y "%HERE%install.ps1" "%DIST%\" >nul
copy /Y "%HERE%install.bat" "%DIST%\" >nul
copy /Y "%HERE%uninstall.bat" "%DIST%\" >nul
copy /Y "%HERE%README.txt" "%DIST%\" >nul
copy /Y "%HERE%LICENSE.txt" "%DIST%\" >nul
rem キー配列の表 (desktop\layouts\*.tsv -> layout_<名前>.tsv。インストール先の DLL の隣に置く)
for %%f in ("%ROOT%\desktop\layouts\*.tsv") do copy /Y "%%f" "%DIST%\layout_%%~nxf" >nul
echo built: %DIST%
exit /b 0

:build
setlocal
call "%VCVARS%\%2" >nul || exit /b 1
set OBJ=%HERE%..\build\obj_%1%SUFFIX%
if not exist "%OBJ%" mkdir "%OBJ%"
rc /nologo %DEFS% /fo "%OBJ%\shunti_ime.res" "%HERE%shunti_ime.rc" || exit /b 1
cl /nologo /c /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% ^
  /I"%ROOT%\entry\src\main\cpp" /Fo"%OBJ%\\" ^
  "%HERE%dllmain.cpp" "%HERE%globals.cpp" "%HERE%text_service.cpp" "%HERE%cand_window.cpp" "%HERE%display_attr.cpp" "%HERE%langbar.cpp" ^
  "%HERE%input_log.cpp" "%HERE%composer_api.cpp" "%HERE%strings.cpp" "%CORE%\text.cpp" "%CORE%\romaji.cpp" "%CORE%\store.cpp" "%CORE%\settings.cpp" ^
  "%CORE%\converter.cpp" "%CORE%\style.cpp" "%CORE%\composer.cpp" "%CORE%\unknown_words.cpp" "%CORE%\flow.cpp" "%CORE%\layout.cpp" "%CORE%\typo_alts.cpp" "%CORE%\datetime.cpp" "%CORE%\rephrase.cpp" "%ROOT%\entry\src\main\cpp\engine.cpp" "%ROOT%\entry\src\main\cpp\glide.cpp" "%ROOT%\entry\src\main\cpp\glide_nn.cpp" || exit /b 1
if /I "%1"=="arm64" goto build_arm64x
rem 変換エンジンの AVX2 版の計算だけは /arch:AVX2 で (使うのは CPU が対応しているときだけ。engine_simd.h を参照)
cl /nologo /c /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /arch:AVX2 %DEFS% /Fo"%OBJ%\\" ^
  "%ROOT%\entry\src\main\cpp\engine_avx2.cpp" || exit /b 1
link /nologo /DLL /guard:cf /DEF:"%HERE%shunti_ime.def" /OUT:"%DIST%\shunti_ime_%1.dll" "%OBJ%\*.obj" "%OBJ%\shunti_ime.res" ^
  ole32.lib oleaut32.lib uuid.lib advapi32.lib user32.lib gdi32.lib shell32.lib dwmapi.lib gdiplus.lib || exit /b 1
del "%DIST%\shunti_ime_%1.exp" "%DIST%\shunti_ime_%1.lib" 2>nul
exit /b 0

:build_arm64x
rem ARM64 は AVX2 を持たないので engine_avx2.cpp をビルドしない (scalar の経路だけ)
rem ARM64X の DLL (ARM64 版と /arm64EC 版を両方作って 1 つの DLL にする。x64 のアプリは /arm64EC の側を読む)
rem x64 と ARM64 は 64 ビットのレジストリの見え方が同じなので、CLSID の登録は 1 つの DLL で済ませる (x64 のアプリも同じ登録を見る)
set OBJEC=%HERE%..\build\obj_%1ec%SUFFIX%
if not exist "%OBJEC%" mkdir "%OBJEC%"
cl /nologo /c /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% /arm64EC ^
  /I"%ROOT%\entry\src\main\cpp" /Fo"%OBJEC%\\" ^
  "%HERE%dllmain.cpp" "%HERE%globals.cpp" "%HERE%text_service.cpp" "%HERE%cand_window.cpp" "%HERE%display_attr.cpp" "%HERE%langbar.cpp" ^
  "%HERE%input_log.cpp" "%HERE%composer_api.cpp" "%HERE%strings.cpp" "%CORE%\text.cpp" "%CORE%\romaji.cpp" "%CORE%\store.cpp" "%CORE%\settings.cpp" ^
  "%CORE%\converter.cpp" "%CORE%\style.cpp" "%CORE%\composer.cpp" "%CORE%\unknown_words.cpp" "%CORE%\flow.cpp" "%CORE%\layout.cpp" "%CORE%\typo_alts.cpp" "%CORE%\datetime.cpp" "%CORE%\rephrase.cpp" "%ROOT%\entry\src\main\cpp\engine.cpp" "%ROOT%\entry\src\main\cpp\glide.cpp" "%ROOT%\entry\src\main\cpp\glide_nn.cpp" || exit /b 1
link /nologo /DLL /MACHINE:ARM64X /guard:cf /DEF:"%HERE%shunti_ime.def" /DEFARM64NATIVE:"%HERE%shunti_ime.def" /OUT:"%DIST%\shunti_ime_%1.dll" ^
  "%OBJ%\*.obj" "%OBJEC%\*.obj" "%OBJ%\shunti_ime.res" ^
  ole32.lib oleaut32.lib uuid.lib advapi32.lib user32.lib gdi32.lib shell32.lib dwmapi.lib gdiplus.lib || exit /b 1
del "%DIST%\shunti_ime_%1.exp" "%DIST%\shunti_ime_%1.lib" 2>nul
exit /b 0

:settings
rem settings app: plain Win32 controls (common controls v6 for the list view)
setlocal
call "%VCVARS%\vcvars64.bat" >nul || exit /b 1
set OBJ=%HERE%..\build\obj_settings%SUFFIX%
if not exist "%OBJ%" mkdir "%OBJ%"
rc /nologo %DEFS% /fo "%OBJ%\settings_app.res" "%HERE%settings_app.rc" || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% /Fo"%OBJ%\\" ^
  "%HERE%settings_app.cpp" "%HERE%strings.cpp" "%HERE%update.cpp" "%CORE%\release_info.cpp" "%CORE%\text.cpp" "%CORE%\store.cpp" "%CORE%\flow.cpp" "%CORE%\settings.cpp" /Fe"%DIST%\shunti_settings.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\settings_app.res" comctl32.lib comdlg32.lib shell32.lib ole32.lib user32.lib gdi32.lib winhttp.lib ^
  /MANIFEST:EMBED "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'" || exit /b 1
rem one-shot learned.json repair run by install.ps1 (uses the x64 objects of the DLL)
set X64=%HERE%..\build\obj_x64%SUFFIX%
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\entry\src\main\cpp" /Fo"%OBJ%\\" ^
  "%HERE%kana_fix.cpp" "%X64%\text.obj" "%X64%\store.obj" "%X64%\converter.obj" "%X64%\style.obj" "%X64%\engine.obj" "%X64%\glide.obj" "%X64%\glide_nn.obj" "%X64%\engine_avx2.obj" /Fe"%DIST%\shunti_kana_fix.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf shell32.lib ole32.lib || exit /b 1
rem resident conversion process (shunti_host.exe, 12/06): holds the engine, learning and the composers; the DLL talks to it over a named pipe
rem (uses the x64 objects of the DLL)
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% /I"%ROOT%\entry\src\main\cpp" /Fo"%OBJ%\\" ^
  "%HERE%host_app.cpp" "%X64%\globals.obj" "%X64%\input_log.obj" "%X64%\composer_api.obj" "%X64%\text.obj" "%X64%\romaji.obj" "%X64%\store.obj" "%X64%\settings.obj" ^
  "%X64%\converter.obj" "%X64%\style.obj" "%X64%\composer.obj" "%X64%\unknown_words.obj" "%X64%\flow.obj" "%X64%\layout.obj" "%X64%\typo_alts.obj" "%X64%\datetime.obj" "%X64%\rephrase.obj" ^
  "%X64%\engine.obj" "%X64%\glide.obj" "%X64%\glide_nn.obj" "%X64%\engine_avx2.obj" /Fe"%DIST%\shunti_host.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf ole32.lib shell32.lib advapi32.lib user32.lib || exit /b 1
rem web installer: downloads the latest Windows release from GitHub and runs install.ps1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo"%OBJ%\\" ^
  "%HERE%setup.cpp" "%HERE%strings.cpp" "%HERE%update.cpp" "%CORE%\release_info.cpp" "%CORE%\text.cpp" /Fe"%HERE%..\build\shunti-IME-setup.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\settings_app.res" shell32.lib user32.lib winhttp.lib ^
  /MANIFEST:EMBED "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'" || exit /b 1
rem handwriting pad: Windows の日本語の手書き認識 (Windows.UI.Input.Inking、C++/WinRT) を呼ぶ小さな窓。モデルは持たない
rc /nologo %DEFS% /fo "%OBJ%\hand_app.res" "%HERE%hand_app.rc" || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% /Fo"%OBJ%\\" ^
  "%HERE%hand_app.cpp" "%HERE%strings.cpp" /Fe"%DIST%\shunti_hand.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\hand_app.res" windowsapp.lib user32.lib gdi32.lib || exit /b 1
rem voice input: 録音してこの PC の中で認識する小さな窓 (voice_app.cpp・voice_core.h)。変換は IME と同じエンジン
rc /nologo %DEFS% /fo "%OBJ%\voice_app.res" "%HERE%voice_app.rc" || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /D_USE_MATH_DEFINES %DEFS% /I"%ROOT%\entry\src\main\cpp" /Fo"%OBJ%\\" ^
  "%HERE%voice_app.cpp" "%HERE%strings.cpp" "%X64%\engine.obj" "%X64%\glide.obj" "%X64%\glide_nn.obj" "%X64%\engine_avx2.obj" /Fe"%DIST%\shunti_voice.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\voice_app.res" user32.lib gdi32.lib winmm.lib shell32.lib ole32.lib || exit /b 1
rem clipboard history: 常駐してコピーを記録し、Zori-chan の右クリック・ショートカットで履歴の窓を出す (clip_app.cpp)
rc /nologo %DEFS% /fo "%OBJ%\clip_app.res" "%HERE%clip_app.rc" || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% /Fo"%OBJ%\\" ^
  "%HERE%clip_app.cpp" "%HERE%strings.cpp" /Fe"%DIST%\shunti_clip.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\clip_app.res" user32.lib gdi32.lib gdiplus.lib shell32.lib shlwapi.lib ole32.lib advapi32.lib || exit /b 1
exit /b 0

:settings_arm64
rem ARM64 版の助っ人 (設定・声・手書き・クリップボード・常駐・かなの直し)。ARM64 の PC で x64 のエミュレーションを使わずに済むように
setlocal
call "%VCVARS%\vcvarsamd64_arm64.bat" >nul || exit /b 1
set OBJ=%HERE%..\build\obj_settings_arm64%SUFFIX%
if not exist "%OBJ%" mkdir "%OBJ%"
set A64=%HERE%..\build\obj_arm64%SUFFIX%
rc /nologo %DEFS% /fo "%OBJ%\settings_app.res" "%HERE%settings_app.rc" || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% /Fo"%OBJ%\\" ^
  "%HERE%settings_app.cpp" "%HERE%strings.cpp" "%HERE%update.cpp" "%CORE%\release_info.cpp" "%CORE%\text.cpp" "%CORE%\store.cpp" "%CORE%\flow.cpp" "%CORE%\settings.cpp" /Fe"%DIST%\shunti_settings_arm64.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\settings_app.res" comctl32.lib comdlg32.lib shell32.lib ole32.lib user32.lib gdi32.lib winhttp.lib ^
  /MANIFEST:EMBED "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'" || exit /b 1
rem one-shot learned.json repair run by install.ps1 (uses the arm64 objects of the DLL; no AVX2 on ARM64)
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\entry\src\main\cpp" /Fo"%OBJ%\\" ^
  "%HERE%kana_fix.cpp" "%A64%\text.obj" "%A64%\store.obj" "%A64%\converter.obj" "%A64%\style.obj" "%A64%\engine.obj" "%A64%\glide.obj" "%A64%\glide_nn.obj" /Fe"%DIST%\shunti_kana_fix_arm64.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf shell32.lib ole32.lib || exit /b 1
rem resident conversion process (shunti_host.exe, 12/06): arm64 version (uses the arm64 objects of the DLL)
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% /I"%ROOT%\entry\src\main\cpp" /Fo"%OBJ%\\" ^
  "%HERE%host_app.cpp" "%A64%\globals.obj" "%A64%\input_log.obj" "%A64%\composer_api.obj" "%A64%\text.obj" "%A64%\romaji.obj" "%A64%\store.obj" "%A64%\settings.obj" ^
  "%A64%\converter.obj" "%A64%\style.obj" "%A64%\composer.obj" "%A64%\unknown_words.obj" "%A64%\flow.obj" "%A64%\layout.obj" "%A64%\typo_alts.obj" "%A64%\datetime.obj" "%A64%\rephrase.obj" ^
  "%A64%\engine.obj" "%A64%\glide.obj" "%A64%\glide_nn.obj" /Fe"%DIST%\shunti_host_arm64.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf ole32.lib shell32.lib advapi32.lib user32.lib || exit /b 1
rem web installer: arm64 version
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo"%OBJ%\\" ^
  "%HERE%setup.cpp" "%HERE%strings.cpp" "%HERE%update.cpp" "%CORE%\release_info.cpp" "%CORE%\text.cpp" /Fe"%HERE%..\build\shunti-IME-setup-arm64.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\settings_app.res" shell32.lib user32.lib winhttp.lib ^
  /MANIFEST:EMBED "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'" || exit /b 1
rem handwriting pad: arm64 version
rc /nologo %DEFS% /fo "%OBJ%\hand_app.res" "%HERE%hand_app.rc" || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% /Fo"%OBJ%\\" ^
  "%HERE%hand_app.cpp" "%HERE%strings.cpp" /Fe"%DIST%\shunti_hand_arm64.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\hand_app.res" windowsapp.lib user32.lib gdi32.lib || exit /b 1
rem voice input: arm64 version (no AVX2 objects)
rc /nologo %DEFS% /fo "%OBJ%\voice_app.res" "%HERE%voice_app.rc" || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /D_USE_MATH_DEFINES %DEFS% /I"%ROOT%\entry\src\main\cpp" /Fo"%OBJ%\\" ^
  "%HERE%voice_app.cpp" "%HERE%strings.cpp" "%A64%\engine.obj" "%A64%\glide.obj" "%A64%\glide_nn.obj" /Fe"%DIST%\shunti_voice_arm64.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\voice_app.res" user32.lib gdi32.lib winmm.lib shell32.lib ole32.lib || exit /b 1
rem clipboard history: arm64 version
rc /nologo %DEFS% /fo "%OBJ%\clip_app.res" "%HERE%clip_app.rc" || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /GS /guard:cf /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS %DEFS% /Fo"%OBJ%\\" ^
  "%HERE%clip_app.cpp" "%HERE%strings.cpp" /Fe"%DIST%\shunti_clip_arm64.exe" ^
  /link /SUBSYSTEM:WINDOWS /guard:cf "%OBJ%\clip_app.res" user32.lib gdi32.lib gdiplus.lib shell32.lib shlwapi.lib ole32.lib advapi32.lib || exit /b 1
exit /b 0
