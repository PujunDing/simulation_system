[CmdletBinding()]
param([string]$Archive, [switch]$Test, [switch]$BuildOnly,
      [string]$Python = 'D:/AppData/miniconda3/envs/py311/python.exe',
      [string]$QtKit = 'D:/software/omnetpp/omnetpp-6.4.0/tools/win32.x86_64/clang64',
      [string]$Make = 'D:/software/msys64/ucrt64/bin/mingw32-make.exe')
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$build = Join-Path $project 'build/desktop-qt6'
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
    & ctest --test-dir $build --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw 'Qt 集成测试失败。' }
} elseif (-not $BuildOnly) {
    $arguments = @('--root',$project,'--python',$Python)
    if ($Archive) { $arguments += @('--archive',(Resolve-Path -LiteralPath $Archive).Path) }
    & (Join-Path $build 'immersive-workbench.exe') @arguments
}
