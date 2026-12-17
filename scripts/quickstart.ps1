# From a fresh clone to a checked build on Windows (x64).  Needs: CMake >= 3.16
# with Visual Studio 2022 (or MinGW-w64), Python 3 with numpy.
#
#   powershell -ExecutionPolicy Bypass -File scripts\quickstart.ps1          20M-key files (~2 min)
#   powershell -ExecutionPolicy Bypass -File scripts\quickstart.ps1 -Full    official SOSD files (200M keys, 1.6 GB)
#
# Builds with CMake, makes the data, runs the interactive CLI once and a small
# benchmark in which every answer is checked (errors must be 0).  The 2^32
# exhaustive verification (build/verify) is POSIX-only: run scripts/quickstart.sh
# on Linux, in WSL, or in Docker (see README).
param([switch]$Full)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
$N = 20000000; $Tag = '20M'
if ($Full) { $N = 200000000; $Tag = '200M' }
$Data = if ($env:SOSD_DATA) { $env:SOSD_DATA } else { Join-Path $Root 'data' }
$Work = Join-Path $Root 'work'
New-Item -ItemType Directory -Force -Path $Data, $Work | Out-Null
$Py = if (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { 'py' }

Write-Host '== 1/4 build (cmake, Release)'
cmake -S . -B build | Out-File (Join-Path $Work 'cmake.log')
if ($LASTEXITCODE -ne 0) { throw 'cmake configure failed (see work\cmake.log)' }
cmake --build build --config Release -j | Out-File -Append (Join-Path $Work 'cmake.log')
if ($LASTEXITCODE -ne 0) { Get-Content (Join-Path $Work 'cmake.log') -Tail 30; throw 'build failed' }
Write-Host '   ok: build\zbi.exe build\bench.exe build\gen_queries.exe build\zbi_r8bench.exe'

& $Py compare/test_rs_pair.py
if ($LASTEXITCODE -ne 0) { throw 'RadixSpline paired harness check failed' }

Write-Host "== 2/4 data ($Tag keys per file, in $Data)"
$Dense = Join-Path $Data "uniform_dense_${Tag}_uint32"
$Sparse = Join-Path $Data "uniform_sparse_${Tag}_uint32"
if (-not (Test-Path $Dense) -or -not (Test-Path $Sparse)) {
  & $Py tools/gen_sosd_uniform.py $Data $N
  if ($LASTEXITCODE -ne 0) { throw 'data generation failed (Python 3 with numpy is needed)' }
} else { Write-Host '   already there' }
foreach ($f in $Dense, $Sparse) { [System.IO.File]::ReadAllBytes($f).Length | Out-Null }   # warm the file cache

Write-Host '== 3/4 interactive CLI (one line = one command)'
$Keys = & $Py tools/demo_keys.py $Sparse
($Keys, 'quit') | & (Join-Path $Root 'build\zbi.exe') $Sparse | ForEach-Object { "   $_" }

Write-Host '== 4/4 mini benchmark: total = build + all queries (us), one new process per run'
'   {0,-7} {1,-8} {2,-6} {3,12} {4,12} {5,8}' -f 'data', 'method', 'Q', 'build_us', 'total_us', 'errors'
$fail = $false
foreach ($f in $Dense, $Sparse) {
  $ds = (Split-Path -Leaf $f).Split('_')[1]
  foreach ($q in 1, 1000, 100000) {
    $qf = Join-Path $Work "q_${ds}_${Tag}_$q.bin"
    if (-not (Test-Path $qf)) {
      $null = & (Join-Path $Root 'build\gen_queries.exe') $f $q 42 $qf 2>$null
      if ($LASTEXITCODE -ne 0) { throw "gen_queries failed for $f" }
    }
    foreach ($m in 'zbi', 'bs', 'rs') {
      $line = & (Join-Path $Root 'build\bench.exe') $m $f $qf batch 0 --mem-limit 512
      if ($LASTEXITCODE -ne 0) { throw "bench $m failed" }
      $c = ($line | Select-Object -Last 1).Split(',')
      '   {0,-7} {1,-8} {2,-6} {3,12} {4,12} {5,8}' -f $ds, $m, $q, $c[3], $c[6], $c[7]
      if ($c[7] -ne '0') { $fail = $true }
    }
  }
}
Write-Host '   (zbi = this index, bs = binary search on a loaded copy, rs = the mid-term RadixSpline; errors must be 0)'
if ($fail) { Write-Host 'QUICKSTART_FAILED'; exit 1 }
Write-Host 'QUICKSTART_OK'
