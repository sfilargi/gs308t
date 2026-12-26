# Adapter self-test: join the adapter's TX and RX (switch disconnected) and see if sent text returns.
param([string]$Port = 'COM3', [int]$Baud = 115200, [int]$Seconds = 540, [int]$Need = 10)
$ErrorActionPreference = 'Stop'
$p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$p.Handshake = 'None'; $p.DtrEnable = $false; $p.RtsEnable = $false
$sent = 0; $good = 0; $partial = 0; $streak = 0
try {
  $p.Open()
  Write-Output "$(Get-Date -Format HH:mm:ss) sending test lines on $Port at $Baud for up to $Seconds s"
  $end = (Get-Date).AddSeconds($Seconds)
  while ((Get-Date) -lt $end -and $streak -lt $Need) {
    $p.DiscardInBuffer()
    $msg = "LOOP-{0:D5}-UUUU" -f $sent
    $p.Write($msg); $sent++
    Start-Sleep -Milliseconds 500
    $r = $p.ReadExisting()
    if ($r -ceq $msg) {
      if ($good -eq 0) { Write-Output "$(Get-Date -Format HH:mm:ss) first clean echo: $r" }
      $good++; $streak++
    } else {
      $streak = 0
      if ($r.Length) { $partial++; if ($partial -le 5) { Write-Output "$(Get-Date -Format HH:mm:ss) damaged echo: '$r'" } }
    }
  }
} finally { if ($p.IsOpen) { $p.Close() } }
Write-Output "sent=$sent clean=$good damaged=$partial"
if ($streak -ge $Need) { Write-Output "PASS: $Need clean echoes in a row" } else { Write-Output 'FAIL: no steady clean echo' }
