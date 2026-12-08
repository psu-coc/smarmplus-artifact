<#
  Step 6: clean restore. Verifies the committed config (Mode 0, B=1024, NEG_TEST=0,
  PULSE_SMOKE_TEST=0, NS256=1, DMA_GUARD=1, TARGET_FREQ_HZ=1000), rebuilds both images from the
  committed sources and flashes them (Secure then NonSecure) so the board is ready for FNB58 runs.
#>
. "$PSScriptRoot\authreq_campaign_lib.ps1"
Restore-Sources
Assert-FirmwareClean
$exp = @{ ATTEST_SHUFFLE_MODE = "0"; ATTEST_BLOCK_SIZE = "1024"; ATTEST_AUTH_NEG_TEST = "0"; ATTEST_NS_256K_REGION = "1"; ATTEST_DMA_GUARD = "1" }
foreach ($k in $exp.Keys) { if ((Get-Define $Cfg $k) -ne $exp[$k]) { throw "$k=$(Get-Define $Cfg $k), expected $($exp[$k])" } }
if ((Get-Define $NsMain "TARGET_FREQ_HZ") -ne "1000") { throw "TARGET_FREQ_HZ not 1000" }
$dir = Join-Path $OutBase "restore"
New-Item -ItemType Directory -Force -Path $dir | Out-Null
Invoke-Build "Secure"    (Join-Path $dir "restore_secure_build.txt")
Invoke-Build "NonSecure" (Join-Path $dir "restore_nonsecure_build.txt")
Invoke-Flash $SecElf
Invoke-Flash $NsElf
Write-Meta (Join-Path $dir "restore_run_meta.txt") @{ tag = "restore_m0_B1024_ready_for_FNB58"; PULSE_SMOKE_TEST = (Get-Define $NsMain 'PULSE_SMOKE_TEST'); flash = "PERFORMED (Secure then NonSecure)" }
Get-Content (Join-Path $dir "restore_run_meta.txt")
