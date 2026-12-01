# Virtual Display Driver package (vendored at build time)

Run `pwsh -File apps/desktop/scripts/windows/prepare_vdd.ps1` from the
repository root before building the Windows desktop target. It verifies both
upstream archives against pinned SHA-256 digests before extracting their x64
payloads. The licenses and installation scripts are tracked in this directory.

Expected layout after preparation:

```
vdd/
  driver/
    MttVDD.inf
    MttVDD.cat
    MttVDD.dll
    <edid / mode files from the upstream release>
  nefcon/
    nefconw.exe
  LICENSE-VDD-MIT.txt
  LICENSE-NefCon-MIT.txt
  scripts/
    vdd_install.ps1
    vdd_uninstall.ps1
```

## Why this driver

The legacy Amyuni usbmmidd_v2 driver is a user-mode (WUDF) indirect display. Its
frames travel back through DWM and Desktop Duplication into system memory, which
caps the capture path at roughly 16 fps on a 1920x1080 desktop. The Virtual
Display Driver is an IddCx indirect display: it also exposes a hardware cursor
and arbitrary refresh rates, so a controller can request 120 Hz.

## License

The driver is MIT licensed (`LICENSE-VDD-MIT.txt`), which is compatible with
this project's GPL-3.0-only license. The driver is shipped as a separate,
independently signed package and is driven over a documented settings file and
PnP device node; no driver source is linked into the application.

Upstream: https://github.com/VirtualDrivers/Virtual-Display-Driver

## Install / uninstall

Both scripts are idempotent and are invoked by the NSIS installer:

* `vdd_install.ps1 -AppDir <installdir>` trusts the catalog signer when needed,
  installs the device node in a disabled state and saves a monitor count of
  zero. NextDesk enables this node when a remote session requires a virtual
  display and disables it when the session releases the display.
* `vdd_uninstall.ps1 -AppDir <installdir> -RemoveLegacyUsbmmidd` removes the
  device and its driver package, then removes the older usbmmidd driver this
  product used to install.
