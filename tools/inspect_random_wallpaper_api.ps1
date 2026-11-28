param(
    [string]$Url = "https://api.bimg.cc/random?w=1920&h=1080&mkt=zh-CN"
)

$client = New-Object System.Net.WebClient
$client.Headers["User-Agent"] = "WallpaperController/1.1"

for ($index = 1; $index -le 2; $index++) {
    [byte[]]$bytes = $client.DownloadData($Url)
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $hash = ([BitConverter]::ToString([byte[]]$sha.ComputeHash($bytes))).Replace("-", "")
    [pscustomobject]@{
        Request = $index
        ContentType = $client.ResponseHeaders["Content-Type"]
        Bytes = $bytes.Length
        Signature = ($bytes[0..7] | ForEach-Object { $_.ToString("X2") }) -join " "
        SHA256 = $hash.Substring(0, 16)
    }
}

$client.Dispose()
