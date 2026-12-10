param(
    [string]$Log = "D:\os-system\LinuxViolet\out\serial-boot.log",
    [int]$Seconds = 600
)
$deadline = (Get-Date).AddSeconds(120)
$portName = $null
while ((Get-Date) -lt $deadline) {
    $dev = Get-CimInstance Win32_SerialPort | Where-Object { $_.Name -like '*USB Serial Device*' } | Select-Object -First 1
    if ($dev) { $portName = $dev.DeviceID; break }
    Start-Sleep -Milliseconds 300
}
if (-not $portName) {
    Set-Content -Path $Log -Value "NO_COM_PORT"
    exit 1
}
$sw = New-Object System.IO.StreamWriter($Log, $false)
$sw.AutoFlush = $true
$p = New-Object System.IO.Ports.SerialPort $portName, 115200, 'None', 8, 'One'
$p.ReadTimeout = 300
$p.Open()
$sw.WriteLine("### logger attached to $portName at $(Get-Date -Format o)")
$end = (Get-Date).AddSeconds($Seconds)
while ((Get-Date) -lt $end) {
    try {
        $d = $p.ReadExisting()
        if ($d.Length -gt 0) { $sw.Write($d) }
    } catch { }
    Start-Sleep -Milliseconds 100
}
$sw.WriteLine("### logger detached at $(Get-Date -Format o)")
$p.Close()
$sw.Close()
