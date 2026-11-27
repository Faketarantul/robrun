# NZL-LoadDriver.ps1 — map driver.sys via kdmapper (elevated).
# Mirrors the original NZL-Studio.bat flow: check admin, run kdmapper.
# If the driver transport is already live (registry key + openable
# section), skip mapping so re-running the loader is a no-op — no
# reboot needed between test runs. The overlay sends cmd 10 on exit to
# tear the transport down, after which this maps a fresh instance.
$ErrorActionPreference = 'Stop'
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
  Write-Host "Run as Administrator." -ForegroundColor Red
  Start-Process powershell "-ExecutionPolicy Bypass -File `"$PSCommandPath`"" -Verb RunAs
  exit 1
}

# Already loaded? Check registry + section (OpenExisting maps to a real
# OpenFileMappingW, so a live driver's section opens successfully).
$regPath = "HKLM:\SYSTEM\NaCoreFilter"
if (Test-Path $regPath) {
  $shm = (Get-ItemProperty -Path $regPath -Name Shm -ErrorAction SilentlyContinue).Shm
  if ($shm) {
    try {
      $mm = [System.IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting("Global\$shm", [System.IO.MemoryMappedFiles.MemoryMappedFileAccess]::ReadWrite)
      $mm.Dispose()
      Write-Host "[NZL] driver already loaded (transport live). Skipping map."
      exit 0
    } catch {
      # Section not openable -> stale registry from a crashed run. Clean it.
      Write-Host "[NZL] stale registry key found, cleaning..."
      Remove-Item -Path $regPath -Recurse -Force -ErrorAction SilentlyContinue
    }
  }
}

$dir = Split-Path -Parent $PSCommandPath
$kd = Join-Path $dir "kdmapper.exe"
$drv = Join-Path $dir "driver.sys"
if (-not (Test-Path $kd))  { Write-Host "kdmapper.exe not found in $dir" -ForegroundColor Red; exit 2 }
if (-not (Test-Path $drv)) { Write-Host "driver.sys not found in $dir" -ForegroundColor Red; exit 2 }
Write-Host "[NZL] mapping driver.sys via kdmapper..."
& $kd $drv
if ($LASTEXITCODE -ne 0) { Write-Host "[NZL] kdmapper failed ($LASTEXITCODE)." -ForegroundColor Red; exit 3 }
Write-Host "[NZL] driver loaded. Launch ROB RUN, then run nzl_overlay.exe."
exit 0
