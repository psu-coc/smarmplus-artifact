<#
  1000Hz1000Hz Sonar+Wheel timed observation, Modes 0/1/2 x B in {1024,2048,4096}.
  NS256, AuthReq, DMA guard on, negative test off. Restores committed sources at the end.
#>
. "$PSScriptRoot\authreq_campaign_lib.ps1"
$names = @{ 0 = "original"; 1 = "prng"; 2 = "fpe" }
$Out = Join-Path $OutBase "multitask_1000Hz1000Hz"
New-Item -ItemType Directory -Force -Path $Out | Out-Null
Assert-FirmwareClean
try {
  foreach ($m in 0, 1, 2) {
    foreach ($B in 1024, 2048, 4096) {
      $tag = "authreq_mt1000_m${m}_$($names[$m])_B$B"
      $dir = Join-Path $Out $tag
      $raw = Join-Path $dir "${tag}_uart_capture.txt"
      if ((Test-Path $raw) -and ((Get-Content $raw -Raw) -match "PHASE3 DMR done")) {
        Write-Host "skip $tag"; continue
      }
      Write-Host "===== $tag ====="
      Restore-Sources
      Set-Define $Cfg "ATTEST_SHUFFLE_MODE" "$m"
      Set-Define $Cfg "ATTEST_BLOCK_SIZE" "$B"
      Set-Define $ProfH "RT_SENSOR_PROFILE" "RT_PROFILE_1000HZ_1000HZ"
      Set-Define $ProfH "RT_DMR_FORMAL" "1"
      Set-Define $NsMain "PHASE3_WITH_ORIGINAL_SMARM" "1"
      $t = [System.IO.File]::ReadAllText($NsMain)
      $re = [regex]"(?m)(#else\r?\n#define PULSE_SMOKE_TEST\s+)0"
      if (-not $re.IsMatch($t)) { throw "PULSE_SMOKE_TEST default branch not found" }
      [System.IO.File]::WriteAllText($NsMain, $re.Replace($t, '${1}1', 1))
      New-Item -ItemType Directory -Force -Path $dir | Out-Null
      Invoke-Build "Secure"    (Join-Path $dir "${tag}_build_secure.txt")
      Invoke-Build "NonSecure" (Join-Path $dir "${tag}_build_nonsecure.txt")
      Invoke-Flash $SecElf
      Invoke-Flash $NsElf
      Write-Meta (Join-Path $dir "${tag}_run_meta.txt") @{
        tag = $tag; protocol = "NS256_multitask_1000Hz1000Hz_wall15_AuthReq"
        PHASE3_WITH_ORIGINAL_SMARM = 1; PULSE_SMOKE_TEST = 1
        flash = "PERFORMED (Secure then NonSecure)"
      }
      $res = Invoke-Capture $tag $dir 150 "PHASE3 DMR done"
      if (-not $res.done -or $res.fault) { throw "Capture failed $tag done=$($res.done) fault=$($res.fault)" }
      $body = Get-Content $res.raw -Raw
      if ($body -match "AUTH_FAIL|DMA_GUARD_ABORT|CMSE_FAIL|ATTEST_ERR|SecureFault|HardFault") {
        throw "UART error line in $tag"
      }
      if ($body -notmatch "profile=1000Hz1000Hz" -or $body -notmatch "shuffle_mode=$($names[$m])" -or $body -notmatch "B=$B") {
        throw "Banner mismatch in $tag"
      }
      Write-Host ("OK {0} ({1}s)" -f $tag, $res.elapsed)
    }
  }
}
finally {
  Restore-Sources
  Write-Host "Sources restored via git checkout."
}
