param(
    [string]$Port = "COM5",
    [int]$Baud = 115200,
    [string]$Log = "D:\os-system\LinuxViolet\out\serial-fix.txt"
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
Drain 400
$p.Write("`r"); Drain 700
$p.Write("root`r"); Drain 700
$p.Write("novalinux`r"); Drain 1200
$p.Write("export PATH=/sbin:/usr/sbin:/bin:/usr/bin`r"); Drain 300
$commands = @(
    "wget -q -O /usr/lib/libskarnet.so.2.16 http://192.168.42.2:8000/libskarnet.so.2.16 ; echo WRC=\$?",
    "ls -la /usr/lib/libskarnet.so.2.16",
    "/usr/sbin/dropbear -R -p 22 2>&1 ; echo DBRC=\$?",
    "sleep 1",
    "ps w | grep dropbear",
    "cat /proc/net/tcp | grep 0016",
    "cat /proc/uptime"
)
foreach ($c in $commands) {
    $p.Write("echo ===CMD===`r"); Drain 150
    $p.Write("$c`r"); Drain 2000
}
$p.Write("echo ===END===`r"); Drain 500
$p.Close()
Set-Content -Path $Log -Value $out -Encoding UTF8
[Console]::Out.Write("saved $Log (" + $out.Length + " chars)")
