$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw 'Install Visual Studio 2022 or newer with Desktop development with C++.'
}
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $installation) { throw 'Visual Studio C++ x64 tools not found.' }
$devcmd = Join-Path $installation 'Common7\Tools\VsDevCmd.bat'
cmd /c "`"$devcmd`" -no_logo -arch=x64 -host_arch=x64 >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') {
        [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process')
    }
}
$out = Join-Path $root 'build'
New-Item -ItemType Directory -Path $out -Force | Out-Null
Push-Location $out
try {
    $flags = @('/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/utf-8', '/DNDEBUG')
    foreach ($target in @('radixspline', 'job_runner')) {
        $source = if ($target -eq 'radixspline') { 'main' } else { 'job_runner' }
        & cl @flags (Join-Path $root "src\$source.cpp") "/Fe:$target.exe" /link Psapi.lib
        if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $target." }
    }
} finally { Pop-Location }
Write-Host 'Built build\radixspline.exe and build\job_runner.exe'
