# Visual Studio C++ 도구를 찾아 세 실행 파일을 빌드합니다. 기존 결과 데이터는 건드리지 않습니다.
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio Installer가 필요합니다.' }
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'C++를 사용한 데스크톱 개발 구성 요소를 설치하세요.' }
$vc = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
New-Item -ItemType Directory -Force (Join-Path $root 'build') | Out-Null
$lines = @('@echo off', ('call "{0}" >nul' -f $vc))
foreach ($name in @('r8_search','r8_bench','job_runner')) {
    $lines += ('cl /nologo /std:c++17 /O2 /EHsc /utf-8 /W4 /Fo:build\{0}.obj /Fe:build\{0}.exe {0}.cpp' -f $name)
    $lines += 'if errorlevel 1 exit /b 1'
}
$cmdfile = Join-Path $root 'build\compile.cmd'
Set-Content -LiteralPath $cmdfile -Value $lines -Encoding Default
Push-Location $root
try { & cmd.exe /c $cmdfile; if ($LASTEXITCODE -ne 0) { throw '컴파일 실패' } }
finally { Pop-Location }
Write-Host '완료: build 폴더의 실행 파일을 사용하세요.'
