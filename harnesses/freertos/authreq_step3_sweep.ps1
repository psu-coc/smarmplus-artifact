<#
  Step 3: single-task (dummy NormalTask) FAR/Runtime/t_disabled sweep on NS256 with AuthReq.
  Matrix: ATTEST_SHUFFLE_MODE {0,1,2} x TARGET_FREQ_HZ {10,100,1000} x B {64..4096}.
  PULSE_SMOKE_TEST=0 (NormalTask periodic activation counting); no DMR in this path.
  Resumable: a config whose capture already contains "FAR mean=" is skipped.
#>
param(
  [int[]]$Modes = @(0, 1, 2),
  [int[]]$Freqs = @(10, 100, 1000),
  [int[]]$Sizes = @(64, 128, 256, 512, 1024, 2048, 4096)
)
. "$PSScriptRoot\authreq_campaign_lib.ps1"
$names = @{ 0 = "original"; 1 = "prng"; 2 = "fpe" }
$rawRoot = Join-Path $OutBase "raw"
$sumDir  = Join-Path $OutBase "summary"
New-Item -ItemType Directory -Force -Path $rawRoot, $sumDir | Out-Null
$status = Join-Path $sumDir "campaign_status.csv"
if (-not (Test-Path $status)) { "tag,mode,B,freq_hz,result,detail,elapsed_s,utc" | Set-Content $status }
function Add-Status($tag, $m, $B, $f, $res, $det, $el) {
  ('{0},{1},{2},{3},{4},"{5}",{6},{7}' -f $tag, $m, $B, $f, $res, ($det -replace '"', "'"), $el, (Get-Date).ToUniversalTime().ToString('o')) | Add-Content $status
}
function Get-Timeout([int]$m, [int]$B) {
  if ($m -eq 0) { return 120 }
  if ($B -le 128) { return 700 }
  if ($B -le 512) { return 300 }
  return 180
}

Assert-FirmwareClean
try {
  foreach ($m in $Modes) {
    foreach ($B in $Sizes) {
      $secOk = $true; $secErr = ""
      $pending = @($Freqs | Where-Object {
        $tg = "authreq_ns256_m${m}_$($names[$m])_f${_}Hz_B$B"
        $f = Join-Path $rawRoot "$tg\${tg}_uart_capture.txt"
        -not ((Test-Path $f) -and ((Get-Content $f -Raw) -match "FAR mean="))
      })
      if ($pending.Count -eq 0) { Write-Host "skip mode=$m B=$B (all freqs captured)"; continue }
      Write-Host "===== SECURE mode=$m B=$B ====="
      try {
        Restore-Sources
        Set-Define $Cfg "ATTEST_SHUFFLE_MODE" "$m"
        Set-Define $Cfg "ATTEST_BLOCK_SIZE" "$B"
        $bd = Join-Path $rawRoot "_build_logs"; New-Item -ItemType Directory -Force -Path $bd | Out-Null
        Invoke-Build "Secure" (Join-Path $bd "m${m}_B${B}_secure_build.txt")
        Invoke-Flash $SecElf
      } catch { $secOk = $false; $secErr = $_.Exception.Message }
      foreach ($f in $pending) {
        $tag = "authreq_ns256_m${m}_$($names[$m])_f${f}Hz_B$B"
        $dir = Join-Path $rawRoot $tag
        $sw = [Diagnostics.Stopwatch]::StartNew()
        if (-not $secOk) { Add-Status $tag $m $B $f "FAIL_SECURE" $secErr 0; Write-Host "FAIL_SECURE $tag : $secErr"; continue }
        try {
          Set-Define $NsMain "TARGET_FREQ_HZ" "$f"
          Invoke-Build "NonSecure" (Join-Path $bd "${tag}_ns_build.txt")
          Invoke-Flash $NsElf
          New-Item -ItemType Directory -Force -Path $dir | Out-Null
          Write-Meta (Join-Path $dir "${tag}_run_meta.txt") @{
            tag = $tag; protocol = "NS256_single_task_dummyNormalTask_AuthReq"; rounds = 10;
            PULSE_SMOKE_TEST = (Get-Define $NsMain 'PULSE_SMOKE_TEST'); flash = "PERFORMED (Secure per mode/B, NonSecure per config)" }
          $r = Invoke-Capture $tag $dir (Get-Timeout $m $B)
          $res = if ($r.done) { "OK" } elseif ($r.fault) { "FAULT" } else { "INCOMPLETE" }
          Add-Status $tag $m $B $f $res "" ([math]::Round($sw.Elapsed.TotalSeconds, 1))
          Write-Host ("{0} {1} ({2}s)" -f $res, $tag, [math]::Round($sw.Elapsed.TotalSeconds, 1))
        } catch {
          Add-Status $tag $m $B $f "FAIL_NS" $_.Exception.Message ([math]::Round($sw.Elapsed.TotalSeconds, 1))
          Write-Host "FAIL_NS $tag : $($_.Exception.Message)"
        }
      }
    }
  }
}
finally {
  Restore-Sources
  Write-Host "Sweep finished/aborted; sources restored via git checkout."
}
