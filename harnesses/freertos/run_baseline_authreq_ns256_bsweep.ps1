<#
.SYNOPSIS
  Baseline SMARM (ATTEST_SHUFFLE_MODE=0) block-size sweep on the 256 KiB NS
  region with the AuthReq protocol. For each B: edit ATTEST_BLOCK_SIZE in
  Secure_nsclib/attest_overhead_cfg.h, rebuild Secure + NonSecure, flash both,
  capture 10-round UART. Always restores B=1024 and rebuilds at the end.
  Only the ATTEST_BLOCK_SIZE define is modified (no other source edits).
#>
param(
  [int[]]$Sizes = @(64, 128, 256, 512, 1024, 2048, 4096),
  [string]$Prefix = "baseline_authreq_ns256_original_sweep"
)

$ErrorActionPreference = "Stop"
$ide = "C:\ST\STM32CubeIDE_2.0.0\STM32CubeIDE\plugins"
$env:PATH = "$ide\com.st.stm32cube.ide.mcu.externaltools.make.win32_2.2.0.202409170845\tools\bin;" +
            "$ide\com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32.13.3.rel1.win32_1.0.100.202509120712\tools\bin;" +
            $env:PATH
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
$Cfg  = Join-Path $Root "Secure_nsclib\attest_overhead_cfg.h"
$SecDbg = Join-Path $Root "STM32CubeIDE\Secure\Debug"
$NsDbg  = Join-Path $Root "STM32CubeIDE\NonSecure\Debug"
$SecElf = Join-Path $SecDbg "FreeRTOS_SecureIOToggle_TrustZone_Secure.elf"
$NsElf  = Join-Path $NsDbg  "FreeRTOS_SecureIOToggle_TrustZone_NonSecure.elf"
$LogDir = Join-Path $Root "thesis\03_rt_experiment\baseline_authreq_256k\logs"
$Capture = Join-Path $PSScriptRoot "capture_baseline_authreq_256k.ps1"
$prog = "C:\ST\STM32CubeIDE_2.0.0\STM32CubeIDE\plugins\com.st.stm32cube.ide.mcu.externaltools.cubeprogrammer.win32_2.2.300.202508131133\tools\bin\STM32_Programmer_CLI.exe"
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null

function Set-BlockSize([int]$B) {
  $t = [System.IO.File]::ReadAllText($Cfg)
  $n = [regex]::Replace($t, '(#define\s+ATTEST_BLOCK_SIZE\s+)\d+', "`${1}$B")
  if ($n -eq $t -and $t -notmatch "#define\s+ATTEST_BLOCK_SIZE\s+$B\b") { throw "Block-size edit failed" }
  [System.IO.File]::WriteAllText($Cfg, $n)
  if ([System.IO.File]::ReadAllText($Cfg) -notmatch "#define\s+ATTEST_BLOCK_SIZE\s+$B\b") { throw "Verify B=$B failed" }
}

function Invoke-Build([string]$Dir, [string]$LogFile) {
  Push-Location $Dir
  try {
    & cmd /c "make -j8 all > `"$LogFile`" 2>&1"
    $rc = $LASTEXITCODE
  } finally { Pop-Location }
  if ($rc -ne 0) { throw "Build failed in $Dir (see $LogFile)" }
}

function Invoke-Flash([string]$Elf) {
  & $prog -c port=SWD mode=UR -d $Elf *> $null
  if ($LASTEXITCODE -ne 0) { throw "Flash failed: $Elf" }
}

$summary = @()
try {
  foreach ($B in $Sizes) {
    $tag = "${Prefix}_B$B"
    Write-Host "===== B=$B ====="
    Set-BlockSize $B
    # Dependency tracking should rebuild; force object refresh of the two users of the cfg.
    $bs = Join-Path $LogDir "${tag}_build_secure.txt"
    $bn = Join-Path $LogDir "${tag}_build_nonsecure.txt"
    Invoke-Build $SecDbg $bs
    Invoke-Build $NsDbg  $bn
    $sz = @()
    foreach ($e in @($SecElf, $NsElf)) { $sz += (& arm-none-eabi-size $e | Select-Object -Last 1) }
    $meta = Join-Path $LogDir "${tag}_run_meta.txt"
    @(
      "tag=$tag",
      "ATTEST_SHUFFLE_MODE=0 (original)",
      "ATTEST_BLOCK_SIZE=$B",
      "ATTEST_NS_256K_REGION=1",
      "ATTEST_AUTH_NEG_TEST=0",
      "ATTEST_DMA_GUARD=1",
      "PULSE_SMOKE_TEST=0",
      "branch=$(git -C $Root branch --show-current)",
      "head=$(git -C $Root rev-parse --short HEAD) (+uncommitted working tree)",
      "secure_size=$($sz[0].Trim())",
      "nonsecure_size=$($sz[1].Trim())",
      "secure_elf_sha256=$((Get-FileHash $SecElf -Algorithm SHA256).Hash)",
      "nonsecure_elf_sha256=$((Get-FileHash $NsElf -Algorithm SHA256).Hash)",
      "flash=PERFORMED (Secure then NonSecure)"
    ) | Set-Content $meta
    Invoke-Flash $SecElf
    Invoke-Flash $NsElf
    $timeout = 420
    if ($B -ge 256) { $timeout = 200 }
    & powershell -NoProfile -ExecutionPolicy Bypass -File $Capture -Tag $tag -TimeoutSec $timeout
    $summary += "B=$B capture_exit=$LASTEXITCODE"
    Write-Host $summary[-1]
  }
}
finally {
  Write-Host "===== RESTORE B=1024 and rebuild ====="
  Set-BlockSize 1024
  Invoke-Build $SecDbg (Join-Path $LogDir "${Prefix}_restore_B1024_build_secure.txt")
  Invoke-Build $NsDbg  (Join-Path $LogDir "${Prefix}_restore_B1024_build_nonsecure.txt")
  Write-Host "Restored ATTEST_BLOCK_SIZE=1024 and rebuilt."
}
$summary | ForEach-Object { Write-Host $_ }
