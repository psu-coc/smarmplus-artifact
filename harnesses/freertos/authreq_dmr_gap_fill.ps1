<#
  AuthReq FreeRTOS formal-DMR gap fill (advisor):
    Sweep1: single-task Speed Sensor (Wheel) @ 10 Hz, wall300 (~3000 jobs)
            noattest + original x B in {64,128,256,512,1024,2048,4096}
            Uses dedicated RT_PROFILE_WHEEL_10HZ (REC_CAP 3100).
    Sweep2: concurrent Sonar+Wheel @ 100 Hz
            NOTE: NS RAM is 96 KiB; dual formal ledgers cannot hold ~3000x2 records
            for a 30 s window. This campaign therefore uses the existing Dual-100
            profile wall10 (~1000 nominal / ~999 eligible), matching prior AuthReq
            Dual-100 captures. Documented in run_meta and the Markdown summary.
            noattest + original x B full matrix;
            prng + fpe x B in {1024,2048,4096}

  Outputs under authreq_256k_sweep/dmr_gap_fill/ (does not touch existing
  multitask / multitask_1000Hz1000Hz folders). Restores macros via git checkout.
#>
param(
  [ValidateSet("all", "sweep1", "sweep2")][string]$Only = "all",
  [string]$ComPortOverride = ""
)

$ErrorActionPreference = "Stop"
. "$PSScriptRoot\authreq_campaign_lib.ps1"
if ($ComPortOverride) { $script:ComPort = $ComPortOverride }

$OutRoot = Join-Path $OutBase "dmr_gap_fill"
$Sweep1  = Join-Path $OutRoot "single_wheel_10Hz_wall300"
$Sweep2  = Join-Path $OutRoot "dual_100Hz100Hz_wall10"
$LogAll  = Join-Path $OutRoot "campaign_progress.log"
New-Item -ItemType Directory -Force -Path $Sweep1, $Sweep2 | Out-Null

function Write-Prog([string]$Msg) {
  $line = "[{0}] {1}" -f (Get-Date -Format "HH:mm:ss"), $Msg
  Write-Host $line
  Add-Content -Path $LogAll -Value $line
}

function Enable-PulseSmoke {
  $t = [System.IO.File]::ReadAllText($NsMain)
  $re = [regex]"(?m)(#else\r?\n#define PULSE_SMOKE_TEST\s+)0"
  if (-not $re.IsMatch($t)) { throw "PULSE_SMOKE_TEST default branch not found" }
  [System.IO.File]::WriteAllText($NsMain, $re.Replace($t, '${1}1', 1))
}

function Set-Phase3([int]$On) {
  $t = [System.IO.File]::ReadAllText($NsMain)
  $re = [regex]"(?m)(#ifndef PHASE3_WITH_ORIGINAL_SMARM\r?\n#define PHASE3_WITH_ORIGINAL_SMARM\s+)\d+"
  if (-not $re.IsMatch($t)) { throw "PHASE3_WITH_ORIGINAL_SMARM ifndef block not found" }
  [System.IO.File]::WriteAllText($NsMain, $re.Replace($t, ('${1}' + $On), 1))
}

