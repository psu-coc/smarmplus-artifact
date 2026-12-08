<#
  Step 5: static memory / Secure RAM footprint for Modes 0,1,2 at B=1024 (NS256, AuthReq).
  Builds Secure + NonSecure (no flash), snapshots size/nm/objdump/.su/.map per mode, then runs
  authreq_footprint_analyze.py. Sources restored with git checkout.
#>
. "$PSScriptRoot\authreq_campaign_lib.ps1"
$names = @{ 0 = "original"; 1 = "prng"; 2 = "fpe" }
$fp = Join-Path $OutBase "footprint"
$bld = Join-Path $fp "builds"
New-Item -ItemType Directory -Force -Path $bld | Out-Null
Assert-FirmwareClean
try {
  foreach ($m in 0, 1, 2) {
    $cell = Join-Path $bld "m${m}_$($names[$m])_B1024"
    if (Test-Path (Join-Path $cell "run_meta.txt")) { throw "Refuse overwrite: $cell" }
    New-Item -ItemType Directory -Force -Path $cell | Out-Null
    Restore-Sources
    Set-Define $Cfg "ATTEST_SHUFFLE_MODE" "$m"
    Set-Define $Cfg "ATTEST_BLOCK_SIZE" "1024"
    Invoke-Build "Secure"    (Join-Path $cell "secure_build.txt")
    Invoke-Build "NonSecure" (Join-Path $cell "nonsecure_build.txt")
    Copy-Item $SecElf (Join-Path $cell "Secure.elf") -Force
    Copy-Item $NsElf  (Join-Path $cell "NonSecure.elf") -Force
    Get-ChildItem $SecDbg -Filter *.map | Select-Object -First 1 | Copy-Item -Destination (Join-Path $cell "Secure.map") -Force
    Get-ChildItem $NsDbg  -Filter *.map | Select-Object -First 1 | Copy-Item -Destination (Join-Path $cell "NonSecure.map") -Force
    & "$GccBin\arm-none-eabi-size.exe" $SecElf | Set-Content (Join-Path $cell "secure_size.txt") -Encoding utf8
    & "$GccBin\arm-none-eabi-size.exe" $NsElf  | Set-Content (Join-Path $cell "nonsecure_size.txt") -Encoding utf8
    & "$GccBin\arm-none-eabi-nm.exe" -S $SecElf | Set-Content (Join-Path $cell "secure_nm.txt") -Encoding utf8
    & "$GccBin\arm-none-eabi-objdump.exe" -d $SecElf | Set-Content (Join-Path $cell "secure_dis.txt") -Encoding utf8
    & "$GccBin\arm-none-eabi-objdump.exe" -h $SecElf | Set-Content (Join-Path $cell "secure_sections.txt") -Encoding utf8
    & "$GccBin\arm-none-eabi-objdump.exe" -h $NsElf  | Set-Content (Join-Path $cell "nonsecure_sections.txt") -Encoding utf8
    Get-ChildItem $SecDbg -Recurse -Filter *.su | ForEach-Object { Get-Content $_.FullName } | Set-Content (Join-Path $cell "secure_all.su") -Encoding utf8
    Write-Meta (Join-Path $cell "run_meta.txt") @{ tag = "m${m}_$($names[$m])_B1024"; flash = "NOT_PERFORMED (static analysis)"; compiler = (& "$GccBin\arm-none-eabi-gcc.exe" --version | Select-Object -First 1) }
    Write-Host "snapshot m=$m done"
  }
}
finally {
  Restore-Sources
  Write-Host "Restored sources via git checkout."
}
python (Join-Path $PSScriptRoot "authreq_footprint_analyze.py")
