<#
  Parse all single-task sweep captures under authreq_256k_sweep/raw into:
    summary/authreq_256k_sweep_summary.csv   (one row per configuration)
    summary/authreq_256k_sweep_rounds.csv    (one row per round)
  Read-only with respect to captures and firmware. Does not flash or rebuild.

  Per round (630 rounds, 63 configurations):
    expected_float     = (runtime_ms * freq_hz) / 1000.0
    expected_floor     = floor(expected_float)
                       = minimum activations guaranteed in a window of length
                         runtime_ms when none are missed. Matches the firmware's
                         integer division (uint32_t)(runtime_ms * freq / 1000).
    far_unquantized    = actual / expected_float          (can exceed 1)
    far_clamped        = min(1, actual / expected_float)  (short-window downward bias)
    far_floor_clamped  = min(1, actual / expected_floor)  (reported mean)
                       If expected_floor is 0 the floor obligation is empty, so
                       far_floor_clamped is 1 and expected_floor_zero is 1.
                       No division by zero.
  Per configuration:
    far_pooled = min(1, sum(actual) / sum(expected_float))
  Firmware-printed FAR columns are kept.
#>
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
$Base = Join-Path $Root "thesis\03_rt_experiment\authreq_256k_sweep"
$raw = Join-Path $Base "raw"; $sum = Join-Path $Base "summary"
New-Item -ItemType Directory -Force -Path $sum | Out-Null
$names = @{ 0 = "original"; 1 = "prng"; 2 = "fpe" }
$sumRows = @(); $rndRows = @()
foreach ($m in 0, 1, 2) { foreach ($f in 10, 100, 1000) { foreach ($B in 64, 128, 256, 512, 1024, 2048, 4096) {
  $tag = "authreq_ns256_m${m}_$($names[$m])_f${f}Hz_B$B"
  $cap = Join-Path $raw "$tag\${tag}_uart_capture.txt"
  $meta = Join-Path $raw "$tag\${tag}_run_meta.txt"
  if (-not (Test-Path $cap)) { $sumRows += [pscustomobject]@{ tag = $tag; mode = $m; mode_name = $names[$m]; freq_hz = $f; B = $B; status = "NOT_RUN" }; continue }
  $t = Get-Content $cap
  $banner = ($t | Select-String "shuffle=(\w+) B=(\d+) \|M\|=(\d+)KiB.*NormalTask @(\d+) Hz" | Select-Object -First 1)
  $bm = if ($banner) { $banner.Matches[0].Groups } else { $null }
  $rt = @($t | Select-String "Round (\d+): Runtime=(\d+) ms, NS=(\d+)/(\d+) activations, FAR=([\d\.]+)" | ForEach-Object { $g = $_.Matches[0].Groups; [pscustomobject]@{ r = [int]$g[1].Value; rt = [int]$g[2].Value; ns = [int]$g[3].Value; ex = [int]$g[4].Value; far = [double]$g[5].Value } })
  $td = @($t | Select-String "t_disabled avg=(\d+) cy \(([\d\.]+) (us|ms)\), max=(\d+) cy" | ForEach-Object { $g = $_.Matches[0].Groups; [pscustomobject]@{ avg = [int]$g[1].Value; max = [int]$g[4].Value } })
  $err = @($t | Select-String "AUTH_FAIL|DMA_GUARD_ABORT|CMSE_FAIL|ATTEST_ERR|ABORT|SecureFault|HardFault" | ForEach-Object { $_.Line.Trim() })
  $fm = ($t | Select-String "FAR mean=([\d\.]+), min=([\d\.]+), max=([\d\.]+)" | Select-Object -First 1)
  $mm = @{}; if (Test-Path $meta) { Get-Content $meta | ForEach-Object { if ($_ -match "^([^=]+)=(.*)$") { $mm[$matches[1]] = $matches[2] } } }
  $clamped = @(); $floorClamped = @(); $floorMismatch = 0
  $fmt = [System.Globalization.CultureInfo]::InvariantCulture
  for ($i = 0; $i -lt $rt.Count; $i++) {
    $expectedFloat = ($rt[$i].rt * [double]$f) / 1000.0
    $expectedFloor = [int][math]::Floor($expectedFloat)
    if ($expectedFloor -ne $rt[$i].ex) { $floorMismatch++ }
    $farU = if ($expectedFloat -gt 0.0) { $rt[$i].ns / $expectedFloat } else { [double]::NaN }
    $farC = [math]::Min(1.0, $farU)
    if ($expectedFloor -le 0) {
      $farF = 1.0
      $floorZero = 1
    } else {
      $farF = [math]::Min(1.0, $rt[$i].ns / [double]$expectedFloor)
      $floorZero = 0
    }
    $clamped += $farC
    $floorClamped += $farF
    $rndRows += [pscustomobject]@{
      tag = $tag; mode = $m; mode_name = $names[$m]; freq_hz = $f; B = $B; round = $rt[$i].r
      runtime_ms = $rt[$i].rt; actual = $rt[$i].ns; ns_act = $rt[$i].ns
      expected_act_printed = $rt[$i].ex; expected_act = $rt[$i].ex
      expected_float = $expectedFloat.ToString("0.######", $fmt)
      expected_floor = $expectedFloor; expected_floor_zero = $floorZero
      far_printed = $rt[$i].far.ToString("0.####", $fmt); far = $rt[$i].far.ToString("0.####", $fmt)
      far_unquantized = $(if ([double]::IsNaN($farU)) { "" } else { $farU.ToString("0.######", $fmt) })
      far_clamped = $(if ([double]::IsNaN($farC)) { "" } else { $farC.ToString("0.######", $fmt) })
      far_floor_clamped = $farF.ToString("0.######", $fmt)
      tdis_avg_cy = $(if ($i -lt $td.Count) { $td[$i].avg } else { "" }); tdis_max_cy = $(if ($i -lt $td.Count) { $td[$i].max } else { "" })
    }
  }
  $ok = ($rt.Count -eq 10 -and $td.Count -eq 10 -and $fm -and $err.Count -eq 0 -and $bm -and [int]$bm[2].Value -eq $B -and [int]$bm[4].Value -eq $f -and $bm[1].Value -eq $names[$m] -and [int]$bm[3].Value -eq 256)
  $nsSum = ($rt | Measure-Object ns -Sum).Sum; $exSum = ($rt | Measure-Object ex -Sum).Sum
  $idealSum = ($rt | ForEach-Object { $_.rt * $f / 1000.0 } | Measure-Object -Sum).Sum
  $sumRows += [pscustomobject]@{
    tag = $tag; mode = $m; mode_name = $names[$m]; freq_hz = $f; B = $B
    status = $(if ($ok) { "OK" } else { "CHECK" }); rounds = $rt.Count; error_lines = $err.Count
    banner_mode = $(if ($bm) { $bm[1].Value } else { "" }); banner_B = $(if ($bm) { $bm[2].Value } else { "" }); banner_region_KiB = $(if ($bm) { $bm[3].Value } else { "" }); banner_freq = $(if ($bm) { $bm[4].Value } else { "" })
    runtime_ms_min = ($rt | Measure-Object rt -Minimum).Minimum; runtime_ms_mean = [math]::Round(($rt | Measure-Object rt -Average).Average, 1); runtime_ms_max = ($rt | Measure-Object rt -Maximum).Maximum
    tdis_avg_cy_min = ($td | Measure-Object avg -Minimum).Minimum; tdis_avg_cy_max = ($td | Measure-Object avg -Maximum).Maximum
    tdis_avg_us = [math]::Round((($td | Measure-Object avg -Average).Average) / 110.0, 3)
    tdis_max_cy_max = ($td | Measure-Object max -Maximum).Maximum; tdis_max_us = [math]::Round((($td | Measure-Object max -Maximum).Maximum) / 110.0, 3)
    far_min = ($rt | Measure-Object far -Minimum).Minimum; far_mean_rounds = [math]::Round(($rt | Measure-Object far -Average).Average, 4); far_max = ($rt | Measure-Object far -Maximum).Maximum
    far_printed_min = ($rt | Measure-Object far -Minimum).Minimum; far_printed_mean_rounds = [math]::Round(($rt | Measure-Object far -Average).Average, 4); far_printed_max = ($rt | Measure-Object far -Maximum).Maximum
    far_printed_mean = $(if ($fm) { $fm.Matches[0].Groups[1].Value } else { "" })
    far_clamped_mean = $(if ($clamped.Count) { [math]::Round(($clamped | Measure-Object -Average).Average, 4).ToString("0.0000", $fmt) } else { "" })
    far_clamped_min = $(if ($clamped.Count) { [math]::Round(($clamped | Measure-Object -Minimum).Minimum, 4).ToString("0.0000", $fmt) } else { "" })
    far_clamped_max = $(if ($clamped.Count) { [math]::Round(($clamped | Measure-Object -Maximum).Maximum, 4).ToString("0.0000", $fmt) } else { "" })
    far_floor_clamped_mean = $(if ($floorClamped.Count) { [math]::Round(($floorClamped | Measure-Object -Average).Average, 4).ToString("0.0000", $fmt) } else { "" })
    far_floor_clamped_min = $(if ($floorClamped.Count) { [math]::Round(($floorClamped | Measure-Object -Minimum).Minimum, 4).ToString("0.0000", $fmt) } else { "" })
    far_floor_clamped_max = $(if ($floorClamped.Count) { [math]::Round(($floorClamped | Measure-Object -Maximum).Maximum, 4).ToString("0.0000", $fmt) } else { "" })
    expected_floor_mismatch_rounds = $floorMismatch
    ns_act_sum = $nsSum; expected_act_sum = $exSum; expected_float_sum = [math]::Round($idealSum, 6).ToString("0.######", $fmt)
    far_aggregate_printed_basis = $(if ($exSum) { [math]::Round($nsSum / $exSum, 4) } else { "" })
    far_unquantized_derived = $(if ($idealSum) { [math]::Round($nsSum / $idealSum, 4) } else { "" })
    far_pooled = $(if ($idealSum -gt 0.0) { [math]::Round([math]::Min(1.0, $nsSum / $idealSum), 4).ToString("0.0000", $fmt) } else { "" })
    git_head = $mm["git_head"]; secure_elf_sha256 = $mm["secure_elf_sha256"]; nonsecure_elf_sha256 = $mm["nonsecure_elf_sha256"]
  }
}}}
$sumRows | Export-Csv (Join-Path $sum "authreq_256k_sweep_summary.csv") -NoTypeInformation
$rndRows | Export-Csv (Join-Path $sum "authreq_256k_sweep_rounds.csv") -NoTypeInformation
$st = $sumRows | Group-Object status | ForEach-Object { "$($_.Name)=$($_.Count)" }
Write-Host ("configs: " + ($st -join " ") + "  rounds_rows=" + $rndRows.Count)

