<#
  Board-level energy at B=1024 for Modes 0/1/2 on commit 6380be7.
  Builds and flashes, waits until the post-flash run is idle, then captures
  FNB58 + COM3 with 3.5 s of pre-reset idle. Restores Mode 0 / B=1024 and
  flashes that image at the end.
#>
. "$PSScriptRoot\authreq_campaign_lib.ps1"
$names = @{ 0 = "original"; 1 = "prng"; 2 = "fpe" }
$Energy = Join-Path $OutBase "energy_fnb58"
$Sync = Join-Path $Root "thesis\03_rt_experiment\energy_fnb58\scripts\fnb58_sync_capture.py"
New-Item -ItemType Directory -Force -Path $Energy | Out-Null

function Wait-RunDone([int]$TimeoutSec = 50) {
  $sp = New-Object System.IO.Ports.SerialPort $ComPort, 115200, ([System.IO.Ports.Parity]::None), 8, ([System.IO.Ports.StopBits]::One)
  $sp.ReadTimeout = 200
  $sp.Open()
  $buf = ""
  $t0 = Get-Date
  $ok = $false
  try {
    while (((Get-Date) - $t0).TotalSeconds -lt $TimeoutSec) {
      $c = $sp.ReadExisting()
      if ($c) {
        $buf += $c
        if ($buf -match "Done\. Press RESET") { $ok = $true; break }
      } else { Start-Sleep -Milliseconds 40 }
    }
  } finally { $sp.Close() }
  if (-not $ok) { throw "Post-flash UART did not reach Done within ${TimeoutSec}s" }
}

Assert-FirmwareClean
if ((git -C $Root rev-parse --short HEAD) -ne "6380be7") { throw "HEAD is not 6380be7" }
try {
  foreach ($m in 0, 1, 2) {
    $tag = "authreq_energy_m${m}_$($names[$m])_B1024"
    $dir = Join-Path $Energy $tag
    if (Test-Path (Join-Path $dir "${tag}_fnb58.csv")) { throw "Refuse overwrite: $dir" }
    Write-Host "===== ENERGY mode=$m B=1024 ====="
    Restore-Sources
    Set-Define $Cfg "ATTEST_SHUFFLE_MODE" "$m"
    Set-Define $Cfg "ATTEST_BLOCK_SIZE" "1024"
    Invoke-Build "Secure"    (Join-Path $Energy "${tag}_build_secure.txt")
    Invoke-Build "NonSecure" (Join-Path $Energy "${tag}_build_nonsecure.txt")
    Invoke-Flash $SecElf
    Invoke-Flash $NsElf
    Write-Host "waiting for post-flash run to finish"
    Wait-RunDone 55
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    Write-Meta (Join-Path $dir "${tag}_run_meta.txt") @{
      tag = $tag; protocol = "NS256_B1024_board_energy_FNB58_NormalTask1000"; rounds = 10
      idle_before_reset_s = 3.5; flash = "PERFORMED then sync capture with SWD reset"
    }
    python $Sync --out-dir $dir --tag $tag --uart-port COM3 --timeout-s 70 --reset-swd --idle-before-reset-s 3.5
    if ($LASTEXITCODE -ne 0) { throw "Sync capture failed for $tag exit=$LASTEXITCODE" }
  }
}
finally {
  Write-Host "===== RESTORE mode 0 B=1024 and flash ====="
  Restore-Sources
  Invoke-Build "Secure"    (Join-Path $Energy "restore_m0_B1024_build_secure.txt")
  Invoke-Build "NonSecure" (Join-Path $Energy "restore_m0_B1024_build_nonsecure.txt")
  Invoke-Flash $SecElf
  Invoke-Flash $NsElf
  Write-Meta (Join-Path $Energy "restore_m0_B1024_run_meta.txt") @{ tag = "restore_m0_B1024"; flash = "PERFORMED" }
}
