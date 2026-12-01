[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$OutputZip
)

$ErrorActionPreference = 'Stop'
$project = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..\..\..')).Path
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputZip)
[void][System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($output))

$files = [ordered]@{
    'NextDesk.exe' = Join-Path $build 'nextdesk.exe'
    'nextdesk_service.exe' = Join-Path $build 'nextdesk_service.exe'
    'nextdesk_session_helper.exe' = Join-Path $build 'nextdesk_session_helper.exe'
    'nextdesk_privacy_cursor_helper.exe' = Join-Path $build 'nextdesk_privacy_cursor_helper.exe'
    'nextdesk_privacy_window.dll' = Join-Path $build 'nextdesk_privacy_window.dll'
    'slint_cpp.dll' = Join-Path $build 'slint_cpp.dll'
    'NEXTDESK-NOTICE.txt' = Join-Path $project 'NEXTDESK-NOTICE.txt'
    'LICENSE-GPL-3.0.txt' = Join-Path $project 'LICENSE'
    'MiniRTC-THIRD-PARTY-NOTICES.md' = Join-Path $project 'deps\submodules\minirtc\THIRD_PARTY_NOTICES.md'
    'LICENSE-MiniRTC-LGPL-3.0.txt' = Join-Path $project 'deps\submodules\minirtc\LICENSE'
}
$driver = Join-Path $build 'vdd'
if (!(Test-Path -LiteralPath (Join-Path $driver 'driver\MttVDD.inf') -PathType Leaf)) {
    throw "Missing bundled virtual display driver in $driver"
}
foreach ($library in Get-ChildItem -LiteralPath $build -Filter '*.dll' -File) {
    $files[$library.Name] = $library.FullName
}
foreach ($file in Get-ChildItem -LiteralPath $driver -Recurse -File | Where-Object Name -ne '.prepared') {
    $files[[IO.Path]::GetRelativePath($build, $file.FullName).Replace('\', '/')] = $file.FullName
}
foreach ($source in $files.Values) {
    if (!(Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Missing portable package file $source"
    }
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
$tempZip = "$output.$([guid]::NewGuid().ToString('N')).tmp"
try {
    $zip = [IO.Compression.ZipFile]::Open($tempZip, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($item in $files.GetEnumerator()) {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip, $item.Value, $item.Key, [IO.Compression.CompressionLevel]::Optimal)
        }
    } finally {
        $zip.Dispose()
    }
    [IO.File]::Move($tempZip, $output, $true)
} finally {
    if (Test-Path -LiteralPath $tempZip) { Remove-Item -LiteralPath $tempZip }
}
Write-Output $output
