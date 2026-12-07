param(
    [string]$Text = "",
    [string]$Shot = "",
    [int]$DelayMs = 60,
    [switch]$Enter
)

$ErrorActionPreference = "Stop"

$client = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 4444)
$stream = $client.GetStream()
$writer = New-Object System.IO.StreamWriter($stream)
$writer.AutoFlush = $true

function Send-Key([string]$key) {
    $script:writer.WriteLine("sendkey $key")
    Start-Sleep -Milliseconds $script:DelayMs
}

function Type-Text([string]$text) {
    foreach ($ch in $text.ToCharArray()) {
        switch ($ch) {
            ' '  { Send-Key 'spc'; continue }
            '.'  { Send-Key 'dot'; continue }
            '-'  { Send-Key 'minus'; continue }
            '/'  { Send-Key 'slash'; continue }
            '_'  { Send-Key 'shift-minus'; continue }
            default {
                if ([char]::IsUpper($ch)) {
                    Send-Key ("shift-" + $ch.ToString().ToLower())
                } else {
                    Send-Key $ch.ToString()
                }
            }
        }
    }
}

foreach ($part in ($Text -split ';')) {
    Type-Text $part
    Send-Key 'ret'
    Start-Sleep -Milliseconds 250
}
if ($Enter) {
    Send-Key 'ret'
}

Start-Sleep -Milliseconds 2500
if ($Shot) {
    $writer.WriteLine("screendump $Shot")
    Start-Sleep -Milliseconds 800
}
$client.Close()
