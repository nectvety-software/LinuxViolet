param(
    [string]$Port = "COM5",
    [int]$Baud = 115200,
    [string]$Log = "D:\os-system\LinuxViolet\out\serial-diag.txt"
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
$p.Write("`r"); Drain 600
$p.Write("root`r"); Drain 600
$p.Write("novalinux`r"); Drain 1200
$p.Write("export PATH=/sbin:/usr/sbin:/bin:/usr/bin`r"); Drain 300

$commands = @(
    "id",
    "ls -la /lib/libz.so.1 /lib/libutmps.so.0.1 /usr/lib/libz.so.1 /usr/lib/libutmps.so.0.1",
    "ls /sys/class/net",
    "ip addr show usb0",
    "cat /sys/kernel/config/usb_gadget/g1/UDC",
    "/usr/sbin/dropbear -R -p 22 ; echo DBRC=\$?",
    "/bin/busybox-extras udhcpd /etc/udhcpd.conf ; echo UDRC=\$?",
    "sleep 1",
    "ps w | grep -E 'dropbear|udhcpd'",
    "ip link set usb0 up ; ip addr add 192.168.42.1/24 dev usb0 ; echo IPRC=\$?",
    "ip addr show usb0",
    "dmesg | grep -iE 'dwc3|rndis|usb0|configfs' | tail -25"
)
foreach ($c in $commands) {
    $p.Write("echo ===CMD===`r"); Drain 200
    $p.Write("$c`r"); Drain 1800
}
$p.Write("echo ===END===`r"); Drain 600
$p.Close()
Set-Content -Path $Log -Value $out -Encoding UTF8
[Console]::Out.Write("saved to $Log (" + $out.Length + " chars)")
