param([string]$Version = '0.1.1')

$ErrorActionPreference = 'Stop'

$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$stage = Join-Path $projectRoot "release/source-v$Version"
$archive = Join-Path $projectRoot "release/v$Version/VenomCandle-$Version-source.zip"
$roots = @('assets','brokers','dashboard','docs','liquidity_heatmap','PineScriptEngine','Scanner','terminal','third_party','VenomCandleChartingLib','CompanyFinanceDownloader')
$excludedSegments = @('.git','backups','build','CMakeFiles','__pycache__')
$excludedExtensions = @('.exe','.dll','.obj','.o','.a','.lib','.pdb','.ilk','.log','.trace','.zip','.depthlog')
$excludedNames = @('credentials.json','imgui.ini')

if (Test-Path $stage) { throw "Refusing to overwrite staged source: $stage" }
if (-not (Test-Path (Split-Path $archive -Parent))) { throw 'Build the release output folder before preparing source.' }
New-Item -ItemType Directory -Path $stage -Force | Out-Null

$rootFiles = @('README.md','main.py','LICENSE','.gitignore')
foreach ($file in $rootFiles) { Copy-Item -LiteralPath (Join-Path $projectRoot $file) -Destination $stage }

foreach ($root in $roots) {
    $sourceRoot = Join-Path $projectRoot $root
    if (-not (Test-Path $sourceRoot)) { continue }
    Get-ChildItem -LiteralPath $sourceRoot -File -Recurse -Force | ForEach-Object {
        $relative = $_.FullName.Substring($sourceRoot.Length).TrimStart('\','/')
        $segments = $relative -split '[\\/]'
        if ($segments | Where-Object { $excludedSegments -contains $_ -or $_ -like 'build*' }) { return }
        if ($excludedNames -contains $_.Name -or $excludedExtensions -contains $_.Extension.ToLowerInvariant()) { return }
        if ($_.Name -like '.env*' -or $_.Extension -in '.key','.pem','.p12','.pfx') { return }
        $destination = Join-Path (Join-Path $stage $root) $relative
        New-Item -ItemType Directory -Path (Split-Path $destination -Parent) -Force | Out-Null
        Copy-Item -LiteralPath $_.FullName -Destination $destination
    }
}

# Third-party Fyers SDK examples ship an embedded access-token string. Keep the
# example files while replacing the literal with a safe value in public source.
$fyersExamples = Join-Path $stage 'third_party/fyers-c-sdk/examples'
if (Test-Path $fyersExamples) {
    Get-ChildItem -LiteralPath $fyersExamples -Filter '*.c' -File | ForEach-Object {
        $content = [IO.File]::ReadAllText($_.FullName)
        $content = [regex]::Replace($content,
            '(?i)(const\s+char\s*\*\s*access_token\s*=\s*")[^"]*(";)',
            '${1}YOUR_ACCESS_TOKEN${2}')
        [IO.File]::WriteAllText($_.FullName, $content, [Text.UTF8Encoding]::new($false))
    }
}

# Include the reproducible Windows packaging recipe, but never prior outputs.
$releaseScripts = Join-Path $stage 'release/windows'
New-Item -ItemType Directory -Path $releaseScripts -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'package.ps1') -Destination $releaseScripts
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'prepare-source.ps1') -Destination $releaseScripts
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'VenomCandle.iss') -Destination $releaseScripts

$suspicious = Get-ChildItem -LiteralPath $stage -File -Recurse | Where-Object {
    $_.Name -eq 'credentials.json' -or $_.Name -like '.env*' -or $_.Extension -in '.key','.pem','.p12','.pfx'
}
if ($suspicious) { throw "Credential-like file entered source staging: $($suspicious.FullName -join ', ')" }

if (Test-Path $archive) { throw "Refusing to overwrite source archive: $archive" }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $archive -CompressionLevel Optimal

Get-FileHash -Algorithm SHA256 $archive |
    ForEach-Object { '{0} *{1}' -f $_.Hash.ToLowerInvariant(), [IO.Path]::GetFileName($_.Path) } |
    Set-Content -Encoding ascii (Join-Path (Split-Path $archive -Parent) "VenomCandle-$Version-source.sha256")