$bad = @($rndRows | Where-Object {
  $c = [double]$_.far_floor_clamped
  $c -lt 0.0 -or $c -gt 1.0 -or [double]::IsNaN($c)
})
if ($bad.Count -gt 0) { throw "far_floor_clamped outside [0, 1]: $($bad.Count) rounds" }
$badPool = @($sumRows | Where-Object { $_.far_pooled -ne "" -and ([double]$_.far_pooled -lt 0.0 -or [double]$_.far_pooled -gt 1.0) })
if ($badPool.Count -gt 0) { throw "far_pooled outside [0, 1]: $($badPool.Count) configs" }
$mis = ($sumRows | Measure-Object expected_floor_mismatch_rounds -Sum).Sum
Write-Host "expected_floor vs firmware expected_act mismatches: $mis"

$Bs = 64, 128, 256, 512, 1024, 2048, 4096
$labels = @{ 0 = "SMARM"; 1 = "PRNG"; 2 = "FPE" }
$md = New-Object System.Collections.Generic.List[string]
$md.Add("| Mode @ Hz | " + (($Bs | ForEach-Object { "B=$_" }) -join " | ") + " |")
$md.Add("|---|" + (("---|" * $Bs.Count)))
foreach ($m in 0, 1, 2) {
  foreach ($f in 10, 100, 1000) {
    $cells = foreach ($B in $Bs) {
      $r = $sumRows | Where-Object { [int]$_.mode -eq $m -and [int]$_.freq_hz -eq $f -and [int]$_.B -eq $B } | Select-Object -First 1
      if (-not $r -or $r.far_floor_clamped_mean -eq "") { "NA" } else { $r.far_floor_clamped_mean }
    }
    $md.Add("| $($labels[$m]) @${f} Hz | " + ($cells -join " | ") + " |")
  }
}
$mdPath = Join-Path $sum "authreq_256k_far_floor_clamped_mean.md"
[System.IO.File]::WriteAllLines($mdPath, $md)
$md | ForEach-Object { Write-Host $_ }
Write-Host "wrote $mdPath"
