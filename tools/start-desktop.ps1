[CmdletBinding()]
param(
    [string]$Archive,
    [switch]$Test,
    [switch]$BuildOnly,
    [string]$Python,
    [string]$QtKit,
    [string]$Make,
    [ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$BuildName = 'desktop-qt6'
)
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$build = Join-Path $project "build/$BuildName"

# Flags override environment settings; retain the original workstation defaults when installed.
function Resolve-Executable([string]$Value, [string[]]$Candidates, [string]$Setting) {
    if (-not $Value) {
        $Value = $Candidates | Where-Object { $_ } | Where-Object {
            Get-Command -Name $_ -CommandType Application -ErrorAction SilentlyContinue
        } | Select-Object -First 1
    }
    if ($Value) {
        $found = Get-Command -Name $Value -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) { return $found.Source }
    }
    throw "Executable not found. Set $Setting."
}

if (-not $Python) { $Python = $env:SIM_WORKBENCH_PYTHON }
$Python = Resolve-Executable $Python @(
    "$project/.venv/Scripts/python.exe",
    'D:/AppData/miniconda3/envs/py311/python.exe',
    'python.exe'
) '-Python or SIM_WORKBENCH_PYTHON'

if (-not $QtKit) { $QtKit = $env:SIM_QT_KIT }
if (-not $QtKit -and $env:SIM_OMNET_ROOT) {
    $QtKit = Join-Path $env:SIM_OMNET_ROOT 'tools/win32.x86_64/clang64'
}
if (-not $QtKit) { $QtKit = 'D:/software/omnetpp/omnetpp-6.4.0/tools/win32.x86_64/clang64' }
if (-not (Test-Path -LiteralPath "$QtKit/bin/clang++.exe" -PathType Leaf) -or
    -not (Test-Path -LiteralPath "$QtKit/lib/cmake/Qt6/Qt6Config.cmake" -PathType Leaf)) {
    throw 'Clang64 Qt 6 kit not found. Set -QtKit or SIM_QT_KIT to the kit directory.'
}
$QtKit = (Resolve-Path -LiteralPath $QtKit).Path

if (-not $Make) { $Make = $env:SIM_MINGW_MAKE }
$Make = Resolve-Executable $Make @(
    "$QtKit/bin/mingw32-make.exe",
    'D:/software/msys64/ucrt64/bin/mingw32-make.exe',
    'mingw32-make.exe'
) '-Make or SIM_MINGW_MAKE'
$env:PATH = "$QtKit/bin;$env:PATH"
$env:QT_PLUGIN_PATH = "$QtKit/share/qt6/plugins"
$env:SIM_PROJECT_ROOT = $project
$env:SIM_WORKBENCH_PYTHON = $Python
$env:PYTHONUTF8 = '1'
& cmake -S "$project/desktop" -B $build -G 'MinGW Makefiles' "-DCMAKE_MAKE_PROGRAM=$Make" "-DCMAKE_PREFIX_PATH=$QtKit" "-DCMAKE_CXX_COMPILER=$QtKit/bin/clang++.exe" -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { throw 'Qt CMake 配置失败。' }
& cmake --build $build -j 4
if ($LASTEXITCODE -ne 0) { throw 'Qt 构建失败。' }
if ($Test) {
    $env:QT_QPA_PLATFORM = 'offscreen'
    & ctest --test-dir $build --output-on-failure --no-tests=error
    if ($LASTEXITCODE -ne 0) { throw 'Qt 集成测试失败。' }
} elseif (-not $BuildOnly) {
    $arguments = @('--root',$project,'--python',$Python)
    if ($Archive) { $arguments += @('--archive',(Resolve-Path -LiteralPath $Archive).Path) }
    & (Join-Path $build 'immersive-workbench.exe') @arguments
}
