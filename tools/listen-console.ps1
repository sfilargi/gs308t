# Logs the switch console. Sends only Esc, and only when U-Boot's autoboot prompt shows up.
param(
  [string]$Port = 'COM3',
  [int]$Baud = 115200,
  [int]$Seconds = 540,
  [int]$QuietExit = 20,
  [string]$Log = (Join-Path $PSScriptRoot 'console.log')
)
$ErrorActionPreference = 'Stop'
$p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$p.Handshake = 'None'; $p.DtrEnable = $false; $p.RtsEnable = $false; $p.ReadBufferSize = 262144
Register-ObjectEvent -InputObject $p -EventName ErrorReceived -SourceIdentifier SerialErr | Out-Null
$fs = [IO.File]::Open($Log, 'Create', 'Write', 'Read')
$total = 0; $escSent = $false; $tail = ''; $lastRx = $null
$all = New-Object System.Collections.Generic.List[byte]
try {
  $p.Open(); $p.DiscardInBuffer()
  Write-Output "$(Get-Date -Format HH:mm:ss) listening on $Port at $Baud for up to $Seconds s"
  $end = (Get-Date).AddSeconds($Seconds)
  while ((Get-Date) -lt $end) {
    $n = $p.BytesToRead
    if ($n -gt 0) {
      $b = New-Object byte[] $n
      $n = $p.Read($b, 0, $n)
      if ($total -eq 0) { Write-Output "$(Get-Date -Format HH:mm:ss) first data" }
      $fs.Write($b, 0, $n); $fs.Flush(); $total += $n; $lastRx = Get-Date
      for ($i = 0; $i -lt $n; $i++) { $all.Add($b[$i]) }
      $tail += [Text.Encoding]::ASCII.GetString($b, 0, $n)
      if ($tail.Length -gt 400) { $tail = $tail.Substring($tail.Length - 400) }
      if (-not $escSent -and $tail -match 'Esc key|stop autoboot') {
        1..5 | ForEach-Object { $p.Write([byte[]](27), 0, 1); Start-Sleep -Milliseconds 50 }
        $escSent = $true
        Write-Output "$(Get-Date -Format HH:mm:ss) autoboot prompt seen, sent Esc"
      }
    } else { Start-Sleep -Milliseconds 5 }
    if ($lastRx -and ((Get-Date) - $lastRx).TotalSeconds -gt $QuietExit) { break }
  }
} finally {
  if ($p.IsOpen) { $p.Close() }
  $fs.Close()
}
$errs = @(Get-Event -SourceIdentifier SerialErr -ErrorAction SilentlyContinue)
Write-Output "total bytes: $total; line errors: $($errs.Count)"
$errs | Group-Object { $_.SourceEventArgs.EventType } | ForEach-Object { Write-Output "  $($_.Name): $($_.Count)" }
if ($total) {
  $first = $all.GetRange(0, [Math]::Min(64, $all.Count))
  Write-Output ('first bytes: ' + (($first | ForEach-Object { $_.ToString('X2') }) -join ' '))
  Write-Output '--- text (last 6000 chars) ---'
  $t = [Text.Encoding]::ASCII.GetString($all.ToArray())
  if ($t.Length -gt 6000) { $t = $t.Substring($t.Length - 6000) }
  Write-Output $t
}
