param([string]$Version = '0.1.1', [switch]$PortableOnly)

$ErrorActionPreference = 'Stop'

$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$buildBin = Join-Path $projectRoot 'build/release-win64/bin'
$releaseRoot = Join-Path $projectRoot "release/v$Version"
$payload = Join-Path $releaseRoot 'payload'
$ucrtBin = 'C:/msys64/ucrt64/bin'
$objdump = Join-Path $ucrtBin 'objdump.exe'

if (-not (Test-Path (Join-Path $buildBin 'VenomTerminal.exe'))) { throw 'Release binaries are missing. Build build/release-win64 first.' }
if (Test-Path $releaseRoot) { throw "Refusing to overwrite existing release output: $releaseRoot" }
if (-not (Test-Path $objdump)) { throw "Dependency inspection tool not found: $objdump" }
New-Item -ItemType Directory -Path $payload -Force | Out-Null

foreach ($name in @('VenomTerminal.exe', 'VenomCandle.exe', 'VenomCandleServer.exe', 'libfyers-api-c.dll')) {
    Copy-Item -LiteralPath (Join-Path $buildBin $name) -Destination $payload
}
foreach ($name in @('assets', 'brokers', 'config', 'fonts', 'shaders')) {
    Copy-Item -LiteralPath (Join-Path $buildBin $name) -Destination $payload -Recurse
}

# OpenSSL-based libcurl and WebSocket clients need an explicit trust bundle on
# Windows. Ship the MSYS2 UCRT64 Mozilla CA bundle beside the app executables.
$caBundle = Join-Path (Split-Path -Parent $ucrtBin) 'etc/ssl/certs/ca-bundle.crt'
if (-not (Test-Path -LiteralPath $caBundle)) { throw "Public CA bundle not found: $caBundle" }
Copy-Item -LiteralPath $caBundle -Destination (Join-Path $payload 'cacert.pem')
@'
CA certificate bundle notice

The cacert.pem file is from the MSYS2 ca-certificates package and contains
public root certificates maintained by Mozilla and other certificate
authorities. MSYS2 lists the package license as MPL-2.0 AND GPL-2.0-or-later.

MSYS2 package: https://packages.msys2.org/package/ca-certificates
MPL-2.0: https://www.mozilla.org/MPL/2.0/
GPL-2.0: https://www.gnu.org/licenses/old-licenses/gpl-2.0.html
'@ | Set-Content -Encoding ascii (Join-Path $payload 'cacert-notice.txt')

# Resolve the MinGW runtime DLL closure. Windows API DLLs remain supplied by Windows.
$windowsDlls = @{}
foreach ($name in @(
    'kernel32.dll','user32.dll','gdi32.dll','gdi32full.dll','advapi32.dll','shell32.dll',
    'ole32.dll','oleaut32.dll','comdlg32.dll','comctl32.dll','ws2_32.dll','mswsock.dll',
    'bcrypt.dll','crypt32.dll','secur32.dll','winmm.dll','imm32.dll','setupapi.dll',
    'version.dll','shlwapi.dll','ntdll.dll','rpcrt4.dll','psapi.dll','userenv.dll',
    'dwmapi.dll','uxtheme.dll','wintrust.dll','normaliz.dll','iphlpapi.dll','powrprof.dll'
)) { $windowsDlls[$name] = $true }

$scanned = @{}
while ($true) {
    $next = Get-ChildItem -LiteralPath $payload -File -Recurse | Where-Object {
        $_.Extension -in '.exe', '.dll' -and -not $scanned.ContainsKey($_.FullName)
    } | Select-Object -First 1
    if (-not $next) { break }
    $scanned[$next.FullName] = $true
    $imports = & $objdump -p $next.FullName 2>$null | ForEach-Object {
        if ($_ -match '^\s*DLL Name:\s*(\S+)') { $Matches[1] }
    }
    foreach ($dll in $imports) {
        $dllLower = $dll.ToLowerInvariant()
        if ($windowsDlls.ContainsKey($dllLower) -or $dllLower.StartsWith('api-ms-win-') -or $dllLower.StartsWith('ext-ms-win-')) { continue }
        if (Test-Path (Join-Path $payload $dll)) { continue }
        $fromToolchain = Join-Path $ucrtBin $dll
        if ($dllLower -eq 'vulkan-1.dll') {
            if (-not (Test-Path $fromToolchain)) { throw 'Vulkan loader is required in the release payload.' }
            Copy-Item -LiteralPath $fromToolchain -Destination $payload
            continue
        }
        if (Test-Path (Join-Path (Join-Path $env:WINDIR 'System32') $dll)) { continue }
        if (-not (Test-Path $fromToolchain)) { throw "Unresolved runtime dependency '$dll' imported by '$($next.Name)'" }
        Copy-Item -LiteralPath $fromToolchain -Destination $payload
    }
}

$unexpected = Get-ChildItem -LiteralPath $payload -File -Recurse | Where-Object {
    $_.Extension -in '.cpp', '.c', '.h', '.hpp', '.py', '.ps1', '.bat', '.zip', '.depthlog' -or
    $_.Name -eq 'credentials.json'
}
if ($unexpected) { throw "Source, saved market data, or credentials found in payload: $($unexpected.FullName -join ', ')" }

$portableZip = Join-Path $releaseRoot "VenomCandle-$Version-win-x64-portable.zip"
Compress-Archive -Path (Join-Path $payload '*') -DestinationPath $portableZip -CompressionLevel Optimal

if ($PortableOnly) {
    Get-FileHash -Algorithm SHA256 $portableZip |
        ForEach-Object { '{0} *{1}' -f $_.Hash.ToLowerInvariant(), [IO.Path]::GetFileName($_.Path) } |
        Set-Content -Encoding ascii (Join-Path $releaseRoot 'SHA256SUMS.txt')
    return
}

$compilerCommand = Get-Command 'ISCC.exe' -ErrorAction SilentlyContinue
$compilerPath = if ($compilerCommand) { $compilerCommand.Source } else { $null }
if (-not $compilerPath) {
    $known = 'C:/Program Files (x86)/Inno Setup 6/ISCC.exe'
    if (Test-Path $known) { $compilerPath = $known }
}
if (-not $compilerPath) {
    $known = Join-Path $env:LOCALAPPDATA 'Programs/Inno Setup 6/ISCC.exe'
    if (Test-Path $known) { $compilerPath = $known }
}
if (-not $compilerPath) { throw 'Inno Setup 6 compiler is required to create VenomCandle-Setup.exe.' }
& $compilerPath "/DAppVersion=$Version" (Join-Path $PSScriptRoot 'VenomCandle.iss')
if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed with exit code $LASTEXITCODE" }

$installer = Join-Path $releaseRoot 'VenomCandle-Setup.exe'
if (-not (Test-Path $installer)) { throw 'Installer output was not created.' }
Get-FileHash -Algorithm SHA256 $installer, $portableZip |
    ForEach-Object { '{0} *{1}' -f $_.Hash.ToLowerInvariant(), [IO.Path]::GetFileName($_.Path) } |
    Set-Content -Encoding ascii (Join-Path $releaseRoot 'SHA256SUMS.txt')
