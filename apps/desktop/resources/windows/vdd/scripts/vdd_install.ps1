<#
    Installs the bundled Virtual Display Driver as a software device node and
    leaves the device disabled until the host needs a monitor.

    The installer runs this through nsExec, which does not always inherit a
    usable PATH or PSModulePath: `pnputil` and `Remove-PnpDevice` were reported
    as unknown commands on a real machine. Every external tool is therefore
    addressed by absolute path, devices are enumerated from the registry, and
    exit codes come from Start-Process instead of $LASTEXITCODE.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$AppDir,
    [string]$SettingsPath = 'C:\VirtualDisplayDriver\vdd_settings.xml',
    [switch]$CreateMonitor
)

$ErrorActionPreference = 'Stop'

# A 32-bit process sees System32 as SysWOW64, where pnputil does not exist.
$native = if ([Environment]::Is64BitProcess) {
    Join-Path $env:SystemRoot 'System32'
} else {
    Join-Path $env:SystemRoot 'Sysnative'
}
if (!(Test-Path -LiteralPath $native)) { $native = Join-Path $env:SystemRoot 'System32' }
$env:PATH = "$native;$(Join-Path $env:SystemRoot 'System32');$env:SystemRoot;$env:PATH"
$pnputil = Join-Path $native 'pnputil.exe'
$displayClassGuid = '{4D36E968-E325-11CE-BFC1-08002BE10318}'
$hardwareId = 'Root\MttVDD'

$logDirectory = Join-Path $env:ProgramData 'NextDesk'
try {
    New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null
    Start-Transcript -Path (Join-Path $logDirectory 'vdd-install.log') -Force | Out-Null
} catch {
    Write-Warning "Transcript unavailable: $($_.Exception.Message)"
}

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$driver = Join-Path $root 'driver'
$inf = Join-Path $driver 'MttVDD.inf'
$nefcon = Join-Path $root 'nefcon\nefconw.exe'
if (!(Test-Path -LiteralPath $inf -PathType Leaf)) {
    Write-Error "Missing $inf"
    exit 2
}
Write-Host "Package: $root"

# Root-enumerated display devices live under this key; reading it needs neither
# the PnpDevice module nor PATH.
function Get-VddInstanceIds {
    $result = @()
    $parent = 'HKLM:\SYSTEM\CurrentControlSet\Enum\ROOT\DISPLAY'
    if (!(Test-Path -LiteralPath $parent)) { return $result }
    foreach ($key in Get-ChildItem -LiteralPath $parent -ErrorAction SilentlyContinue) {
        $properties = Get-ItemProperty -LiteralPath $key.PSPath -ErrorAction SilentlyContinue
        $ids = @($properties.HardwareID)
        foreach ($id in $ids) {
            if ("$id" -eq $hardwareId) {
                $result += "ROOT\DISPLAY\$($key.PSChildName)"
                break
            }
        }
    }
    return $result
}

function Invoke-Tool([string]$exe, [string[]]$arguments, [string]$label) {
    if (!(Test-Path -LiteralPath $exe -PathType Leaf)) {
        Write-Host "$label skipped, missing $exe"
        return 2
    }
    Write-Host "$label"
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $stdout = [IO.Path]::GetTempFileName()
        $stderr = [IO.Path]::GetTempFileName()
        $quoted = ($arguments | ForEach-Object {
            if ($_ -match '\s') { '"' + $_ + '"' } else { $_ }
        }) -join ' '
        $process = Start-Process -FilePath $exe -ArgumentList $quoted `
            -Wait -PassThru -NoNewWindow -RedirectStandardOutput $stdout `
            -RedirectStandardError $stderr
        $code = $process.ExitCode
        foreach ($file in @($stdout, $stderr)) {
            if (Test-Path -LiteralPath $file) {
                Get-Content -LiteralPath $file -ErrorAction SilentlyContinue |
                    Where-Object { $_ -ne '' } | ForEach-Object { Write-Host "  $_" }
                Remove-Item -LiteralPath $file -Force -ErrorAction SilentlyContinue
            }
        }
    } catch {
        Write-Host "  launch failed: $($_.Exception.Message)"
        $code = 1
    } finally {
        $ErrorActionPreference = $previous
    }
    Write-Host "  exit=$code"
    return $code
}

# The catalog certificate has to be trusted before the node can start. When the
# driver is re-signed with our own certificate this becomes a no-op.
function Approve-Catalog([string]$catalog) {
    if (!(Test-Path -LiteralPath $catalog -PathType Leaf)) { return }
    try {
        $collection = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2Collection
        $collection.Import([IO.File]::ReadAllBytes($catalog))
        if ($collection.Count -eq 0) { return }
        $store = New-Object System.Security.Cryptography.X509Certificates.X509Store('TrustedPublisher', 'LocalMachine')
        $store.Open('ReadWrite')
        try {
            foreach ($certificate in $collection) { $store.Add($certificate) }
        } finally {
            $store.Close()
        }
        Write-Host "Catalog trusted ($($collection.Count) certificate(s))"
    } catch {
        Write-Warning "Catalog trust step skipped: $($_.Exception.Message)"
    }
}

function Set-MonitorCount([string]$path, [int]$count) {
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { return }
    $text = Get-Content -LiteralPath $path -Raw
    $patched = [regex]::new('<count>\s*\d+\s*</count>').Replace($text, "<count>$count</count>", 1)
    if ($patched -ne $text) {
        Set-Content -LiteralPath $path -Value $patched -Encoding utf8 -NoNewline
    }
}

