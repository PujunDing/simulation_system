[CmdletBinding()]
param(
    [string]$Python,
    [string]$Compiler,
    [string]$MakeProgram,
    [ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$BuildName = 'framework'
)

# The default tools match this Windows workstation. Explicit paths take precedence.
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot -Parent
$buildPath = Join-Path $projectRoot "build/$BuildName"
$kitBin = 'D:/software/omnetpp/omnetpp-6.4.0/tools/win32.x86_64/clang64/bin'

function Resolve-Tool([string]$Explicit, [string]$LocalPath, [string]$OnPath) {
    if ($Explicit) { return (Get-Command $Explicit -CommandType Application -ErrorAction Stop).Source }
    if (Test-Path -LiteralPath $LocalPath -PathType Leaf) { return (Get-Item -LiteralPath $LocalPath).FullName }
    return (Get-Command $OnPath -CommandType Application -ErrorAction Stop).Source
}

$pythonExe = Resolve-Tool $Python 'D:/AppData/miniconda3/envs/py311/python.exe' 'python.exe'
$compilerExe = Resolve-Tool $Compiler "$kitBin/clang++.exe" 'clang++.exe'
$makeExe = Resolve-Tool $MakeProgram 'D:/software/msys64/ucrt64/bin/mingw32-make.exe' 'mingw32-make.exe'
$cmakeExe = (Get-Command cmake -CommandType Application).Source
$ctestExe = (Get-Command ctest -CommandType Application).Source
$sessionPath = Join-Path $buildPath ("checks/" + [guid]::NewGuid().ToString('N'))
$tempPath = Join-Path $buildPath 'tmp'
New-Item -Path $sessionPath,$tempPath -ItemType Directory -Force | Out-Null

$previousPath, $previousTemp, $previousTmp = $env:PATH, $env:TEMP, $env:TMP
try {
    $env:PATH = (Split-Path $compilerExe) + ';' + $previousPath
    $env:TEMP = $tempPath
    $env:TMP = $tempPath
    & $pythonExe -B -c "from jsonschema import Draft202012Validator"
    if ($LASTEXITCODE -ne 0) { throw "Install the packages in tests/requirements.txt for $pythonExe." }

    & $cmakeExe -S $projectRoot -B $buildPath -G 'MinGW Makefiles' "-DCMAKE_MAKE_PROGRAM=$makeExe" "-DCMAKE_CXX_COMPILER=$compilerExe" "-DPython3_EXECUTABLE=$pythonExe" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
    if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }

    # The CTest header case performs the actual C++ build. All cases have to pass.
    & $ctestExe --test-dir $buildPath -C Release --output-on-failure --no-tests=error --output-junit (Join-Path $sessionPath 'ctest.xml') --output-log (Join-Path $sessionPath 'ctest.log')
    if ($LASTEXITCODE -ne 0) { throw "Framework checks failed. See $sessionPath" }
    Write-Output "Verified framework contracts. Report: $sessionPath"
}
finally {
    $env:PATH, $env:TEMP, $env:TMP = $previousPath, $previousTemp, $previousTmp
}
