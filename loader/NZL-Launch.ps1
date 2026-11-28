# NZL-Launch.ps1 — one-shot launcher: driver -> game -> overlay.
#
# Double-click (or run as admin). Everything starts in order:
#   1. self-elevate
#   2. load driver.sys via kdmapper (skips if already live)
#   3. start ROB RUN via Steam (skips if already running)
#   4. start nzl_overlay.exe and supervise it: if it dies with an error
#      while the game is still running, it is restarted automatically.
# The overlay itself waits for missing pieces and reconnects across
# loading screens (lobby<->match), so nothing needs a manual restart.
$ErrorActionPreference = 'Stop'

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
  Write-Host "[NZL] requesting administrator rights..."
  Start-Process powershell "-ExecutionPolicy Bypass -File `"$PSCommandPath`"" -Verb RunAs
  exit 0
}

$dir = Split-Path -Parent $PSCommandPath
Write-Host "=== NZL Studio launcher ==="

# ---- 2. driver ----
& "$dir\NZL-LoadDriver.ps1"
if ($LASTEXITCODE -ne 0) {
  Write-Host "[NZL] driver load failed (code $LASTEXITCODE)." -ForegroundColor Red
  exit 1
}

# ---- 3. game ----
$game = Get-Process -Name "ROB RUN" -ErrorAction SilentlyContinue
if (-not $game) {
  Write-Host "[NZL] starting ROB RUN via Steam..."
  Start-Process "steam://rungameid/4262460"
  $deadline = (Get-Date).AddSeconds(180)
  while (-not (Get-Process -Name "ROB RUN" -ErrorAction SilentlyContinue)) {
    if ((Get-Date) -gt $deadline) {
      Write-Host "[NZL] game did not start within 3 min. Start Steam and try again." -ForegroundColor Red
      exit 2
    }
    Start-Sleep -Seconds 2
  }
}
Write-Host "[NZL] game running."

# ---- 4. overlay (supervised) ----
while ($true) {
  Write-Host "[NZL] starting overlay..."
  $p = Start-Process -FilePath "$dir\nzl_overlay.exe" -WorkingDirectory $dir -Wait -PassThru
  $code = $p.ExitCode
  if ($code -eq 0) {
    Write-Host "[NZL] overlay closed normally. Driver unloaded. Bye."
    break
  }
  $game = Get-Process -Name "ROB RUN" -ErrorAction SilentlyContinue
  if (-not $game) {
    Write-Host "[NZL] game exited - finishing."
    break
  }
  Write-Host "[NZL] overlay exited with code $code - restarting in 3 s..."
  Start-Sleep -Seconds 3
}
