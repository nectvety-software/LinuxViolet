param(
    [string]$Port = "COM5",
    [int]$Baud = 115200,
    [string]$User = "root",
    [string]$Pass = "novalinux"
)
$p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$p.ReadTimeout = 300
$p.Open()
$out = ""

function Drain([int]$ms) {
    $script:out = $script:out
    $end = (Get-Date).AddMilliseconds($ms)
    while ((Get-Date) -lt $end) {
        try { $script:out += $p.ReadExisting() } catch { }
        Start-Sleep -Milliseconds 100
    }
}

Drain 500
$p.Write("`r")
Drain 1500
$p.Write("$User`r")
Drain 1200
$p.Write("$Pass`r")
Drain 1500
$p.Write("export PATH=/sbin:/usr/sbin:/bin:/usr/bin`r")
Drain 400
$commands = @(
    "id",
    "cat /proc/version",
    "ip addr show usb0",
    "ls /sys/class/udc",
    "ls /sys/class/net",
    "ps w",
    "dmesg | tail -25"
)
foreach ($c in $commands) {
    $p.Write("echo ===CMD: $c===`r")
    Drain 250
    $p.Write("$c`r")
    Drain 1500
}
$p.Write("echo ===END===`r")
Drain 600
$p.Close()
[Console]::Out.Write($out)
