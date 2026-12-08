<#
  After the 1000Hz1000Hz matrix: rebuild and flash committed Mode 0, B=1024,
  AUTH_NEG_TEST=0, and confirm a clean single-task boot on COM3.
#>
. "$PSScriptRoot\authreq_campaign_lib.ps1"
Restore-Sources
Assert-FirmwareClean
$exp = @{
  ATTEST_SHUFFLE_MODE = "0"; ATTEST_BLOCK_SIZE = "1024"; ATTEST_AUTH_NEG_TEST = "0"
  ATTEST_NS_256K_REGION = "1"; ATTEST_DMA_GUARD = "1"
}
foreach ($k in $exp.Keys) {
  if ((Get-Define $Cfg $k) -ne $exp[$k]) { throw "$k=$(Get-Define $Cfg $k), expected $($exp[$k])" }
}
if ((Get-Define $NsMain "TARGET_FREQ_HZ") -ne "1000") { throw "TARGET_FREQ_HZ not 1000" }
if ((Get-Define $NsMain "PULSE_SMOKE_TEST") -ne "0") { throw "PULSE_SMOKE_TEST not 0" }
if ((Get-Define $ProfH "RT_DMR_FORMAL") -ne "0") { throw "RT_DMR_FORMAL not 0" }
$dir = Join-Path $OutBase "multitask_1000Hz1000Hz\restore_m0_B1024"
New-Item -ItemType Directory -Force -Path $dir | Out-Null
Invoke-Build "Secure"    (Join-Path $dir "restore_build_secure.txt")
Invoke-Build "NonSecure" (Join-Path $dir "restore_build_nonsecure.txt")
Invoke-Flash $SecElf
Invoke-Flash $NsElf
Write-Meta (Join-Path $dir "restore_run_meta.txt") @{
  tag = "mt1000_restore_m0_B1024"; flash = "PERFORMED (Secure then NonSecure)"
  PULSE_SMOKE_TEST = "0"; RT_DMR_FORMAL = "0"
}
$res = Invoke-Capture "mt1000_restore_boot" $dir 25 "Attest_End round=1"
if (-not $res.done -or $res.fault) { throw "Boot capture failed done=$($res.done) fault=$($res.fault)" }
$body = Get-Content $res.raw -Raw
if ($body -notmatch "SMARM FAR/Energy shuffle=original B=1024 \|M\|=256KiB @0x08040000") {
  throw "Baseline banner missing"
}
if ($body -match "AUTH_FAIL|DMA_GUARD_ABORT|CMSE_FAIL|ATTEST_ERR|SecureFault|HardFault") {
  throw "UART error on restored boot"
}
Write-Host "Clean boot confirmed."
Get-Content (Join-Path $dir "restore_run_meta.txt")
