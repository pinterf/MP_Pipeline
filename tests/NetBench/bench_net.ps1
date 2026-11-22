<#
Speed tests of the network transport on Windows: the counterpart of bench_net.sh without the
simulated networks (Windows has no netem: loopback only). Its use: comparing AviSynth+ builds in
the host process (the Prefetcher and the caches act on the requests the network client sees).

Every scenario runs with every access pattern of avs_run64 (-access, -hash), for every variant
(an AviSynth.dll with its environment settings) with the read-ahead off and on, Repeat times;
the median time is printed. The frame hashes must be the same in every run of a scenario and
pattern (the same frames whatever the variant or the read-ahead).

  -Variants "name=dll[;VAR=value...]", ...   e.g. "old=C:\x\AviSynth.dll;AVS_PREFETCH_MODE=0"
  -Scenarios one_hop, mt_host (default)      the .avs files here
  -Patterns (default: forward backward step2 random random_long scrub stepback jitter)
  -Frames 240, -RandomFrames 2400 (the clip of random_long: "random" on a long clip)
  -Repeat 3, -ReadAhead 4 (the "on" setting)

The agent (the remote block) runs the slave of Output\x64\Release with the AviSynth+ of the
system; only the host process (avs_run64) loads the variant's dll. A client built with request
counters (stderr "TEMP_STATS requests <n> ...") adds the requests the client saw.
Results: out\bench_win_<time>.txt.
#>
param(
  [Parameter(Mandatory = $true)] [string[]] $Variants,
  [string[]] $Scenarios = @("one_hop", "mt_host"),
  [string[]] $Patterns = @("forward", "backward", "step2", "random", "random_long", "scrub", "stepback", "jitter"),
  [int] $Frames = 240,
  [int] $RandomFrames = 2400,
  [int] $Repeat = 3,
  [int] $ReadAhead = 4
)

$here = $PSScriptRoot
$root = Resolve-Path (Join-Path $here "..\..")
$plugin = Join-Path $root "Output\x64\Release\MP_Pipeline.dll"
$slave = "$plugin.slave.exe"
$host_exe = Join-Path $root "tests\Pipeline\bin\avs_run64.exe"
foreach ($f in $plugin, $slave, $host_exe) { if (-not (Test-Path $f)) { "Not found: $f"; exit 2 } }
$port = 22167

$parsed = foreach ($v in $Variants) {
  $name, $rest = $v -split "=", 2
  $parts = $rest -split ";"
  $vars = @{}
  foreach ($p in $parts[1..($parts.Count)]) { if ($p) { $k, $val = $p -split "=", 2; $vars[$k] = $val } }
  if (-not (Test-Path $parts[0])) { "Not found: $($parts[0])"; exit 2 }
  [pscustomobject]@{ Name = $name; Dll = $parts[0]; Vars = $vars }
}

New-Item -ItemType Directory -Force (Join-Path $here "out") | Out-Null
$result_file = Join-Path $here ("out\bench_win_" + (Get-Date -Format "yyyyMMdd_HHmmss") + ".txt")
$config = Join-Path $here "_config.avsi"
function Write-Config([int] $n) {
  @"
global MPP_DLL = "$plugin"
global REMOTE_HOST = "127.0.0.1:$port"
global BENCH_FRAMES = $n
"@ | Set-Content -Path $config -Encoding ASCII
}

$env:MPP_REMOTE_TOKEN = "bench-" + [guid]::NewGuid().ToString()
$agent = Start-Process -FilePath $slave -ArgumentList "--agent", "--listen", "127.0.0.1:$port" -PassThru -WindowStyle Hidden
Start-Sleep -Milliseconds 700

