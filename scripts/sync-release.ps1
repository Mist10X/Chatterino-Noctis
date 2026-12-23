param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^\d{1,9}\.\d{1,9}\.\d{1,9}$')]
    [string]$Version
)

$ErrorActionPreference = 'Stop'
$installerName = "ChatterinoNoctis-Setup-$Version.exe"
$checksumName = "SHA256SUMS-$Version.txt"
$releaseBase = "https://github.com/Mist10X/Chatterino-Noctis/releases/download/v$Version"
$tempRoot = Join-Path ([System.IO.Path]::GetTempPath()) "noctis-download-sync-$Version-$PID"
$installerSource = Join-Path $tempRoot $installerName
$checksumSource = Join-Path $tempRoot 'SHA256SUMS.txt'
$assetRoot = Join-Path (Resolve-Path -LiteralPath "$PSScriptRoot/../assets").Path 'downloads'
$installerTarget = Join-Path $assetRoot $installerName
$checksumTarget = Join-Path $assetRoot $checksumName
$manifestTarget = Join-Path $assetRoot 'latest.json'
$pageTarget = Join-Path (Resolve-Path -LiteralPath "$PSScriptRoot/..").Path 'index.html'

New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
New-Item -ItemType Directory -Path $assetRoot -Force | Out-Null

& curl.exe --fail --location --silent --show-error --retry 2 --max-time 180 `
    --output $checksumSource "$releaseBase/SHA256SUMS.txt"
if ($LASTEXITCODE -ne 0) { throw 'Could not download the official checksum file.' }

$checksumLine = Get-Content -LiteralPath $checksumSource | Where-Object {
    $_ -match ("\s" + [regex]::Escape($installerName) + '$')
} | Select-Object -First 1
if (!$checksumLine) { throw 'The checksum file does not list the expected installer.' }
$expectedHash = ($checksumLine -split '\s+')[0].ToLowerInvariant()
if ($expectedHash -notmatch '^[a-f0-9]{64}$') { throw 'The installer checksum is malformed.' }

& curl.exe --fail --location --silent --show-error --retry 2 --max-time 180 `
    --output $installerSource "$releaseBase/$installerName"
if ($LASTEXITCODE -ne 0) { throw 'Could not download the official Windows installer.' }

$installer = Get-Item -LiteralPath $installerSource
if ($installer.Length -lt 1000000 -or $installer.Length -gt 100000000) {
    throw "Unexpected installer size: $($installer.Length) bytes."
}
$actualHash = (Get-FileHash -LiteralPath $installerSource -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actualHash -ne $expectedHash) { throw 'The downloaded installer does not match the official SHA-256.' }

$checksumLine = $checksumLine -replace '^\s*[a-fA-F0-9]{64}', $actualHash
[System.IO.File]::WriteAllText($checksumSource, "$checksumLine`n", [System.Text.UTF8Encoding]::new($false))
Copy-Item -LiteralPath $installerSource -Destination $installerTarget -Force
Copy-Item -LiteralPath $checksumSource -Destination $checksumTarget -Force
$manifest = [ordered]@{
    version = $Version
    installer = $installerName
    checksums = $checksumName
    size = $installer.Length
    sha256 = $actualHash
}
$json = $manifest | ConvertTo-Json
[System.IO.File]::WriteAllText($manifestTarget, "$json`n", [System.Text.UTF8Encoding]::new($false))

$page = [System.IO.File]::ReadAllText($pageTarget)
$versionPattern = '<span data-release-version>[^<]*</span>'
$sizePattern = '<span class="file-meta" data-release-size>[^<]*</span>'
$installerPattern = '<a class="button primary" data-release-installer href="[^"]+" download="[^"]+">'
$checksumPattern = '<a data-release-checksums href="[^"]+" download="[^"]+">Контрольные суммы SHA-256</a>'
foreach ($pattern in @($versionPattern, $sizePattern, $installerPattern, $checksumPattern)) {
    $minimum = if ($pattern -eq $installerPattern) { 2 } else { 1 }
    if ([regex]::Matches($page, $pattern).Count -ne $minimum) {
        throw "Could not safely update the expected release links in index.html: $pattern"
    }
}
$megabytes = (($installer.Length / 1000000).ToString('0.#', [System.Globalization.CultureInfo]::InvariantCulture) -replace '\.', ',')
$page = [regex]::Replace($page, $versionPattern, "<span data-release-version>Версия $Version</span>")
$page = [regex]::Replace($page, $sizePattern, "<span class=`"file-meta`" data-release-size>EXE · $megabytes МБ</span>")
$installerAnchor = "<a class=`"button primary`" data-release-installer href=`"assets/downloads/$installerName`" download=`"$installerName`">"
$page = [regex]::Replace($page, $installerPattern, [System.Text.RegularExpressions.MatchEvaluator]{ param($match) $installerAnchor })
$checksumAnchor = "<a data-release-checksums href=`"assets/downloads/$checksumName`" download=`"$checksumName`">Контрольные суммы SHA-256</a>"
$page = [regex]::Replace($page, $checksumPattern, $checksumAnchor)
[System.IO.File]::WriteAllText($pageTarget, $page, [System.Text.UTF8Encoding]::new($false))

"Mirrored $installerName ($($installer.Length) bytes, SHA-256 $actualHash)"
"Updated $manifestTarget"
Remove-Item -LiteralPath $installerSource, $checksumSource -Force
