<#
  Shared helpers for the AuthReq NS256 non-energy hardware campaign.
  Dot-source from the step scripts:  . "$PSScriptRoot\authreq_campaign_lib.ps1"

  Policy:
   - Only config macros are edited (attest_overhead_cfg.h, NonSecure/Src/main.c,
     rt_experiment_profile.h). Every edit is verified and reverted with
     `git checkout --` (the firmware sources are committed before the campaign).
   - Never overwrites an existing capture (Refuse overwrite).
#>
$ErrorActionPreference = "Stop"

$script:Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
$script:Cfg  = Join-Path $Root "Secure_nsclib\attest_overhead_cfg.h"
$script:NsMain = Join-Path $Root "NonSecure\Src\main.c"
$script:ProfH  = Join-Path $Root "NonSecure\Inc\rt_experiment_profile.h"
$script:SecDbg = Join-Path $Root "STM32CubeIDE\Secure\Debug"
$script:NsDbg  = Join-Path $Root "STM32CubeIDE\NonSecure\Debug"
$script:SecElf = Join-Path $SecDbg "FreeRTOS_SecureIOToggle_TrustZone_Secure.elf"
$script:NsElf  = Join-Path $NsDbg  "FreeRTOS_SecureIOToggle_TrustZone_NonSecure.elf"
$script:OutBase = Join-Path $Root "thesis\03_rt_experiment\authreq_256k_sweep"

$ide = "C:\ST\STM32CubeIDE_2.0.0\STM32CubeIDE\plugins"
$script:GccBin  = "$ide\com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32.13.3.rel1.win32_1.0.100.202509120712\tools\bin"
$script:MakeBin = "$ide\com.st.stm32cube.ide.mcu.externaltools.make.win32_2.2.0.202409170845\tools\bin"
$env:PATH = "$GccBin;$MakeBin;$env:PATH"
$script:Prog = "$ide\com.st.stm32cube.ide.mcu.externaltools.cubeprogrammer.win32_2.2.300.202508131133\tools\bin\STM32_Programmer_CLI.exe"
$script:ComPort = "COM3"

function Set-Define([string]$File, [string]$Name, [string]$Value) {
  $t = [System.IO.File]::ReadAllText($File)
  $re = [regex]"(?m)^(#define\s+$Name\s+)[^\s/]+"
  if (-not $re.IsMatch($t)) { throw "define $Name not found in $File" }
  $n = $re.Replace($t, ('${1}' + $Value), 1)
  [System.IO.File]::WriteAllText($File, $n)
  $chk = [System.IO.File]::ReadAllText($File)
  if (-not ([regex]"(?m)^#define\s+$Name\s+$([regex]::Escape($Value))(\s|/|$)").IsMatch($chk)) {
    throw "verify failed: $Name=$Value in $File"
  }
}

function Get-Define([string]$File, [string]$Name) {
  $m = [regex]::Match([System.IO.File]::ReadAllText($File), "(?m)^#define\s+$Name\s+([^\s/]+)")
  if ($m.Success) { return $m.Groups[1].Value } else { return "NA" }
}

function Restore-Sources {
  & git -C $Root checkout -- "Secure_nsclib/attest_overhead_cfg.h" "NonSecure/Src/main.c" "NonSecure/Inc/rt_experiment_profile.h" | Out-Null
  if ($LASTEXITCODE -ne 0) { throw "git checkout restore failed" }
}

function Assert-FirmwareClean {
  $d = & git -C $Root status --short -- Secure NonSecure Secure_nsclib | Where-Object { $_ -notmatch "STM32CubeIDE" }
  if ($d) { throw "Firmware sources not clean: $($d -join '; ')" }
}

