<#
    Removes the Virtual Display Driver device node and its driver package, then
    removes the older usbmmidd driver this product used to install.

    Like the install script, this avoids PATH lookups and the PnpDevice module:
    the installer's child process was observed without them, which turned
    `Remove-PnpDevice` and `pnputil` into "unknown command" errors.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$AppDir,
    [switch]$RemoveLegacyUsbmmidd
)

$ErrorActionPreference = 'Continue'
$script:failed = $false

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
    Start-Transcript -Path (Join-Path $logDirectory 'vdd-uninstall.log') -Force | Out-Null
} catch {
    Write-Warning "Transcript unavailable: $($_.Exception.Message)"
}

function Write-Step([string]$message) { Write-Host $message }

function Invoke-Tool([string]$exe, [string[]]$arguments, [string]$label) {
    if (!(Test-Path -LiteralPath $exe -PathType Leaf)) {
        Write-Step "$label skipped, missing $exe"
        return 2
    }
    Write-Step $label
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $quoted = ($arguments | ForEach-Object {
            if ($_ -match '\s') { '"' + $_ + '"' } else { $_ }
        }) -join ' '
        $process = Start-Process -FilePath $exe -ArgumentList $quoted `
            -Wait -PassThru -NoNewWindow
        $code = $process.ExitCode
    } catch {
        Write-Step "  launch failed: $($_.Exception.Message)"
        $code = 1
    } finally {
        $ErrorActionPreference = $previous
    }
    Write-Step "  exit=$code"
    return $code
}

function Get-InstanceIds([string]$wanted) {
    $result = @()
    $parent = 'HKLM:\SYSTEM\CurrentControlSet\Enum\ROOT\DISPLAY'
    if (!(Test-Path -LiteralPath $parent)) { return $result }
    foreach ($key in Get-ChildItem -LiteralPath $parent -ErrorAction SilentlyContinue) {
        $properties = Get-ItemProperty -LiteralPath $key.PSPath -ErrorAction SilentlyContinue
        foreach ($id in @($properties.HardwareID)) {
            if ("$id" -eq $wanted) {
                $result += "ROOT\DISPLAY\$($key.PSChildName)"
                break
            }
        }
    }
    return $result
}

function Remove-DeviceNodes([string]$wanted, [string]$nefcon) {
    foreach ($instance in @(Get-InstanceIds $wanted)) {
        Write-Step "Removing device node $instance"
        $code = Invoke-Tool $pnputil @('/remove-device', $instance) 'pnputil remove-device'
        if ($code -ne 0 -and $nefcon) {
            [void](Invoke-Tool $nefcon @('--remove-device-node', '--hardware-id', $wanted,
                '--class-guid', $displayClassGuid) 'nefcon remove-device-node')
        }
    }
}

# Locale-independent: pnputil prints the published INF name for every package.
function Remove-DriverPackages([string[]]$infPatterns) {
    if (!(Test-Path -LiteralPath $pnputil -PathType Leaf)) { return }
    $published = @()
    $output = & $pnputil /enum-drivers 2>&1
    $current = $null
    foreach ($line in $output) {
        $text = "$line"
        if ($text -match 'Published Name\s*:\s*(\S+)' -or $text -match '发布的名称\s*:\s*(\S+)') {
            $current = $Matches[1]
        } elseif ($text -match 'Original Name\s*:\s*(\S+)' -or $text -match '原始名称\s*:\s*(\S+)') {
            $original = $Matches[1]
            foreach ($pattern in $infPatterns) {
                if ($original -match $pattern -and $current) {
                    $published += "$current"
                    break
                }
            }
        }
    }
    foreach ($package in ($published | Select-Object -Unique)) {
        Write-Step "Deleting driver package $package"
        $code = Invoke-Tool $pnputil @('/delete-driver', $package, '/uninstall', '/force') 'pnputil delete-driver'
        if ($code -ne 0) { $script:failed = $true }
    }
}

$nefcon = Join-Path $AppDir 'vdd\nefcon\nefconw.exe'
$inf = Join-Path $AppDir 'vdd\driver\MttVDD.inf'

Remove-DeviceNodes $hardwareId $nefcon
Remove-DriverPackages @('mttvdd\.inf')

if ($RemoveLegacyUsbmmidd) {
    Write-Step 'Removing the legacy usbmmidd virtual display driver'
    $legacyInstaller = Join-Path $AppDir 'usbmmidd_v2\deviceinstaller64.exe'
    if (Test-Path -LiteralPath $legacyInstaller -PathType Leaf) {
        for ($attempt = 0; $attempt -lt 4; $attempt++) {
            & $legacyInstaller enableidd 0 | Out-Null
            if ($LASTEXITCODE -ne 0) { break }
        }
        & $legacyInstaller stop usbmmidd | Out-Null
        & $legacyInstaller remove usbmmidd | Out-Null
    }
    Remove-DeviceNodes 'usbmmidd' $null
    Remove-DriverPackages @('usbmmidd\.inf')
}

$settingsPath = 'C:\VirtualDisplayDriver\vdd_settings.xml'
if (Test-Path -LiteralPath $settingsPath) {
    Remove-Item -LiteralPath $settingsPath -Force -ErrorAction SilentlyContinue
}
$settingsDirectory = Split-Path -Parent $settingsPath
if ((Test-Path -LiteralPath $settingsDirectory) -and
    -not (Get-ChildItem -LiteralPath $settingsDirectory -Force -ErrorAction SilentlyContinue)) {
    Remove-Item -LiteralPath $settingsDirectory -Force -ErrorAction SilentlyContinue
}

foreach ($name in @('VddDriverInstalled', 'VddSettingsPath', 'UsbmmiddDriverInstalled')) {
    Remove-ItemProperty -Path 'HKLM:\SOFTWARE\NextDesk' -Name $name -ErrorAction SilentlyContinue
}

if ($script:failed) {
    Write-Warning 'Some display driver components could not be removed automatically.'
}
try { Stop-Transcript | Out-Null } catch { }
exit 0
