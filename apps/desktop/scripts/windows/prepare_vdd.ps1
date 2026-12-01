[CmdletBinding()]
param(
    [string]$DriverZip,
    [string]$NefconZip
)

$ErrorActionPreference = 'Stop'
$driverUrl = 'https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/download/25.7.23/VirtualDisplayDriver-x86.Driver.Only.zip'
$nefconUrl = 'https://github.com/nefarius/nefcon/releases/download/v1.14.0/nefcon_v1.14.0.zip'
$driverSha256 = 'e24210692b442b39af763536330ce78b423f19342b7a7792c26de3944e418b3a'
$nefconSha256 = 'a15557da24a9efca203158de3b43b0eaf982db231f0194031f1ed428bc13e669'
$resources = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..\resources\windows')).Path
$target = (Resolve-Path -LiteralPath (Join-Path $resources 'vdd')).Path

$work = Join-Path $env:TEMP ("vdd-prepare-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work -Force | Out-Null

function Get-Archive([string]$localPath, [string]$url, [string]$name) {
    $destination = Join-Path $work $name
    if ($localPath) {
        if (!(Test-Path -LiteralPath $localPath -PathType Leaf)) {
            throw "Missing $localPath"
        }
        Copy-Item -LiteralPath $localPath -Destination $destination
    } else {
        Write-Host "Downloading $url"
        Invoke-WebRequest -Uri $url -OutFile $destination -UseBasicParsing `
            -MaximumRetryCount 3 -RetryIntervalSec 2
    }
    return $destination
}

try {
    $driverArchive = Get-Archive $DriverZip $driverUrl 'driver.zip'
    $nefconArchive = Get-Archive $NefconZip $nefconUrl 'nefcon.zip'
    foreach ($archive in @(@{Path = $driverArchive; Hash = $driverSha256},
                            @{Path = $nefconArchive; Hash = $nefconSha256})) {
        $actual = (Get-FileHash -LiteralPath $archive.Path -Algorithm SHA256).Hash
        if ($actual -ne $archive.Hash) {
            throw "Hash mismatch for $($archive.Path): got $actual, expected $($archive.Hash)"
        }
    }

    $driverStage = Join-Path $work 'driver-stage'
    $nefconStage = Join-Path $work 'nefcon-stage'
    Expand-Archive -LiteralPath $driverArchive -DestinationPath $driverStage -Force
    Expand-Archive -LiteralPath $nefconArchive -DestinationPath $nefconStage -Force

    $inf = Get-ChildItem -LiteralPath $driverStage -Recurse -Filter 'MttVDD.inf' -File |
        Select-Object -First 1
    if (!$inf) { throw 'MttVDD.inf was not found in the driver archive' }
    # The nefcon archive ships arm64, x64 and x86 builds side by side, and a
    # wrong pick only fails at install time on the user's machine as
    # "not a valid application for this OS platform". Pin the architecture here.
    function Get-PeMachine([string]$path) {
        $stream = [IO.File]::OpenRead($path)
        try {
            $reader = New-Object IO.BinaryReader($stream)
            $stream.Position = 0x3C
            $peOffset = $reader.ReadInt32()
            $stream.Position = $peOffset + 4
            switch ($reader.ReadUInt16()) {
                0x8664 { 'x64' }
                0x14C { 'x86' }
                0xAA64 { 'ARM64' }
                default { 'unknown' }
            }
        } finally {
            $stream.Dispose()
        }
    }
    $nefconCandidates = Get-ChildItem -LiteralPath $nefconStage -Recurse -Filter 'nefconw.exe' -File
    $nefcon = $nefconCandidates |
        Where-Object { (Get-PeMachine $_.FullName) -eq 'x64' } |
        Select-Object -First 1
    if (!$nefcon) { throw 'no x64 nefconw.exe in the nefcon archive' }
    $infMachine = Get-PeMachine (Get-ChildItem -LiteralPath $driverStage -Recurse -Filter 'MttVDD.dll' -File |
        Select-Object -First 1).FullName
    if ($infMachine -ne 'x64') { throw "driver MttVDD.dll is $infMachine, expected x64" }

    # Refresh only generated payloads. The two license texts and scripts are tracked.
    foreach ($generated in @('driver', 'nefcon')) {
        $path = Join-Path $target $generated
        if (Test-Path -LiteralPath $path) {
            $entry = Get-Item -LiteralPath $path -Force
            if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Refusing to remove a linked directory: $path"
            }
            if ($entry.FullName -ne [IO.Path]::Combine($target, $generated)) {
                throw "Unexpected VDD payload path: $($entry.FullName)"
            }
            Remove-Item -LiteralPath $entry.FullName -Recurse -Force
        }
    }

    $driverTarget = Join-Path $target 'driver'
    New-Item -ItemType Directory -Path $driverTarget -Force | Out-Null
    Copy-Item -Path (Join-Path $inf.DirectoryName '*') -Destination $driverTarget -Recurse -Force

    $nefconTarget = Join-Path $target 'nefcon'
    New-Item -ItemType Directory -Path $nefconTarget -Force | Out-Null
    Copy-Item -LiteralPath $nefcon.FullName -Destination $nefconTarget -Force
    $nefconc = Join-Path $nefcon.DirectoryName 'nefconc.exe'
    if (Test-Path -LiteralPath $nefconc -PathType Leaf) {
        Copy-Item -LiteralPath $nefconc -Destination $nefconTarget -Force
    }

    Write-Host "Prepared the pinned VDD and NefCon packages in $target"
} finally {
    if (Test-Path -LiteralPath $work) {
        $resolvedWork = (Resolve-Path -LiteralPath $work).Path
        $resolvedTemp = (Resolve-Path -LiteralPath $env:TEMP).Path
        if ([IO.Path]::GetDirectoryName($resolvedWork) -eq $resolvedTemp -and
            (Split-Path -Leaf $resolvedWork) -match '^vdd-prepare-[0-9a-f]{32}$') {
            Remove-Item -LiteralPath $resolvedWork -Recurse -Force
        }
    }
}
