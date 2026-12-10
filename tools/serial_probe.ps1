param(
    [string]$Port = "COM5",
    [int]$Baud = 115200
)
[Console]::Out.WriteLine("probe: start")
try {
    $p = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
    $p.ReadTimeout = 200
    $p.WriteTimeout = 3000
    $p.Open()
    [Console]::Out.WriteLine("probe: open ok")
    $out = ""
    $end = (Get-Date).AddMilliseconds(600)
    while ((Get-Date) -lt $end) {
        try { $out += $p.ReadExisting() } catch { }
        Start-Sleep -Milliseconds 60
    }
    [Console]::Out.WriteLine("probe: drained " + $out.Length + " bytes")
    $p.Write("`r")
    [Console]::Out.WriteLine("probe: wrote CR")
    $end = (Get-Date).AddMilliseconds(1500)
    while ((Get-Date) -lt $end) {
        try { $out += $p.ReadExisting() } catch { }
        Start-Sleep -Milliseconds 60
    }
    $p.Close()
    [Console]::Out.WriteLine("probe: closed, total " + $out.Length + " bytes")
    $tail = $out.Substring([Math]::Max(0, $out.Length - 1500))
    $tail = $tail -replace "`r", ""
    [Console]::Out.WriteLine("---- tail ----")
    [Console]::Out.Write($tail)
} catch {
    [Console]::Out.WriteLine("probe ERR: " + $_.Exception.Message)
}
