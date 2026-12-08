<#
  Step 2: hardware reject-path & counter-integrity validation (ATTEST_AUTH_NEG_TEST=1).
  Mode 0, B=1024, NS256, DMA guard on. Restores config immediately afterwards.
#>
. "$PSScriptRoot\authreq_campaign_lib.ps1"
$dir = Join-Path $OutBase "neg_test"
$tag = "authreq_negtest_original_B1024"
New-Item -ItemType Directory -Force -Path $dir | Out-Null
Assert-FirmwareClean
$result = $null
try {
  Set-Define $Cfg "ATTEST_AUTH_NEG_TEST" "1"
  Set-Define $Cfg "ATTEST_SHUFFLE_MODE" "0"
  Set-Define $Cfg "ATTEST_BLOCK_SIZE" "1024"
  Invoke-Build "Secure"    (Join-Path $dir "${tag}_build_secure.txt")
  Invoke-Build "NonSecure" (Join-Path $dir "${tag}_build_nonsecure.txt")
  Invoke-Flash $SecElf
  Invoke-Flash $NsElf
  Write-Meta (Join-Path $dir "${tag}_run_meta.txt") @{ tag = $tag; purpose = "AuthReq reject-path + counter integrity (hardware)"; flash = "PERFORMED (Secure then NonSecure)" }
  $result = Invoke-Capture $tag $dir 150
}
finally {
  Restore-Sources
  Write-Host "Restored sources via git checkout (ATTEST_AUTH_NEG_TEST back to committed value)."
}
Write-Host ("capture done={0} fault={1} elapsed={2}s" -f $result.done, $result.fault, $result.elapsed)
Write-Host $result.ts
