param(
    [int]$Seconds = 4,
    [string]$Port = "COM5",
    [int]$Baud = 115200
)
$p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$p.ReadTimeout = 500
$p.Open()
Start-Sleep -Milliseconds 500
$p.WriteLine("")
$out = ""
$end = (Get-Date).AddSeconds($Seconds)
while ((Get-Date) -lt $end) {
    try { $out += $p.ReadExisting() } catch { }
    Start-Sleep -Milliseconds 150
}
$p.Close()
[Console]::Out.Write($out)
