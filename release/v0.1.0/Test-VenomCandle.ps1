$ErrorActionPreference = 'Stop'

function Write-Pass([string] $Message) { Write-Host "PASS  $Message" -ForegroundColor Green }
function Send-Rpc([string] $Method, [hashtable] $Params) {
    $body = @{ version = '1'; id = [guid]::NewGuid().ToString('N'); method = $Method; params = $Params } |
        ConvertTo-Json -Depth 12 -Compress
    Invoke-RestMethod -Method Post -Uri "$script:baseUrl/api/v1/rpc" -ContentType 'application/json' -Body $body -TimeoutSec 10
}

$installCandidates = @(
    (Join-Path $env:LOCALAPPDATA 'Programs\VenomCandle'),
    (Join-Path $env:ProgramFiles 'VenomCandle'),
    (Join-Path ${env:ProgramFiles(x86)} 'VenomCandle')
) | Where-Object { $_ -and (Test-Path (Join-Path $_ 'VenomCandleServer.exe')) }

if ($installCandidates.Count -gt 0) {
    $installDir = $installCandidates[0]
} else {
    $installDir = (Read-Host 'Paste the VenomCandle install folder path (or press Enter to cancel)').Trim('"')
    if (-not $installDir -or -not (Test-Path (Join-Path $installDir 'VenomCandleServer.exe'))) {
        throw 'Could not find VenomCandleServer.exe in the selected folder.'
    }
}

$serverExe = Join-Path $installDir 'VenomCandleServer.exe'
$chartExe = Join-Path $installDir 'VenomCandle.exe'
if (-not (Test-Path $chartExe)) { throw 'VenomCandle.exe is missing from the installation folder.' }
if (-not (Test-Path (Join-Path $installDir 'vulkan-1.dll'))) { throw 'The packaged Vulkan loader is missing.' }
Write-Pass 'Installer includes the desktop app, server and Vulkan loader.'

$port = Get-Random -Minimum 31000 -Maximum 49000
$script:baseUrl = "http://127.0.0.1:$port"
$server = Start-Process -FilePath $serverExe -ArgumentList @('--port', "$port") -WorkingDirectory $installDir -PassThru -WindowStyle Hidden
try {
    $health = $null
    for ($attempt = 0; $attempt -lt 30; $attempt++) {
        if ($server.HasExited) { throw "VenomCandleServer exited with code $($server.ExitCode)." }
        try { $health = Invoke-RestMethod -Uri "$script:baseUrl/health" -TimeoutSec 2; break } catch { Start-Sleep -Milliseconds 500 }
    }
    if (-not $health -or $health.status -ne 'ok') { throw 'The local server health check did not return status=ok.' }
    Write-Pass 'Local server starts and passes its health check.'

    $bars = @(
        @{ time = 1735689600; open = 100.0; high = 102.0; low = 99.0; close = 101.0; volume = 500.0 },
        @{ time = 1735689660; open = 101.0; high = 104.0; low = 100.0; close = 103.0; volume = 650.0 },
        @{ time = 1735689720; open = 103.0; high = 105.0; low = 102.0; close = 104.0; volume = 700.0 }
    )
    $pine = Send-Rpc 'indicator.execute_script' @{
        symbol = 'DEMO'; timeframe = '1m'
        source = "indicator(`"Release smoke test`")`nplot(ta.sma(close, 2))"
        bars = $bars
    }
    if ($pine.error) { throw "Pine execution failed: $($pine.error.message)" }
    if ($pine.result.bars_processed -ne 3 -or $pine.result.plots.Count -lt 1) { throw 'Pine execution returned no expected results.' }
    Write-Pass 'Pine script executes against sample candles.'

    $chart = Send-Rpc 'chart.create' @{
        symbol = 'DEMO'; timeframe = '1m'; chart_type = 'candlestick'; bars = $bars
    }
    if ($chart.error) { throw "Desktop connection failed: $($chart.error.message)" }
    if (-not $chart.result.chart_id -or $chart.result.candle_count -ne 3) { throw 'Desktop host did not accept the sample chart.' }
    Write-Pass 'Server sends a chart to the desktop app.'

    $features = $null
    for ($attempt = 0; $attempt -lt 20; $attempt++) {
        $caps = Send-Rpc 'system.capabilities' @{}
        $features = $caps.result.features
        if ($features.desktop_host_connected -and $features.chart_rendering) { break }
        Start-Sleep -Milliseconds 500
    }
    if (-not $features.desktop_host_connected -or -not $features.chart_rendering) {
        throw 'The desktop app did not register chart-rendering support with the server.'
    }
    Write-Pass 'Desktop-server bridge reports chart rendering available.'
    Write-Host ''
    Write-Host 'VISUAL CHECK: A VenomCandle demo window should now show the three sample candles.' -ForegroundColor Cyan
    Write-Host 'If the window is visible and the candles render, Vulkan chart rendering passed.' -ForegroundColor Cyan
    Write-Host 'Keep this window open to inspect it, then press Enter here to finish.' -ForegroundColor Cyan
    [void](Read-Host)
} finally {
    if ($server -and -not $server.HasExited) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
}

Write-Host ''
Write-Host 'All automatic checks passed.' -ForegroundColor Green
