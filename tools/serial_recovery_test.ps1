param(
    [string]$Port = "COM6",
    [int]$Baud = 115200,
    [string]$User = "root",
    [string]$Pass = "novalinux",
    [string]$OutFile = "D:\os-system\LinuxViolet\out\recovery-test.txt"
)
$p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$p.ReadTimeout = 300
$p.Open()
$out = ""

function Drain([int]$ms) {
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
Drain 1800
$p.Write("export PATH=/sbin:/usr/sbin:/bin:/usr/bin`r")
Drain 400
$commands = @(
    "id",
    "uname -a",
    "list-parts",
    "ls -l /dev/mmcblk0 /dev/mmcblk0p1 2>&1 | head",
    "gptnames",
    "df -h",
    "ps w"
)
foreach ($c in $commands) {
    $p.Write("echo ===CMD: $c===`r")
    Drain 350
    $p.Write("$c`r")
    Drain 2500
}
$p.Write("echo ===END===`r")
Drain 800
$p.Close()
[Console]::Out.Write($out)
Set-Content -Path $OutFile -Value $out -Encoding UTF8
