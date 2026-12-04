[CmdletBinding()]
param([string]$Python = 'D:/AppData/miniconda3/envs/py311/python.exe')
# Run genuine network, endpoint, archive and Qt checks. All scratch data lives under this project.
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$evidence = Join-Path $project ('build/system-checks/' + [guid]::NewGuid().ToString('N'))
$tmp = Join-Path $evidence 'tmp'
New-Item -ItemType Directory -Path $tmp -Force | Out-Null
$oldTemp, $oldTmp, $oldIO, $oldBytecode = $env:TEMP, $env:TMP, $env:PYTHONIOENCODING, $env:PYTHONDONTWRITEBYTECODE
Push-Location -LiteralPath $project
try {
    $env:TEMP = $tmp
    $env:TMP = $tmp
    $env:PYTHONIOENCODING = 'utf-8'
    $env:PYTHONDONTWRITEBYTECODE = '1'
    & "$PSScriptRoot/check-framework.ps1" -Python $Python -BuildName framework |
        Tee-Object -FilePath (Join-Path $evidence 'framework.log')
    & $Python -B -m pytest -q -p no:cacheprovider --import-mode=importlib --basetemp (Join-Path $evidence 'pytest-temp') --junitxml (Join-Path $evidence 'transport.xml') tests/test_runtime.py tests/test_session.py tests/test_freeze.py tests/network tests/vobree tests/webrtc
    if ($LASTEXITCODE -ne 0) { throw "传输或复算检查失败。证据目录 $evidence" }
    & "$PSScriptRoot/start-desktop.ps1" -Test -Python $Python |
        Tee-Object -FilePath (Join-Path $evidence 'desktop.log')
    Copy-Item -LiteralPath "$project/build/desktop-qt6/qt-test.xml" -Destination $evidence
    foreach ($name in 'qt-cloud-recovery.png','qt-stereo-comparison.png','qt-cupertino-setup.png','qt-cupertino-vr.png') {
        Copy-Item -LiteralPath (Join-Path "$project/build/desktop-qt6" $name) -Destination $evidence
    }
    Write-Output "完整系统检查通过。$evidence"
}
finally {
    Pop-Location
    $env:TEMP, $env:TMP, $env:PYTHONIOENCODING, $env:PYTHONDONTWRITEBYTECODE = $oldTemp, $oldTmp, $oldIO, $oldBytecode
}
