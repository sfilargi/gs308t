# Waits until the U-Boot prompt answers, then runs the given commands and logs the replies.
# Defaults are read-only commands.
param(
  [string[]]$Commands = @('version', 'help', 'printenv', 'printsys', 'flshow'),
  [string]$Port = 'COM3',
  [int]$Baud = 115200,
  [int]$WaitSeconds = 45,
  [int]$CommandTimeout = 15,
  [string]$Prompt = 'RTL838x#',
  [string]$Log = (Join-Path $PSScriptRoot 'uboot-info.log')
)
$ErrorActionPreference = 'Stop'
$p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$p.Handshake = 'None'; $p.DtrEnable = $false; $p.RtsEnable = $false; $p.ReadBufferSize = 262144
$out = New-Object System.Text.StringBuilder

function Read-Until([int]$Ms) {
  # Collect until the prompt is the last thing on the line, or time runs out.
  $sb = New-Object System.Text.StringBuilder
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while ($sw.ElapsedMilliseconds -lt $Ms -and $sb.Length -lt 200000) {
    $s = $p.ReadExisting()
    if ($s) { [void]$sb.Append($s) }
    elseif ($sb.ToString().TrimEnd().EndsWith($Prompt)) { Start-Sleep -Milliseconds 150; if ($p.BytesToRead -eq 0) { break } }
    else { Start-Sleep -Milliseconds 10 }
  }
  $sb.ToString()
}
function Send-Line([string]$Line) {
  # Slow typing so U-Boot does not drop characters.
  foreach ($c in $Line.ToCharArray()) { $p.Write([string]$c); Start-Sleep -Milliseconds 5 }
  $p.Write("`r")
}

$ready = $false
try {
  $p.Open(); $p.DiscardInBuffer()
  Write-Output "$(Get-Date -Format HH:mm:ss) waiting for a reply from U-Boot (up to $WaitSeconds s)"
  $end = (Get-Date).AddSeconds($WaitSeconds)
  while ((Get-Date) -lt $end) {
    if ($out.Length -gt 20000) { throw "COM port is flooding with repeated data. Unplug and replug the USB adapter." }
    $s = $p.ReadExisting()
    if ($s) { [void]$out.Append($s); Write-Output "$(Get-Date -Format HH:mm:ss) heard: $($s.Substring(0, [Math]::Min(2000, $s.Length)))"; Start-Sleep -Milliseconds 300; continue }   # still booting
    $p.Write([string][char]3)   # Ctrl-C: fresh prompt. A bare Enter would repeat the last command.
    $r = Read-Until 1500
    [void]$out.Append($r); if ($r) { Write-Output "$(Get-Date -Format HH:mm:ss) after Ctrl-C: $r" }
    # Ctrl-C must bring back a short prompt; boot output alone does not count.
    if ($r.Length -lt 60 -and $r.TrimEnd().EndsWith($Prompt)) { $ready = $true; break }
  }
  if ($ready) {
    Write-Output "$(Get-Date -Format HH:mm:ss) U-Boot answered"
    foreach ($c in $Commands) {
      Send-Line $c
      $r = Read-Until ($CommandTimeout * 1000)
      [void]$out.Append($r)
      Write-Output "=== $c"
      Write-Output $r
    }
  } else { Write-Output 'No reply from U-Boot in time.'; Write-Output $out.ToString() }
} finally {
  if ($p.IsOpen) { $p.Close() }
  [IO.File]::WriteAllText($Log, $out.ToString())
}
