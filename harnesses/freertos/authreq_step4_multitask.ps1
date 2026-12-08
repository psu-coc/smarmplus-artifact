<#
  Step 4: one representative multi-task (dual Sonar+Wheel) confirmation run with AuthReq SMARM.
  Profile 100Hz100Hz (Sonar trigger-only scheduling stub + Wheel), wall observation 10 s,
  Mode 0, B=1024, NS256, RT_DMR_FORMAL=1 (needed for NS RAM), PULSE_SMOKE_TEST=1 and
  PHASE3_WITH_ORIGINAL_SMARM=1 for THIS build only. Sources are restored with git checkout.
  Note: this harness is wall-time based (attestation runs back-to-back during the observation
  window); it does not have a fixed "10 rounds" structure.
#>
param([string]$Profile = "RT_PROFILE_100HZ_100HZ", [string]$Tag = "authreq_ns256_multitask_100Hz100Hz_original_B1024")
. "$PSScriptRoot\authreq_campaign_lib.ps1"
$dir = Join-Path $OutBase "multitask"
New-Item -ItemType Directory -Force -Path $dir | Out-Null
Assert-FirmwareClean
$res = $null
try {
  Set-Define $Cfg "ATTEST_SHUFFLE_MODE" "0"
  Set-Define $Cfg "ATTEST_BLOCK_SIZE" "1024"
  Set-Define $ProfH "RT_SENSOR_PROFILE" $Profile
  Set-Define $ProfH "RT_DMR_FORMAL" "1"
  Set-Define $NsMain "PHASE3_WITH_ORIGINAL_SMARM" "1"
  # PULSE_SMOKE_TEST: the final '#else' branch carries the default.
  $t = [System.IO.File]::ReadAllText($NsMain)
  $re = [regex]"(?m)(#else\r?\n#define PULSE_SMOKE_TEST\s+)0"
  if (-not $re.IsMatch($t)) { throw "PULSE_SMOKE_TEST default branch not found" }
  [System.IO.File]::WriteAllText($NsMain, $re.Replace($t, '${1}1', 1))
  Invoke-Build "Secure"    (Join-Path $dir "${Tag}_build_secure.txt")
  Invoke-Build "NonSecure" (Join-Path $dir "${Tag}_build_nonsecure.txt")
  Invoke-Flash $SecElf
  Invoke-Flash $NsElf
  Write-Meta (Join-Path $dir "${Tag}_run_meta.txt") @{
    tag = $Tag; protocol = "NS256_multitask_dual_wall10_AuthReq"; PHASE3_WITH_ORIGINAL_SMARM = 1; PULSE_SMOKE_TEST = 1
    PULSE_SMOKE_MODE = (Get-Define $NsMain 'PULSE_SMOKE_MODE'); flash = "PERFORMED (Secure then NonSecure)" }
  $res = Invoke-Capture $Tag $dir 240 "PHASE3 DMR done"
}
finally {
  Restore-Sources
  Write-Host "Restored sources via git checkout."
}
Write-Host ("capture done={0} fault={1} elapsed={2}s" -f $res.done, $res.fault, $res.elapsed)
