param(
    [Parameter(Mandatory, ParameterSetName='Custom')][uri]$FirmwareUrl,
    [Parameter(Mandatory, ParameterSetName='GitHub')][switch]$GitHub,
    [Parameter(Mandatory)][string]$ImagePath,
    [Parameter(ParameterSetName='Custom')][string]$OutputDirectory = (Join-Path $PSScriptRoot '.pio/ota')
)

$ErrorActionPreference = 'Stop'
if (!$GitHub -and ($FirmwareUrl.Scheme -ne 'https' -or $FirmwareUrl.UserInfo)) {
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
if ($image.Length -le 0 -or $image.Length -gt 0x200000) { throw 'Image does not fit the OTA partition.' }
$manifestDirectory = $OutputDirectory
if ($GitHub) {
    # Publish a stable pointer and a versioned image in the same Git commit.
    $manifestDirectory = Join-Path $PSScriptRoot '../ota'
    $number = [int]$record.build
    $OutputDirectory = Join-Path $manifestDirectory "$number"
    $FirmwareUrl = [uri]"https://raw.githubusercontent.com/hasky4422/digital-hairclip/main/ota/$number/firmware.bin"
    $current = Join-Path $manifestDirectory 'manifest.json'
    if ((Test-Path -LiteralPath $current) -and
        (Get-Content -Raw -LiteralPath $current | ConvertFrom-Json).build -ge $number) {
        throw 'Increase HAIRCLIP_BUILD for a new release.'
    }
    if (Test-Path -LiteralPath (Join-Path $OutputDirectory 'firmware.bin')) {
        throw 'Refusing to overwrite an existing release.'
    }
}
$manifest = [ordered]@{
    board = 'lilygo-t-display-s3-library-v1'
    build = [int]$build.Groups[1].Value
    url = $FirmwareUrl.AbsoluteUri
    size = $image.Length
    sha256 = $digest
}
$key = [System.Security.Cryptography.CngKey]::Open('DigitalHairClip-OTA-v1')
$signer = [System.Security.Cryptography.ECDsaCng]::new($key)
try {
    if ([Convert]::ToHexString($signer.ExportSubjectPublicKeyInfo()) -cne '3059301306072A8648CE3D020106082A8648CE3D030107034200042F788D1E7A968DB19FBA9D5372AFC998D3C315F1ADD3CC352B71660A53CD87D139022EBD10AC7C130895399350C4448E4F37939F3F558243535AEAAE187374B4') {
        throw 'Signing key does not match the key installed on the device.'
    }
    $payload = [Text.Encoding]::ASCII.GetBytes((@($manifest.board, $manifest.build, $manifest.size, $manifest.sha256) -join ':'))
    $format = [System.Security.Cryptography.DSASignatureFormat]::Rfc3279DerSequence
    $hash = [System.Security.Cryptography.HashAlgorithmName]::SHA256
    $signature = $signer.SignData($payload, $hash, $format)
    if (!$signer.VerifyData($payload, $signature, $hash, $format)) { throw 'Invalid signature.' }
    $manifest.signature = [Convert]::ToHexString($signature)
} finally {
    $signer.Dispose()
    $key.Dispose()
}
$null = New-Item -ItemType Directory -Path $OutputDirectory -Force
$destination = Join-Path $OutputDirectory 'firmware.bin'
Copy-Item -LiteralPath $image.FullName -Destination $destination
if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $digest) {
    throw 'Copied image does not match the signed digest.'
}
$manifest | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $manifestDirectory 'manifest.json') -Encoding utf8NoBOM
Write-Output $OutputDirectory
