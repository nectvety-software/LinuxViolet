param(
    [string]$Port = "COM5",
    [int]$Baud = 115200,
    [string]$Cmd = "id",
    [string]$OutFile = "D:\os-system\LinuxViolet\out\serial-run.txt"
)
$p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$p.ReadTimeout = 200
$p.Open()
$script:out = ""

function Drain([int]$ms) {
    $end = (Get-Date).AddMilliseconds($ms)
    while ((Get-Date) -lt $end) {
        try { $script:out += $p.ReadExisting() } catch { }
        Start-Sleep -Milliseconds 80
    }
}
function Send([string]$s) {
    $p.Write($s + "`r")
}

Drain 500
Send ""
Drain 900
Send "root"
Drain 1200
Send "novalinux"
Drain 2200
# quiet the kernel console flood (printk console level)
Send "dmesg -n 1"
Drain 600
foreach ($c in ($Cmd -split ';;')) {
    Send "echo ===CMD-BEGIN==="
    Drain 300
    Send $c
    Drain 1800
    Send "echo ===CMD-END==="
    Drain 400
}
$p.Close()
[Console]::Out.Write($script:out)
Set-Content -Path $OutFile -Value $script:out -Encoding UTF8
