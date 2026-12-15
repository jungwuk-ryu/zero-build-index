# Windows benchmark (team laptop, VS2022 build).  Usage (PowerShell):
#   .\bench\run_bench.ps1 -Data C:\sosd -Queries C:\zbi_q -Bin .\build -Cpu 2 -Reps 10
# 1. Generates any missing query file with the same seeds as the Linux runs
#    (seed = Q*7 + length of "dense"/"sparse"), so both machines use
#    identical query sets.
# 2. Pre-warms each data file (sequential read, as in the mid-term report).
# 3. Runs every method once per process under a 512 MB Job object limit,
#    pinned to one CPU, methods interleaved per repetition; appends CSV rows
#    to bench_windows.csv (same columns as results/bench_raw.csv).
param([string]$Data = "C:\sosd", [string]$Queries = "C:\zbi_q", [string]$Bin = ".\build",
      [int]$Cpu = 2, [int]$Reps = 10, [string]$Mode = "batch")
$ErrorActionPreference = "Stop"
$out = "bench_windows.csv"
if (-not (Test-Path $out)) { "dataset,rep,method,mode,Q,build_us,present_us,absent_us,total_us,errors,checksum,peak_ws_mb,private_mb" | Out-File -Encoding ascii $out }
New-Item -ItemType Directory -Force -Path $Queries | Out-Null
$qs = @(1, 10, 100, 1000, 10000, 100000, 1000000, 10000000)
foreach ($ds in @("dense", "sparse")) {
  $file = Join-Path $Data "uniform_${ds}_200M_uint32"
  foreach ($q in $qs) {                                                   # 1. query files
    $qf = Join-Path $Queries "q_${ds}_$q.bin"
    if (-not (Test-Path $qf)) {
      $seed = $q * 7 + $ds.Length
      & (Join-Path $Bin "gen_queries.exe") $file $q $seed $qf | Out-Null
    }
  }
  $fs = [System.IO.File]::OpenRead($file); $buf = New-Object byte[] (4MB)  # 2. pre-warm
  while ($fs.Read($buf, 0, $buf.Length) -gt 0) {}; $fs.Close()
  foreach ($q in $qs) {                                                   # 3. runs
    if ($Mode -eq "single" -and $q -gt 10000) { continue }
    $qf = Join-Path $Queries "q_${ds}_$q.bin"
    $reps = if ($q -ge 10000000) { [Math]::Min($Reps, 5) } else { $Reps }
    for ($r = 0; $r -lt $reps; $r++) {
      foreach ($m in @("zbi", "bs", "rs")) {
        $line = & (Join-Path $Bin "bench.exe") $m $file $qf $Mode 0 --mem-limit 512 --cpu $Cpu
        "$ds,$r,$line" | Out-File -Append -Encoding ascii $out
        Write-Host "$ds r$r $line"
      }
    }
  }
}
