param(
    [Parameter(Mandatory)][uri]$FirmwareUrl,
    [Parameter(Mandatory)][string]$ImagePath,
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '.pio/ota')
)

$ErrorActionPreference = 'Stop'
if ($FirmwareUrl.Scheme -ne 'https' -or $FirmwareUrl.UserInfo) {
    throw 'FirmwareUrl must be a direct HTTPS URL without credentials.'
}
$build = [regex]::Match(
    (Get-Content -Raw (Join-Path $PSScriptRoot 'platformio.ini')),
    '(?m)^\s*-D HAIRCLIP_BUILD=(\d+)\s*$'
)
if (-not $build.Success) { throw 'HAIRCLIP_BUILD is missing from platformio.ini.' }
$image = Get-Item -LiteralPath $ImagePath
$record = Get-Content -Raw -LiteralPath ([IO.Path]::ChangeExtension($image.FullName, '.build.json')) | ConvertFrom-Json
$digest = (Get-FileHash -LiteralPath $image.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
if ($record.sha256 -cne $digest -or $record.build -ne [int]$build.Groups[1].Value) {
    throw 'Image does not match this build. Rebuild before packaging.'
}
$null = New-Item -ItemType Directory -Path $OutputDirectory -Force
Copy-Item -LiteralPath $image.FullName -Destination (Join-Path $OutputDirectory 'firmware.bin')
$manifest = [ordered]@{
    board = 'lilygo-t-display-s3-library-v1'
    build = [int]$build.Groups[1].Value
    url = $FirmwareUrl.AbsoluteUri
    size = $image.Length
    sha256 = $digest
}
$manifest | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $OutputDirectory 'manifest.json') -Encoding utf8NoBOM
Write-Output $OutputDirectory
