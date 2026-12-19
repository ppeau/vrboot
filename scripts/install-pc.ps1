# vrboot for the PC: puts vrboot.exe in %LOCALAPPDATA%\vrboot and starts it (it then starts with Windows).
#   powershell -ExecutionPolicy Bypass -File install-pc.ps1 [-Exe path\to\vrboot.exe]
# Without -Exe, downloads the latest release.
param([string]$Exe = "")
$ErrorActionPreference = "Stop"
$dir = Join-Path $env:LOCALAPPDATA "vrboot"
New-Item -ItemType Directory -Force $dir | Out-Null
$dest = Join-Path $dir "vrboot.exe"
Get-Process vrboot -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $dest } | Stop-Process -Force
Start-Sleep -Milliseconds 500
if ($Exe) {
    Copy-Item $Exe $dest -Force
} else {
    Invoke-WebRequest -UseBasicParsing "https://github.com/ppeau/vrboot/releases/latest/download/vrboot.exe" -OutFile $dest
}
Start-Process $dest
Write-Host "vrboot installed in $dir and started: its icon is next to the clock."