# A node with no Driver subkey is enumerated but unbound, which is what Device
# Manager shows as "unknown device". pnputil /install binds the staged package.
function Test-VddBound([string]$instance) {
    $child = ($instance -split '\\')[-1]
    return Test-Path -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Enum\$instance\Driver"
}

function Repair-VddBinding([string]$path) {
    [void](Invoke-Tool $pnputil @('/add-driver', $path, '/install') 'pnputil add-driver /install')
    [void](Invoke-Tool $pnputil @('/scan-devices') 'pnputil scan-devices')
}

# Device Manager prefers the node's FriendlyName over the INF description, which
# is the only place a ROOT-enumerated device can be renamed without re-signing
# the driver. Windows' own display settings still show the EDID monitor name.
function Set-DeviceFriendlyName([string]$instance, [string]$name) {
    $key = "HKLM:\SYSTEM\CurrentControlSet\Enum\$instance"
    if (!(Test-Path -LiteralPath $key)) { return }
    $current = (Get-ItemProperty -LiteralPath $key -Name FriendlyName -ErrorAction SilentlyContinue).FriendlyName
    if ($current -eq $name) { return }
    New-ItemProperty -LiteralPath $key -Name FriendlyName -Value $name `
        -PropertyType String -Force | Out-Null
    Write-Host "Friendly name set to '$name' for $instance"
}

$instances = @(Get-VddInstanceIds)
if ($instances.Count -eq 0) {
    Approve-Catalog (Join-Path $driver 'MttVDD.cat')
    # nefcon's devcon-compatible verb creates the ROOT node *and* installs the
    # driver on it. Doing it in two steps left an unbound node behind.
    $code = Invoke-Tool $nefcon @('install', $inf, $hardwareId) 'nefcon install (create + bind)'
    if ($code -ne 0) {
        Write-Host 'Falling back to staged install + node creation'
        [void](Invoke-Tool $nefcon @('--install-driver', '--inf-path', $inf) 'nefcon install-driver')
        [void](Invoke-Tool $nefcon @('--create-device-node',
            '--hardware-id', $hardwareId,
            '--class-name', 'Display',
            '--class-guid', $displayClassGuid) 'nefcon create-device-node')
        Repair-VddBinding $inf
    }
    for ($attempt = 0; $attempt -lt 30; $attempt++) {
        if (@(Get-VddInstanceIds).Count -gt 0) { break }
        Start-Sleep -Milliseconds 500
    }
    $instances = @(Get-VddInstanceIds)
    if ($instances.Count -eq 0) {
        Write-Error 'The virtual display device node did not appear'
        exit 3
    }
    Write-Host "Device node ready: $($instances -join ', ')"
} else {
    Write-Host "Device node already present: $($instances -join ', ')"
}

# Bind the driver when the node exists without one (the "unknown device" case).
foreach ($instance in @(Get-VddInstanceIds)) {
    if (!(Test-VddBound $instance)) {
        Write-Host "Device $instance has no driver bound; installing it"
        Repair-VddBinding $inf
        break
    }
}
foreach ($instance in @(Get-VddInstanceIds)) {
    if (Test-VddBound $instance) { continue }
    Write-Warning "Device $instance is still unbound after installing $inf"
}

# Zero monitors until the host actually runs headless: installing must not change
# the display layout of a machine with a real screen.
$directory = [IO.Path]::GetDirectoryName($SettingsPath)
if ($directory -and !(Test-Path -LiteralPath $directory)) {
    [void][IO.Directory]::CreateDirectory($directory)
}
if (!(Test-Path -LiteralPath $SettingsPath)) {
    $shipped = Join-Path $driver 'vdd_settings.xml'
    if (Test-Path -LiteralPath $shipped -PathType Leaf) {
        Copy-Item -LiteralPath $shipped -Destination $SettingsPath -Force
    }
}

$desiredCount = if ($CreateMonitor) { 1 } else { 0 }
Set-MonitorCount $SettingsPath $desiredCount
Set-MonitorCount (Join-Path $driver 'vdd_settings.xml') $desiredCount

# The driver can expose a monitor even with count=0. Leave its PnP node
# disabled so a normal installation does not extend the local desktop.
foreach ($instance in $instances) {
    Set-DeviceFriendlyName $instance 'NextDesk Virtual Display'
    $properties = Get-ItemProperty -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Enum\$instance"
    if (($properties.ConfigFlags -band 1) -eq 0) {
        $code = Invoke-Tool $pnputil @('/disable-device', $instance) 'pnputil disable-device'
        if ($code -ne 0) { throw "Could not disable virtual display device $instance (exit $code)" }
    }
    if ($CreateMonitor) {
        $code = Invoke-Tool $pnputil @('/enable-device', $instance) 'pnputil enable-device'
        if ($code -ne 0) { throw "Could not enable virtual display device $instance (exit $code)" }
    }
}

New-Item -Path 'HKLM:\SOFTWARE\NextDesk' -Force | Out-Null
New-ItemProperty -Path 'HKLM:\SOFTWARE\NextDesk' -Name 'VddDriverInstalled' `
    -Value 1 -PropertyType DWord -Force | Out-Null
New-ItemProperty -Path 'HKLM:\SOFTWARE\NextDesk' -Name 'VddSettingsPath' `
    -Value $SettingsPath -PropertyType String -Force | Out-Null

Write-Host "Virtual display driver ready (monitors=$desiredCount)"
try { Stop-Transcript | Out-Null } catch { }
exit 0
