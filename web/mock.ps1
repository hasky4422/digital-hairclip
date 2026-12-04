param([int]$Port = 8765)
$listener = [System.Net.HttpListener]::new()
$listener.Prefixes.Add("http://localhost:${Port}/")
$html = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'index.html'))
$state = @{ statusText = 'Привет!'; mode = 'normal'; brightness = 16 }
$lists = @{ normal = @(); moods = @() }
$library = [ordered]@{}
$pins = [regex]::Match([Text.Encoding]::UTF8.GetString($html), '(?s)const pinterestTemplates = (\[.*?\n\]);').Groups[1].Value | ConvertFrom-Json
foreach ($pin in $pins) {
    $key = $pin.source.TrimEnd('/').Split('/')[-1]
    $library[$key] = @{libraryKey=$key; revision='initial'; statusText=''; studio=@{kind=$pin.kind;name=$pin.name;pin=$key}}
}
foreach ($entry in (Get-Content -Raw (Join-Path $PSScriptRoot '../firmware/library-defaults.json') | ConvertFrom-Json -AsHashtable)) {
    $entry.revision = 'initial'
    $library[$entry.libraryKey] = $entry
}
$listener.Start()
Write-Host "http://localhost:${Port}/"
try {
    while ($listener.IsListening) {
        $context = $listener.GetContext()
        $request = $context.Request
        $response = $context.Response
        $response.Headers['Cache-Control'] = 'no-store'
        $response.ContentType = 'application/json; charset=utf-8'
        try {
            switch ("$($request.HttpMethod) $($request.Url.AbsolutePath)") {
                'GET /' {
                    $response.ContentType = 'text/html; charset=utf-8'
                    $body = $html
                }
                'GET /mpeg-preview.js' {
                    $response.ContentType = 'application/javascript; charset=utf-8'
                    $body = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'mpeg-preview.js'))
                }
                'GET /gif-decoder.js' {
                    $response.ContentType = 'application/javascript; charset=utf-8'
                    $body = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'gif-decoder.js'))
                }
                { $_ -match '^GET /media/[\w-]+\.(jpg|gif|mp4|m1v)$' } {
                    $response.ContentType = switch ([IO.Path]::GetExtension($request.Url.AbsolutePath)) {
                        '.gif' { 'image/gif' }
                        '.png' { 'image/png' }
                        '.webp' { 'image/webp' }
                        '.mp4' { 'video/mp4' }
                        '.m1v' { 'video/mpeg' }
                        default { 'image/jpeg' }
                    }
                    $asset = $request.Url.AbsolutePath.TrimStart('/')
                    $body = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot $asset))
                }
                'GET /api/state' {
                    $body = [Text.Encoding]::UTF8.GetBytes(($state | ConvertTo-Json -Compress))
                }
                'PUT /api/brightness' {
                    $reader = [IO.StreamReader]::new($request.InputStream, [Text.Encoding]::UTF8)
                    try { $value = ($reader.ReadToEnd() | ConvertFrom-Json -ErrorAction Stop).brightness }
                    finally { $reader.Dispose() }
                    if (($value -isnot [long] -and $value -isnot [int]) -or $value -lt 1 -or $value -gt 16) { throw 'Invalid brightness.' }
                    $state.brightness = $value
                    $body = [Text.Encoding]::UTF8.GetBytes(($state | ConvertTo-Json -Compress))
                }
                'POST /api/media' {
                    $request.InputStream.CopyTo([IO.Stream]::Null)
                    $response.StatusCode = 201
                    $body = [Text.Encoding]::UTF8.GetBytes('{"media":"0123456789abcdef0123456789abcdef"}')
                }
                'GET /api/media/preview' {
                    $response.ContentType = 'image/jpeg'
                    $body = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'media/cat.jpg'))
                }
                'PUT /api/status' {
                    $reader = [IO.StreamReader]::new($request.InputStream, [Text.Encoding]::UTF8)
                    try { $data = $reader.ReadToEnd() | ConvertFrom-Json -ErrorAction Stop }
                    finally { $reader.Dispose() }
                    if ($data.statusText -isnot [string]) { throw 'Expected a statusText string.' }
                    $state.statusText = $data.statusText
                    $body = [Text.Encoding]::UTF8.GetBytes(($state | ConvertTo-Json -Compress))
                }
                'POST /api/session/activity' {
                    $response.StatusCode = 204
                    $body = [byte[]]@()
                }
                { $_ -in 'GET /api/library','PUT /api/library','DELETE /api/library' } {
                    if ($request.HttpMethod -ne 'GET') {
                        $reader = [IO.StreamReader]::new($request.InputStream, [Text.Encoding]::UTF8)
                        try { $data = $reader.ReadToEnd() | ConvertFrom-Json -AsHashtable }
                        finally { $reader.Dispose() }
                        $key = [string]$data.key
                        if ([string]$library[$key].revision -ne [string]$data.revision) {
                            $response.StatusCode = 409
                        } elseif ($request.HttpMethod -eq 'DELETE') { $library.Remove($key) }
                        else {
                            $data.card.libraryKey = $key
                            $data.card.revision = [guid]::NewGuid().ToString()
                            $library[$key] = $data.card
                        }
                    }
                    $body = [Text.Encoding]::UTF8.GetBytes((ConvertTo-Json -InputObject @($library.Values) -Depth 8 -Compress))
                }
                'GET /api/statuses' {
                    $mode = if ($request.QueryString['mode'] -eq 'moods') { 'moods' } else { 'normal' }
                    $body = [Text.Encoding]::UTF8.GetBytes((ConvertTo-Json -InputObject $lists[$mode] -Compress))
                }
                'PUT /api/statuses' {
                    $mode = if ($request.QueryString['mode'] -eq 'moods') { 'moods' } else { 'normal' }
                    $reader = [IO.StreamReader]::new($request.InputStream, [Text.Encoding]::UTF8)
                    try { $lists[$mode] = @($reader.ReadToEnd() | ConvertFrom-Json -ErrorAction Stop) }
                    finally { $reader.Dispose() }
                    $body = [Text.Encoding]::UTF8.GetBytes((ConvertTo-Json -InputObject $lists[$mode] -Compress))
                }
                default {
                    $response.StatusCode = 404
                    $body = [Text.Encoding]::UTF8.GetBytes('{"error":"Not found"}')
                }
            }
        } catch {
            $response.StatusCode = 400
            $body = [Text.Encoding]::UTF8.GetBytes('{"error":"Invalid request"}')
        }
        try {
            $response.ContentLength64 = $body.Length
            $response.OutputStream.Write($body, 0, $body.Length)
        } catch [System.Net.HttpListenerException] {
            Write-Verbose 'Client disconnected.'
        } finally {
            $response.Close()
        }
    }
} finally {
    $listener.Close()
}
