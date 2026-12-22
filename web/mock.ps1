param([int]$Port = 8765)
$listener = [System.Net.HttpListener]::new()
$listener.Prefixes.Add("http://localhost:${Port}/")
$html = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'index.html'))
$state = @{ statusText = 'Привет!'; mode = 'normal'; brightness = 16; developerMode = $false; side = 'left'; clipId = 'Demo'; externalPower = $false; remainingMs = 300000; build=64;feedRevision=1;activeFeed=0;storage = @{usedBytes=5824512;totalBytes=12451840;uploadBytes=5000000} }
$lastAction = [datetime]::UtcNow
$lists = @{ normal = @(); moods = @() }
$library = [ordered]@{}
$names = @{}
$deviceFiles = @{}
$draft = $null
$pins = [regex]::Match((Get-Content -Raw (Join-Path $PSScriptRoot 'media-editor.js')), '(?s)const pinterestTemplates = (\[.*?\n\]);').Groups[1].Value | ConvertFrom-Json
foreach ($pin in $pins) {
    $key = $pin.source.TrimEnd('/').Split('/')[-1]
    $library[$key] = @{libraryKey=$key; revision='initial'; statusText=''; studio=@{kind=$pin.kind;name=$pin.name;pin=$key}}
}
foreach ($entry in (Get-Content -Raw (Join-Path $PSScriptRoot '../firmware/library-defaults.json') | ConvertFrom-Json -AsHashtable)) {
    $entry.revision = 'initial'
    $library[$entry.libraryKey] = $entry
}
$book = @{revision=1;active=0;feeds=@(
    @{name='Основная';keys=@('mood-2','mood-3');seconds=0;interval=60;pin='mood-2'}
    @{name='Настроения';keys=@('mood-0','mood-1');seconds=0;interval=60;pin=$null}
)}
$state.displayKey='mood-2'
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
                { $_ -in 'GET /webp_enc.js','GET /webp_enc.wasm' } {
                    $response.ContentType = if ($request.Url.AbsolutePath.EndsWith('.wasm')) { 'application/wasm' } else { 'application/javascript' }
                    $path = Join-Path "$PSScriptRoot/../firmware/.pio/generated" $request.Url.AbsolutePath.TrimStart('/')
                    if (Test-Path -LiteralPath $path) { $body=[IO.File]::ReadAllBytes($path) }
                    else { $response.StatusCode=404; $body=[byte[]]@() }
                }
                { $_ -in 'GET /feeds.js','GET /media-editor.js','GET /settings.js' } {
                    $response.ContentType = 'application/javascript; charset=utf-8'
                    $body = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot $request.Url.AbsolutePath.TrimStart('/')))
                }
                { $_ -in 'GET /api/feeds','PUT /api/feeds' } {
                    if ($request.HttpMethod -eq 'PUT') {
                        $reader = [IO.StreamReader]::new($request.InputStream, [Text.Encoding]::UTF8)
                        try { $data = $reader.ReadToEnd() | ConvertFrom-Json -AsHashtable }
                        finally { $reader.Dispose() }
                        if ($data.revision -ne $book.revision) { $response.StatusCode=409 }
                        else {
                            $book=@{revision=($book.revision+1);active=$data.active;feeds=$data.feeds}
                            $lane=$book.feeds[$book.active]
                            $state.feedRevision=$book.revision
                            if ($data.show) { $state.displayKey=$data.show }
                            elseif ($data.restart -or $book.active -ne $state.activeFeed -or $state.displayKey -notin $lane['keys']) {
                                $state.displayKey=$lane.pin ?? $lane['keys'][0]
                            }
                            $state.activeFeed=$book.active
                            $lastAction=[datetime]::UtcNow
                        }
                    }
                    $body=[Text.Encoding]::UTF8.GetBytes(($book | ConvertTo-Json -Depth 8 -Compress))
                }
                'GET /mpeg-encoder.js' {
                    $response.ContentType = 'application/javascript; charset=utf-8'
                    $body = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'mpeg-encoder.js'))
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
                'GET /api/device-cards' {
                    $files = @($deviceFiles.Values) + @(Get-ChildItem (Join-Path $PSScriptRoot 'media') -File | ForEach-Object { @{path='/media/'+$_.Name;bytes=$_.Length} })
                    $body = [Text.Encoding]::UTF8.GetBytes((@{cards=@();files=$files} | ConvertTo-Json -Depth 4 -Compress))
                }
                { $_ -in 'GET /api/names','PUT /api/names' } {
                    if ($request.HttpMethod -eq 'PUT') {
                        $reader = [IO.StreamReader]::new($request.InputStream, [Text.Encoding]::UTF8)
                        try { $data = $reader.ReadToEnd() | ConvertFrom-Json } finally { $reader.Dispose() }
                        $names[$data.key] = $data.name
                    }
                    $body = [Text.Encoding]::UTF8.GetBytes(($names | ConvertTo-Json -Compress))
                }
                'PUT /api/developer' {
                    $reader = [IO.StreamReader]::new($request.InputStream, [Text.Encoding]::UTF8)
                    try { $value = ($reader.ReadToEnd() | ConvertFrom-Json -ErrorAction Stop).enabled }
                    finally { $reader.Dispose() }
                    if ($value -isnot [bool]) { throw 'Invalid developer mode.' }
                    $state.developerMode = $value
                    $body = [Text.Encoding]::UTF8.GetBytes(($state | ConvertTo-Json -Compress))
                }
                'GET /api/ota' {
                    $body = [Text.Encoding]::UTF8.GetBytes('{"build":64,"board":"lilygo-t-display-s3-library-v1","maxSize":2097152,"url":"https://raw.githubusercontent.com/hasky4422/digital-hairclip/main/ota/manifest.json","defaultUrl":"https://raw.githubusercontent.com/hasky4422/digital-hairclip/main/ota/manifest.json"}')
                }
                'POST /api/ota' {
                    $request.InputStream.CopyTo([IO.Stream]::Null)
                    $body = [Text.Encoding]::UTF8.GetBytes('{"restarting":false}')
                }
                'GET /api/state' {
                    $state.remainingMs = [Math]::Max(0,300000 - [int]([datetime]::UtcNow - $lastAction).TotalMilliseconds)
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
                    $media = @{id='0123456789abcdef0123456789abcdef';bytes=$request.ContentLength64;kind='image'}
                    $result = @{media=$media.id}
                    $draft = $null
                    if ($request.Headers['X-HairClip-Media'] -eq 'preview') {
                        $result.token = [guid]::NewGuid().ToString('N')
                        $draft = @{token=$result.token;file=$media}
                    } else { $deviceFiles[$media.id] = $media }
                    $response.StatusCode = 201
                    $body = [Text.Encoding]::UTF8.GetBytes(($result | ConvertTo-Json -Compress))
                }
                { $_ -in 'PUT /api/show','DELETE /api/show' } {
                    $reader = [IO.StreamReader]::new($request.InputStream, [Text.Encoding]::UTF8)
                    try { $data = $reader.ReadToEnd() | ConvertFrom-Json -ErrorAction Stop }
                    finally { $reader.Dispose() }
                    $result = @{ok=$true}
                    if ($request.HttpMethod -eq 'DELETE') {
                        if ($data.token -eq $draft.token) { $draft=$null }
                    } elseif ($data.promote) {
                        if ($data.promote -eq $draft.token) {
                            $deviceFiles[$draft.file.id]=$draft.file
                            $result.media=$draft.file.id
                            $draft=$null
                        } else {
                            $response.StatusCode=409
                            $result=@{error='preview_expired'}
                        }
                    } else {
                        $draft=$null
                        $state.displayKey=$data.key
                        $result.key=$data.key
                    }
                    $body = [Text.Encoding]::UTF8.GetBytes(($result | ConvertTo-Json -Compress))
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
                    $state.displayMedia = $data.media
                    $state.displayName = $data.studio.name
                    $state.displayPreset = $data.preset
                    $body = [Text.Encoding]::UTF8.GetBytes(($state | ConvertTo-Json -Compress))
                }
                'POST /api/session/end' {
                    $response.StatusCode = 204
                    $body = [byte[]]@()
                }
                'POST /api/session/activity' {
                    $lastAction = [datetime]::UtcNow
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
                        } elseif ($request.HttpMethod -eq 'DELETE') {
                            $linked = @($book.feeds | Where-Object { $_['keys'] -contains $key })
                            if ($linked.Count -and (!$data.removeFromFeeds -or $data.feedRevision -ne $book.revision)) {
                                $response.StatusCode = 409
                            } else {
                                foreach ($lane in $linked) {
                                    $lane['keys'] = @($lane['keys'] | Where-Object { $_ -ne $key })
                                    if ($lane.pin -eq $key) { $lane.pin = $null }
                                }
                                if ($linked.Count) {
                                    $book.revision++
                                    $state.feedRevision = $book.revision
                                    $active = $book.feeds[$book.active]
                                    if ($state.displayKey -eq $key) {
                                        $state.displayKey = if ($active.pin) { $active.pin } else { $active['keys'][0] }
                                    }
                                }
                                $library.Remove($key)
                            }
                        }
                        else {
                            $sameMedia = $library.Values | Where-Object {
                                ($data.card.media -and $_.media -eq $data.card.media) -or
                                ($data.card.preset -and $_.preset -eq $data.card.preset)
                            } | Select-Object -First 1
                            if ($library.Contains($key) -or !$sameMedia) {
                                $data.card.libraryKey = $key
                                $data.card.revision = [guid]::NewGuid().ToString()
                                $library[$key] = $data.card
                            }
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
