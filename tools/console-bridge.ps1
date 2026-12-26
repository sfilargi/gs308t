# Holds the serial port open for the whole session, because this adapter jams when the port is reopened.
# Everything received goes to console-live.log. Lines put in console-send.txt are sent, then the file is removed.
# A line "^C" sends Ctrl-C; an empty line sends Enter (at the U-Boot prompt that repeats the last command).
param(
  [string]$Port = 'COM3',
  [int]$Baud = 115200,
  [int]$Minutes = 60,
  [string]$Log = (Join-Path $PSScriptRoot 'console-live.log'),
  [string]$SendFile = (Join-Path $PSScriptRoot 'console-send.txt')
)
$ErrorActionPreference = 'Stop'
function Write-Status([string]$m) { Write-Output "$(Get-Date -Format HH:mm:ss) $m" }
function Test-PortListed { [System.IO.Ports.SerialPort]::GetPortNames() -contains $Port }

$fs = [IO.File]::Open($Log, 'Append', 'Write', 'Read')
$p = $null; $openedAt = $null; $healthy = $false; $needReplug = $false
$winStart = Get-Date; $winBytes = 0
$end = (Get-Date).AddMinutes($Minutes)
try {
  while ((Get-Date) -lt $end) {
    if ($needReplug) {
      if (-not (Test-PortListed)) { Write-Status 'adapter unplugged'; $needReplug = $false }
      Start-Sleep -Milliseconds 200; continue
    }
    if (-not $p) {
      if (-not (Test-PortListed)) { Start-Sleep -Milliseconds 200; continue }
      try {
        $p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
        $p.Handshake = 'None'; $p.DtrEnable = $false; $p.RtsEnable = $false; $p.ReadBufferSize = 262144
        $p.Open(); $p.DiscardInBuffer()
        $openedAt = Get-Date; $healthy = $false; $winStart = Get-Date; $winBytes = 0
        Write-Status 'port open, checking for a jam'
      } catch { $p = $null; Start-Sleep -Milliseconds 500; continue }
    }
    try {
      $n = $p.BytesToRead
      if ($n -gt 0) {
        $b = New-Object byte[] $n
        $n = $p.Read($b, 0, $n)
        $winBytes += $n
        if ($healthy) { $fs.Write($b, 0, $n); $fs.Flush() }
      } else { Start-Sleep -Milliseconds 10 }
      # 115200 baud carries at most about 11,500 bytes a second.
      if (((Get-Date) - $winStart).TotalMilliseconds -ge 1000) {
        if ($winBytes -gt 20000) {
          $p.Close(); $p = $null; $healthy = $false; $needReplug = $true
          Write-Status 'JAMMED: waiting for the USB adapter to be unplugged and replugged'
          continue
        }
        $winStart = Get-Date; $winBytes = 0
        if (-not $healthy) { $healthy = $true; Write-Status 'port healthy' }
      }
      if ($healthy -and (Test-Path $SendFile)) {
        $lines = [IO.File]::ReadAllLines($SendFile); [IO.File]::Delete($SendFile)
        foreach ($l in $lines) {
          if ($l -eq '^C') { $p.Write([string][char]3); Start-Sleep -Milliseconds 500 }
          else {
            foreach ($c in $l.ToCharArray()) { $p.Write([string]$c); Start-Sleep -Milliseconds 5 }
            $p.Write("`r"); Start-Sleep -Milliseconds 300
          }
          Write-Status "sent: $l"
        }
      }
    } catch {
      Write-Status "port lost: $($_.Exception.Message)"
      try { $p.Close() } catch {}
      $p = $null; $healthy = $false; Start-Sleep -Milliseconds 500
    }
  }
} finally {
  if ($p) { try { $p.Close() } catch {} }
  $fs.Close()
  Write-Status 'bridge stopped'
}