function Invoke-Build([string]$Which, [string]$LogFile) {
  # Force-refresh the objects that depend on config macros (avoid stale objects).
  if ($Which -eq "Secure") {
    $dir = $SecDbg
    foreach ($o in @("Application\User\secure_nsc.o", "Application\User\main.o", "secure_nsclib.o")) {
      $p = Join-Path $dir $o; if (Test-Path $p) { Remove-Item -Force $p }
    }
  } else {
    $dir = $NsDbg
    $p = Join-Path $dir "Application\User\main.o"; if (Test-Path $p) { Remove-Item -Force $p }
  }
  Push-Location $dir
  try { & cmd /c "make -j8 all > `"$LogFile`" 2>&1"; $rc = $LASTEXITCODE } finally { Pop-Location }
  if ($rc -ne 0) { throw "Build failed ($Which), see $LogFile" }
}

function Invoke-Flash([string]$Elf) {
  for ($i = 1; $i -le 2; $i++) {
    & $Prog -c port=SWD mode=UR -d $Elf *> $null
    if ($LASTEXITCODE -eq 0) { return }
    Start-Sleep -Seconds 2
  }
  throw "Flash failed: $Elf"
}

function Get-SizeLine([string]$Elf) {
  $l = & "$GccBin\arm-none-eabi-size.exe" $Elf | Select-Object -Last 1
  $p = ($l.Trim() -split '\s+')
  return [pscustomobject]@{ text = [int]$p[0]; data = [int]$p[1]; bss = [int]$p[2]; dec = [int]$p[3] }
}

function Write-Meta([string]$Path, [hashtable]$Extra) {
  $head = (& git -C $Root rev-parse HEAD)
  $dirty = (& git -C $Root status --short -- Secure NonSecure Secure_nsclib | Where-Object { $_ -notmatch "STM32CubeIDE" }) -join "; "
  if (-not $dirty) { $dirty = "(none)" }
  $s = Get-SizeLine $SecElf; $n = Get-SizeLine $NsElf
  $lines = @(
    "git_head=$head",
    "git_branch=$(& git -C $Root branch --show-current)",
    "tracked_source_edits_vs_head=$dirty",
    "ATTEST_SHUFFLE_MODE=$(Get-Define $Cfg 'ATTEST_SHUFFLE_MODE')",
    "ATTEST_BLOCK_SIZE=$(Get-Define $Cfg 'ATTEST_BLOCK_SIZE')",
    "ATTEST_NS_256K_REGION=$(Get-Define $Cfg 'ATTEST_NS_256K_REGION')",
    "ATTEST_AUTH_NEG_TEST=$(Get-Define $Cfg 'ATTEST_AUTH_NEG_TEST')",
    "ATTEST_DMA_GUARD=$(Get-Define $Cfg 'ATTEST_DMA_GUARD')",
    "TARGET_FREQ_HZ=$(Get-Define $NsMain 'TARGET_FREQ_HZ')",
    "RT_SENSOR_PROFILE=$(Get-Define $ProfH 'RT_SENSOR_PROFILE')",
    "RT_DMR_FORMAL=$(Get-Define $ProfH 'RT_DMR_FORMAL')",
    "secure_size_text_data_bss=$($s.text) $($s.data) $($s.bss)",
    "nonsecure_size_text_data_bss=$($n.text) $($n.data) $($n.bss)",
    "secure_elf_sha256=$((Get-FileHash $SecElf -Algorithm SHA256).Hash)",
    "nonsecure_elf_sha256=$((Get-FileHash $NsElf -Algorithm SHA256).Hash)",
    "built_flashed_utc=$((Get-Date).ToUniversalTime().ToString('o'))"
  )
  foreach ($k in $Extra.Keys) { $lines += "$k=$($Extra[$k])" }
  Set-Content -Path $Path -Value $lines
}

# Capture UART (115200 8N1) after a hard reset until EndRegex matches a line,
# a fault appears, or TimeoutSec elapses. Writes raw + host-timestamped logs.
function Invoke-Capture([string]$Tag, [string]$Dir, [int]$TimeoutSec, [string]$EndRegex = "^FAR mean=") {
  New-Item -ItemType Directory -Force -Path $Dir | Out-Null
  $raw = Join-Path $Dir "${Tag}_uart_capture.txt"
  $ts  = Join-Path $Dir "${Tag}_uart_capture_timestamped.txt"
  if ((Test-Path $raw) -or (Test-Path $ts)) { throw "Refuse overwrite: $raw" }
  $sp = New-Object System.IO.Ports.SerialPort $ComPort, 115200, ([System.IO.Ports.Parity]::None), 8, ([System.IO.Ports.StopBits]::One)
  $sp.ReadTimeout = 200
  $sp.Open(); $sp.DiscardInBuffer()
  & $Prog -c port=SWD mode=UR -rst -hardRst *> $null
  $t0 = Get-Date
  $sb = New-Object System.Text.StringBuilder
  $lineBuf = ""; $tsl = New-Object System.Collections.Generic.List[string]
  $done = $false; $fault = $false
  while (((Get-Date) - $t0).TotalSeconds -lt $TimeoutSec -and -not $done -and -not $fault) {
    $c = $sp.ReadExisting()
    if ($c.Length -gt 0) {
      [void]$sb.Append($c); $lineBuf += $c
      while (($i = $lineBuf.IndexOf("`n")) -ge 0) {
        $line = $lineBuf.Substring(0, $i).TrimEnd("`r"); $lineBuf = $lineBuf.Substring($i + 1)
        $tsl.Add(("[{0,8:F3} s] {1}" -f ((Get-Date) - $t0).TotalSeconds, $line))
        if ($line -match $EndRegex) { $done = $true }
        if ($line -match "SecureFault|HardFault|Unable to find bootable") { $fault = $true }
      }
    } else { Start-Sleep -Milliseconds 40 }
  }
  Start-Sleep -Milliseconds 800
  $tail = $sp.ReadExisting(); if ($tail.Length -gt 0) { [void]$sb.Append($tail); foreach ($l in ($tail -split "`n")) { if ($l.Trim()) { $tsl.Add(("[{0,8:F3} s] {1}" -f ((Get-Date) - $t0).TotalSeconds, $l.TrimEnd("`r"))) } } }
  $sp.Close()
  [System.IO.File]::WriteAllText($raw, $sb.ToString())
  [System.IO.File]::WriteAllLines($ts, $tsl)
  return [pscustomobject]@{ done = $done; fault = $fault; raw = $raw; ts = $ts; elapsed = [math]::Round(((Get-Date) - $t0).TotalSeconds, 1) }
}