# one run: @{ ms; hash; requests } or @{ error }
function Invoke-Run($variant, [string] $scenario, [string] $pattern, [int] $ra) {
  $access = $pattern
  if ($pattern -eq "random_long") { $access = "random"; Write-Config $RandomFrames } else { Write-Config $Frames }
  foreach ($k in $variant.Vars.Keys) { Set-Item "env:$k" $variant.Vars[$k] }
  $env:MPP_NET_READ_AHEAD = "$ra"
  $out = & $host_exe -access $access -hash (Join-Path $here "$scenario.avs") $variant.Dll 2>&1 | ForEach-Object { "$_" }
  foreach ($k in $variant.Vars.Keys) { Remove-Item "env:$k" -ErrorAction SilentlyContinue }
  Remove-Item env:MPP_NET_READ_AHEAD -ErrorAction SilentlyContinue
  $line = $out | Where-Object { $_ -match "^Access " } | Select-Object -First 1
  if (-not $line) { return @{ error = (($out | Where-Object { $_ -match "rror" } | Select-Object -First 1) + "") } }
  $requests = 0; $seen = $false
  foreach ($s in $out) { if ($s -match "TEMP_STATS requests (\d+)") { $requests += [int]$Matches[1]; $seen = $true } }
  $null = $line -match "(\d+) ms, hash ([0-9a-f]+)"
  return @{ ms = [int]$Matches[1]; hash = $Matches[2]; requests = $(if ($seen) { $requests } else { $null }) }
}

$results = @{}
$failures = 0
try {
  foreach ($s in $Scenarios) {
    foreach ($p in $Patterns) {
      foreach ($v in $parsed) {
        foreach ($ra in 0, $ReadAhead) {
          $runs = @(1..$Repeat | ForEach-Object { Invoke-Run $v $s $p $ra })
          $results["$s|$p|$($v.Name)|$ra"] = $runs
          Write-Host -NoNewline "."
        }
      }
    }
  }
} finally {
  if (-not $agent.HasExited) { Stop-Process -Id $agent.Id -Force }
  Remove-Item $config -ErrorAction SilentlyContinue
}
Write-Host ""

$lines = @()
$lines += "MP_Pipeline network transport on Windows (loopback), $Frames frames 1280x720 YV12 (random_long: $RandomFrames), median of $Repeat runs, read-ahead $ReadAhead vs 0 ($(Get-Date -Format 'yyyy-MM-dd HH:mm'))"
foreach ($v in $parsed) { $lines += "  $($v.Name): $($v.Dll) $(($v.Vars.GetEnumerator() | ForEach-Object { "$($_.Key)=$($_.Value)" }) -join ' ')" }
foreach ($s in $Scenarios) {
  $lines += ""
  $lines += "=== $s   (ms, median; [requests the client saw]; off = read-ahead 0)"
  $header = "  {0,-12}" -f "pattern"
  foreach ($v in $parsed) { $header += " {0,22} {1,22}" -f "$($v.Name) off", "$($v.Name) on" }
  $lines += $header + "  frames"
  foreach ($p in $Patterns) {
    $row = "  {0,-12}" -f $p
    $hashes = @()
    foreach ($v in $parsed) {
      foreach ($ra in 0, $ReadAhead) {
        $runs = $results["$s|$p|$($v.Name)|$ra"]
        $bad = @($runs | Where-Object { $_.error -ne $null })
        if ($bad.Count -gt 0) { $row += " {0,22}" -f "FAIL"; $failures++; $lines += "    FAIL $($v.Name) ra=${ra}: $($bad[0].error)"; continue }
        $ms = @($runs | ForEach-Object { $_.ms } | Sort-Object)
        $median = $ms[[int][math]::Floor(($ms.Count - 1) / 2)]
        $req = $runs[0].requests
        $cell = if ($req -ne $null) { "$median [$req]" } else { "$median" }
        $row += " {0,22}" -f $cell
        $hashes += $runs | ForEach-Object { $_.hash }
      }
    }
    $same = @($hashes | Select-Object -Unique).Count -le 1
    if (-not $same) { $failures++ }
    $lines += $row + "  " + $(if ($same) { "same" } else { "DIFFERENT" })
  }
}
$lines += ""
$lines += "failures: $failures"
$lines | Set-Content -Path $result_file -Encoding UTF8
$lines
