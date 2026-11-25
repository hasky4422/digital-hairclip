param([int]$Port = 8765)
$listener = [System.Net.HttpListener]::new()
$listener.Prefixes.Add("http://localhost:${Port}/")
$html = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'index.html'))
$state = @{ statusText = 'Привет!'; mode = 'normal' }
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
                'GET /api/state' {
                    $body = [Text.Encoding]::UTF8.GetBytes(($state | ConvertTo-Json -Compress))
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
                'PUT /api/statuses' {
                    $reader = [IO.StreamReader]::new($request.InputStream, [Text.Encoding]::UTF8)
                    try { $body = [Text.Encoding]::UTF8.GetBytes($reader.ReadToEnd()) }
                    finally { $reader.Dispose() }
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
