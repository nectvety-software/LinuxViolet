param(
    [string]$Port = "COM6",
    [int]$Baud = 115200,
    [string]$User = "root",
    [string]$Pass = "novalinux",
    [string]$Cmd = "id",
    [string]$OutFile = "D:\os-system\LinuxViolet\out\serial-cmd.txt"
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
foreach ($c in ($Cmd -split ';;')) {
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
