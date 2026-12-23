# Make the distributable zip from desktop\build\dist (run build.bat first).
#   powershell -ExecutionPolicy Bypass -File package.ps1 -Version 0.1.0 [-Out <folder>]
param([Parameter(Mandatory = $true)][string]$Version, [string]$Out)
$ErrorActionPreference = 'Stop'
$dist = Join-Path $PSScriptRoot '..\build\dist'
if (-not $Out) { $Out = Join-Path $PSScriptRoot '..\build' }
$name = "shunti-IME-windows-$Version"
$stage = Join-Path $env:TEMP $name
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage | Out-Null
$files = 'install.bat', 'uninstall.bat', 'install.ps1', 'README.txt', 'LICENSE.txt', 'shunti_settings.exe', 'shunti_hand.exe', 'shunti_clip.exe', 'shunti_kana_fix.exe',
         'shunti_settings_arm64.exe', 'shunti_hand_arm64.exe', 'shunti_clip_arm64.exe', 'shunti_kana_fix_arm64.exe',
         'shunti_ime_x64.dll', 'shunti_ime_x86.dll', 'shunti_ime_arm64.dll', 'kkc_lex.bin', 'kkc_model.bin', 'kkc_variants.tsv', 'kkc_register.bin', 'kkc_synonyms.tsv', 'kkc_proof.tsv', 'kkc_model_light.bin', 'kkc_model_s2.bin', 'kkc_model_m5.bin',
         'kkc_model_pure.bin', 'kkc_lex_clean.bin', 'kkc_variants_clean.tsv',
         'shunti_host.exe', 'shunti_voice.exe', 'shunti_host_arm64.exe', 'shunti_voice_arm64.exe', 'voice_e3.bin', 'voice_xs3l0.bin', 'voice_hear_ops.tsv', 'voice_variants.tsv'   # 0.8.4: 常駐のプロセスと声の入力 (ES4 int8 + XS4L BD)
foreach ($f in $files) { Copy-Item (Join-Path $dist $f) (Join-Path $stage $f) }
# キー配列の表 (install.ps1 が layout_*.tsv を全部写す)
Get-ChildItem -LiteralPath $dist -Filter 'layout_*.tsv' -File | Copy-Item -Destination $stage
$zip = Join-Path $Out "$name.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $stage -DestinationPath $zip -CompressionLevel Optimal
Remove-Item $stage -Recurse -Force
Get-Item $zip | Select-Object FullName, Length
