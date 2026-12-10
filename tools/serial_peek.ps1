param(
    [string]$Port = "COM5",
    [int]$Baud = 115200
)
try {
    $p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
    $p.ReadTimeout = 300
    $p.Open()
    Start-Sleep -Milliseconds 800
    $out = $p.ReadExisting()
    $p.Write("`r")
    Start-Sleep -Milliseconds 1200
    $out += $p.ReadExisting()
    $p.Write("uptime`r")
    Start-Sleep -Milliseconds 1500
    $out += $p.ReadExisting()
    $p.Close()
    [Console]::Out.Write($out)
} catch {
    [Console]::Error.WriteLine("ERR: " + $_.Exception.Message)
}
