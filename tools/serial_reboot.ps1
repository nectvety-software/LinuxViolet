param(
    [string]$Port = "COM5",
    [int]$Baud = 115200
)
$p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$p.ReadTimeout = 300
$p.Open()
Start-Sleep -Milliseconds 400
$p.Write("`r"); Start-Sleep -Milliseconds 600
$p.Write("root`r"); Start-Sleep -Milliseconds 600
$p.Write("novalinux`r"); Start-Sleep -Milliseconds 1000
$p.Write("reboot -f`r"); Start-Sleep -Milliseconds 1200
$p.Close()
[Console]::Out.Write("reboot sent")
