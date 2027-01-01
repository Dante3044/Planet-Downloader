# Downloads yt-dlp, ffmpeg and Deno (needed by yt-dlp for YouTube) into <Destination>\tools.
param([string]$Destination = (Join-Path $PSScriptRoot '..'))
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$tools = Join-Path $Destination 'tools'
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("pd-tools-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force $tools, $tmp | Out-Null
try {
  $base = 'https://github.com/yt-dlp/yt-dlp/releases/latest/download'
  Invoke-WebRequest "$base/yt-dlp.exe" -OutFile "$tools/yt-dlp.exe"
  Invoke-WebRequest "$base/SHA2-256SUMS" -OutFile "$tmp/sums.txt"
  $expected = ((Get-Content "$tmp/sums.txt" | Where-Object { $_ -match '\syt-dlp\.exe$' }) -split '\s+')[0]
  if ((Get-FileHash "$tools/yt-dlp.exe" -Algorithm SHA256).Hash -ne $expected) { throw 'yt-dlp checksum mismatch' }

  Invoke-WebRequest 'https://github.com/yt-dlp/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl.zip' -OutFile "$tmp/ffmpeg.zip"
  Expand-Archive "$tmp/ffmpeg.zip" "$tmp/ffmpeg"
  Get-ChildItem "$tmp/ffmpeg" -Recurse -Include ffmpeg.exe, ffprobe.exe | Copy-Item -Destination $tools

  Invoke-WebRequest 'https://github.com/denoland/deno/releases/latest/download/deno-x86_64-pc-windows-msvc.zip' -OutFile "$tmp/deno.zip"
  Expand-Archive "$tmp/deno.zip" $tools -Force
} finally {
  Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "Tools ready in $tools"
