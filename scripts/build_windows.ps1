# Build every Windows tool with cl.exe (VS2022 C++ tools) when CMake is not installed.
#   powershell -ExecutionPolicy Bypass -File scripts\build_windows.ps1
# The flags are those of CMakeLists.txt (Release: /O2 /EHsc /W3 /utf-8, C++17; rs_pair C++20)
# and of compare/r8_team/build.ps1 (/O2 /EHsc /utf-8 /W4) for the team's own R8 harness.
# Executables land in build\ next to what `cmake --build build --config Release` makes,
# so scripts\quickstart.ps1, compare\quick_compare.py and compare\run_r8pair_win.py find them.
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio Installer (vswhere.exe) not found' }
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Install the "Desktop development with C++" workload' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
New-Item -ItemType Directory -Force build, build\obj | Out-Null

$common = '/nologo /O2 /EHsc /utf-8'
$lines = @('@echo off', "call `"$vcvars`" >nul", 'if errorlevel 1 exit /b 1')
function Add-Cl([string]$flags, [string]$src, [string]$exe, [string]$extra = '') {
  $script:lines += "cl $common $flags $extra $src /Fo:build\obj\ /Fe:build\$exe.exe >build\obj\$exe.log"
  $script:lines += "if errorlevel 1 ( type build\obj\$exe.log & exit /b 1 )"
  $script:lines += "echo built $exe"
}
Add-Cl '/std:c++17 /W3' 'src\zbi_main.cpp' 'zbi'
Add-Cl '/std:c++17 /W3' 'bench\bench.cpp' 'bench'
Add-Cl '/std:c++17 /W3' 'bench\gen_queries.cpp' 'gen_queries'
Add-Cl '/std:c++17 /W3' 'compare\zbi_r8bench.cpp' 'zbi_r8bench'
Add-Cl '/std:c++17 /W4' 'compare\r8_team\r8_bench.cpp' 'r8_bench'
Add-Cl '/std:c++17 /W4' 'compare\r8_team\job_runner.cpp' 'job_runner'
Add-Cl '/std:c++20 /W3' 'compare\rs_pair.cpp' 'rs_pair' '/I compare\rs_team\src'
Add-Cl '/std:c++17 /W3' 'bench\win_prices.cpp' 'win_prices'
$cmd = Join-Path $Root 'build\obj\build_all.cmd'
Set-Content -LiteralPath $cmd -Value $lines -Encoding ascii
& cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) { throw 'build failed (see build\obj\*.log)' }
Get-ChildItem build\*.exe | ForEach-Object { '{0,-22} {1,10:N0} bytes  sha256 {2}' -f $_.Name, $_.Length, (Get-FileHash $_.FullName -Algorithm SHA256).Hash.Substring(0, 16).ToLower() }
