# 常駐のプロセスを試し用の置き場 (学習・設定なし) で起動し、host_test.exe でつないで打つ。終わったら常駐のプロセスを止める。
# 本物の常駐のプロセスが動いていると、そちらにつないでしまうので止めてから (同じパイプの名前)
$ErrorActionPreference = 'Stop'
$dist = Join-Path $PSScriptRoot '..\build\dist_debug'
if (Get-Process -Name 'shunti_host' -ErrorAction SilentlyContinue) { throw 'shunti_host が動いています。止めてから試してください' }
$work = Join-Path $env:TEMP 'shunti_host_test'
New-Item -ItemType Directory -Force -Path $work | Out-Null
$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = Join-Path $dist 'shunti_host.exe'
$psi.UseShellExecute = $false
$psi.EnvironmentVariables['SHUNTI_IME_DATA_DIR'] = $work
$host_p = [System.Diagnostics.Process]::Start($psi)
try {
    Start-Sleep -Milliseconds 300
    & (Join-Path $dist 'host_test.exe')
    $code = $LASTEXITCODE
} finally {
    Stop-Process -Id $host_p.Id -Force -ErrorAction SilentlyContinue
}
exit $code