function Invoke-OneCell {
  param(
    [string]$Dir,
    [string]$Tag,
    [string]$ProfileEnum,
    [string]$ProfileNameExpect,
    [int]$Mode,          # -1 = noattest
    [int]$B,
    [int]$TimeoutSec = 240,
    [hashtable]$MetaExtra
  )

  $raw = Join-Path $Dir "${Tag}_uart_capture.txt"
  if ((Test-Path $raw) -and ((Get-Content $raw -Raw) -match "DMR done")) {
    Write-Prog "SKIP (complete) $Tag"
    return [pscustomobject]@{ tag = $Tag; skipped = $true; done = $true; fault = $false; elapsed = 0 }
  }
  if (Test-Path $raw) {
    Write-Prog "INCOMPLETE prior capture for $Tag — removing for retry"
    Remove-Item -Force (Join-Path $Dir "${Tag}_uart_capture.txt") -ErrorAction SilentlyContinue
    Remove-Item -Force (Join-Path $Dir "${Tag}_uart_capture_timestamped.txt") -ErrorAction SilentlyContinue
  }

  Write-Prog "===== BUILD/FLASH/CAPTURE $Tag ====="
  Restore-Sources

  Set-Define $ProfH "RT_SENSOR_PROFILE" $ProfileEnum
  Set-Define $ProfH "RT_DMR_FORMAL" "1"
  Set-Define $Cfg "ATTEST_NS_256K_REGION" "1"
  Set-Define $Cfg "ATTEST_DMA_GUARD" "1"
  Set-Define $Cfg "ATTEST_AUTH_NEG_TEST" "0"
  Enable-PulseSmoke

  $withAttest = ($Mode -ge 0)
  if ($withAttest) {
    Set-Define $Cfg "ATTEST_SHUFFLE_MODE" "$Mode"
    Set-Define $Cfg "ATTEST_BLOCK_SIZE" "$B"
    Set-Phase3 1
  } else {
    # Keep shuffle/B defaults; attestation task off.
    Set-Phase3 0
  }

  New-Item -ItemType Directory -Force -Path $Dir | Out-Null
  Invoke-Build "Secure"    (Join-Path $Dir "${Tag}_build_secure.txt")
  Invoke-Build "NonSecure" (Join-Path $Dir "${Tag}_build_nonsecure.txt")
  if ($withAttest) { Invoke-Flash $SecElf }
  Invoke-Flash $NsElf

  $extra = @{
    tag = $Tag
    flash = $(if ($withAttest) { "PERFORMED (Secure then NonSecure)" } else { "PERFORMED (NonSecure only; noattest)" })
    PHASE3_WITH_ORIGINAL_SMARM = $(if ($withAttest) { 1 } else { 0 })
    PULSE_SMOKE_TEST = 1
    COM = $ComPort
  }
  foreach ($k in $MetaExtra.Keys) { $extra[$k] = $MetaExtra[$k] }
  Write-Meta (Join-Path $Dir "${Tag}_run_meta.txt") $extra

  $endRe = if ($withAttest) { "PHASE3 DMR done" } else { "No-attest DMR done" }
  $res = Invoke-Capture $Tag $Dir $TimeoutSec $endRe
  $body = Get-Content $res.raw -Raw -ErrorAction SilentlyContinue
  if (-not $body) { $body = "" }

  $ok = $res.done -and (-not $res.fault) -and ($body -match "BEGIN formal_dmr\.csv") -and ($body -match "END formal_dmr\.csv")
  if ($body -match "SecureFault|HardFault|AUTH_FAIL|DMA_GUARD_ABORT|CMSE_FAIL") { $ok = $false }
  if ($body -notmatch [regex]::Escape("profile=$ProfileNameExpect")) {
    Write-Prog "WARN banner profile mismatch (want $ProfileNameExpect) in $Tag"
  }
  if ($body -match "run=wall300" -and $body -match "wheel_n=(\d+)") {
    $wn = [int]$Matches[1]
    if ($wn -lt 2900 -or $wn -gt 3100) {
      Write-Prog "WARN wall300 wheel_n=$wn outside ~3100 ledger expectation for $Tag"
    }
  }
  if ($body -match "sonar_ovf=([1-9]\d*)|wheel_ovf=([1-9]\d*)") {
    Write-Prog "WARN ledger overflow in $Tag"
    $ok = $false
  }

  Write-Prog ("{0} done={1} fault={2} ok={3} elapsed={4}s bytes={5}" -f `
    $Tag, $res.done, $res.fault, $ok, $res.elapsed, $body.Length)

  return [pscustomobject]@{
    tag = $Tag; skipped = $false; done = [bool]$res.done; fault = [bool]$res.fault
    ok = $ok; elapsed = $res.elapsed; dir = $Dir
  }
}

function Invoke-WithRetry([scriptblock]$Cell) {
  $r = & $Cell
  if ($r.skipped) { return $r }
  if ($r.ok) { return $r }
  Write-Prog "RETRY once: $($r.tag)"
  # Force re-capture: delete incomplete logs
  Remove-Item -Force (Join-Path $r.dir "$($r.tag)_uart_capture.txt") -ErrorAction SilentlyContinue
  Remove-Item -Force (Join-Path $r.dir "$($r.tag)_uart_capture_timestamped.txt") -ErrorAction SilentlyContinue
  $r2 = & $Cell
  return $r2
}

Assert-FirmwareClean
Write-Prog "COM=$ComPort OutRoot=$OutRoot Only=$Only"
Write-Prog "NOTE: Dual-100 uses wall10 (~999 eligible/task); dual 30s ledgers exceed 96KiB NS RAM."
Write-Prog "NOTE: Sweep1 Wheel10Hz uses RT_PROFILE_WHEEL_10HZ wall300 (REC_CAP 3100)."

$results = @()
$BsFull = @(64, 128, 256, 512, 1024, 2048, 4096)
$BsHi   = @(1024, 2048, 4096)
$modeName = @{ 0 = "original"; 1 = "prng"; 2 = "fpe" }
$Sweep1TimeoutSec = 420

try {
  if ($Only -eq "all" -or $Only -eq "sweep1") {
    Write-Prog "==== SWEEP1 single-task Wheel10Hz wall300 ===="
    $results += Invoke-WithRetry { Invoke-OneCell -Dir (Join-Path $Sweep1 "noattest") -Tag "authreq_dmr_Wheel10Hz_noattest_wall300" `
      -ProfileEnum "RT_PROFILE_WHEEL_10HZ" -ProfileNameExpect "Wheel10Hz" -Mode -1 -B 0 `
      -TimeoutSec $Sweep1TimeoutSec -MetaExtra @{ protocol = "NS256_AuthReq_Wheel10Hz_wall300_noattest"; sweep = "1"; wall = "300s"; rec_cap = 3100 } }

    foreach ($B in $BsFull) {
      $tag = "authreq_dmr_Wheel10Hz_original_B${B}_wall300"
      $results += Invoke-WithRetry { Invoke-OneCell -Dir (Join-Path $Sweep1 $tag) -Tag $tag `
        -ProfileEnum "RT_PROFILE_WHEEL_10HZ" -ProfileNameExpect "Wheel10Hz" -Mode 0 -B $B `
        -TimeoutSec $Sweep1TimeoutSec -MetaExtra @{ protocol = "NS256_AuthReq_Wheel10Hz_wall300_original"; sweep = "1"; wall = "300s"; rec_cap = 3100; B = $B } }
    }
  }

  if ($Only -eq "all" -or $Only -eq "sweep2") {
    Write-Prog "==== SWEEP2 dual 100Hz100Hz wall10 ===="
    $results += Invoke-WithRetry { Invoke-OneCell -Dir (Join-Path $Sweep2 "noattest") -Tag "authreq_dmr_100Hz100Hz_noattest_wall10" `
      -ProfileEnum "RT_PROFILE_100HZ_100HZ" -ProfileNameExpect "100Hz100Hz" -Mode -1 -B 0 `
      -TimeoutSec 180 -MetaExtra @{ protocol = "NS256_AuthReq_100Hz100Hz_wall10_noattest"; sweep = "2"; wall = "10s_RAM_limited" } }

    foreach ($B in $BsFull) {
      $tag = "authreq_dmr_100Hz100Hz_original_B${B}_wall10"
      $results += Invoke-WithRetry { Invoke-OneCell -Dir (Join-Path $Sweep2 $tag) -Tag $tag `
        -ProfileEnum "RT_PROFILE_100HZ_100HZ" -ProfileNameExpect "100Hz100Hz" -Mode 0 -B $B `
        -TimeoutSec 240 -MetaExtra @{ protocol = "NS256_AuthReq_100Hz100Hz_wall10_original"; sweep = "2"; wall = "10s_RAM_limited"; B = $B } }
    }

    foreach ($m in 1, 2) {
      foreach ($B in $BsHi) {
        $tag = "authreq_dmr_100Hz100Hz_$($modeName[$m])_B${B}_wall10"
        $results += Invoke-WithRetry { Invoke-OneCell -Dir (Join-Path $Sweep2 $tag) -Tag $tag `
          -ProfileEnum "RT_PROFILE_100HZ_100HZ" -ProfileNameExpect "100Hz100Hz" -Mode $m -B $B `
          -TimeoutSec 240 -MetaExtra @{ protocol = "NS256_AuthReq_100Hz100Hz_wall10_$($modeName[$m])"; sweep = "2"; wall = "10s_RAM_limited"; B = $B } }
      }
    }
  }
}
finally {
  Restore-Sources
  Write-Prog "Sources restored via git checkout."
}

$results | Export-Csv -NoTypeInformation -Path (Join-Path $OutRoot "campaign_run_status.csv")
$fail = @($results | Where-Object { -not $_.skipped -and -not $_.ok })
Write-Prog ("Campaign finished. cells={0} failed={1}" -f $results.Count, $fail.Count)
if ($fail.Count -gt 0) {
  $fail | ForEach-Object { Write-Prog ("FAIL " + $_.tag) }
  exit 1
}
exit 0
