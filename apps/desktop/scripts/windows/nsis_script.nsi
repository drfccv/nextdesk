; Set search path
!addincludedir "${__FILEDIR__}"

; Installer initial constants
!define PRODUCT_NAME "NextDesk"
!define PRODUCT_REG_KEY "NextDesk"
!define PRODUCT_VERSION "${VERSION}"
!define PRODUCT_VERSION_NUMERIC "${VERSION_NUMERIC}"
!define PRODUCT_PUBLISHER "NextDesk"
!define PRODUCT_WEB_SITE "https://www.crossdesk.cn/"
!define APP_NAME "NextDesk.exe"
!define APP_ICON_NAME "NextDesk.ico"
!define LEGACY_APP_NAME "CrossDesk.exe"
!define UNINSTALL_REG_KEY "NextDesk"
!define PRODUCT_SERVICE_NAME "NextDeskService"

; Installer icon path
!define MUI_ICON "${__FILEDIR__}\..\..\resources\windows\crossdesk.ico"

; Compression settings
SetCompressor /FINAL lzma

; Request admin privileges (needed to write HKLM)
RequestExecutionLevel admin

; ------ MUI Modern UI Definition ------
!include "MUI.nsh"
!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES

; Add run-after-install option
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Run ${PRODUCT_NAME}"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchApp

!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_RESERVEFILE_INSTALLOPTIONS
; ------ End of MUI Definition ------

; Include LogicLib for process handling
!include "LogicLib.nsh"
!include "FileFunc.nsh"
Var UpdateMode
Var PowerShellExe

Function .onInit
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/CROSSDESK_UPDATE" $1
    StrCpy $UpdateMode 0
    ${IfNot} ${Errors}
        StrCpy $UpdateMode 1
    ${EndIf}
FunctionEnd

Name "${PRODUCT_NAME} ${PRODUCT_VERSION}"
OutFile "nextdesk-win-x64-${PRODUCT_VERSION}.exe"
VIProductVersion "${PRODUCT_VERSION_NUMERIC}"
VIAddVersionKey /LANG=2052 "CompanyName" "${PRODUCT_PUBLISHER}"
VIAddVersionKey /LANG=2052 "FileDescription" "NextDesk Installer"
VIAddVersionKey /LANG=2052 "FileVersion" "${PRODUCT_VERSION}"
VIAddVersionKey /LANG=2052 "LegalCopyright" "Copyright (C) CrossDesk contributors"
VIAddVersionKey /LANG=2052 "OriginalFilename" "nextdesk-win-x64-${PRODUCT_VERSION}.exe"
VIAddVersionKey /LANG=2052 "ProductName" "${PRODUCT_NAME}"
VIAddVersionKey /LANG=2052 "ProductVersion" "${PRODUCT_VERSION}"
InstallDir "$PROGRAMFILES64\NextDesk"
InstallDirRegKey HKCU "Software\${PRODUCT_REG_KEY}" "InstallDir"
ShowInstDetails show

Section "MainSection"
    ; The updater has already coordinated shutdown. Never kill unrelated
    ; instances by name during an unattended upgrade.
    ${If} $UpdateMode = 1
        Goto installApp
    ${EndIf}
    ; Check if CrossDesk is running
    StrCpy $1 "${APP_NAME}"
    
    nsProcess::_FindProcess "$1"
    Pop $R0
    ${If} $R0 != 0
        StrCpy $1 "${LEGACY_APP_NAME}"
        nsProcess::_FindProcess "$1"
        Pop $R0
    ${EndIf}
    ${If} $R0 = 0  ;
        MessageBox MB_ICONQUESTION|MB_YESNO "NextDesk is running. Do you want to close it and continue the installation?" IDYES closeApp IDNO cancelInstall
    ${Else}
        Goto installApp
    ${EndIf}

closeApp:
    nsProcess::_KillProcess "$1"
    Pop $R0
    Sleep 500
    Goto installApp

cancelInstall:
    SetDetailsPrint both
    MessageBox MB_ICONEXCLAMATION|MB_OK "Installation has been aborted."
    Abort

installApp:
    Call StopInstalledService

    SetOutPath "$INSTDIR"
    ; The signed release determines file versions, not filesystem timestamps.
    SetOverwrite on

    ; Main application executable path
    File "..\..\..\..\NEXTDESK-NOTICE.txt"
    File /oname=LICENSE-GPL-3.0.txt "..\..\..\..\LICENSE"
    File /oname=MiniRTC-THIRD-PARTY-NOTICES.md "..\..\..\..\deps\submodules\minirtc\THIRD_PARTY_NOTICES.md"
    File /oname=LICENSE-MiniRTC-LGPL-3.0.txt "..\..\..\..\deps\submodules\minirtc\LICENSE"
    File /oname=${APP_NAME} "..\..\..\..\build\windows\x64\release\nextdesk.exe"
    File /oname=${APP_ICON_NAME} "${MUI_ICON}"
    File "..\..\..\..\build\windows\x64\release\nextdesk_updater.exe"
    ; Bundle service-side binaries required by the Windows service flow
    File "..\..\..\..\build\windows\x64\release\nextdesk_service.exe"
    File "..\..\..\..\build\windows\x64\release\nextdesk_session_helper.exe"
    File "..\..\..\..\build\windows\x64\release\nextdesk_privacy_cursor_helper.exe"
    File "..\..\..\..\build\windows\x64\release\nextdesk_privacy_window.dll"
    ; Require the Slint runtime so an incomplete build cannot be packaged.
    File "..\..\..\..\build\windows\x64\release\slint_cpp.dll"
    ; Bundle the remaining runtime DLLs from the release output directory
    File /x nextdesk_privacy_window.dll /x crossdesk_privacy_window.dll /x slint_cpp.dll "..\..\..\..\build\windows\x64\release\*.dll"
    ; IddCx virtual display driver for headless hosts. xmake copies
    ; apps\desktop\resources\windows\vdd into the release output directory after
    ; building crossdesk; the driver package, its install scripts and the MIT
    ; license texts ship with it.
    File /r /x .prepared "..\..\..\..\build\windows\x64\release\vdd"

    Call InstallVddDriver

    Call RegisterInstalledService

    ; Replace an existing per-user Run entry only after the new binary is in
    ; place. A fresh installation must not opt the user into auto-start.
    ClearErrors
    ExecWait '"$INSTDIR\${APP_NAME}" --autostart-migrate' $0
    ${If} ${Errors}
    ${OrIf} $0 != 0
        MessageBox MB_ICONEXCLAMATION|MB_OK "Could not migrate NextDesk auto-start. Open NextDesk and enable Auto Start again."
    ${EndIf}

    Delete "$INSTDIR\${LEGACY_APP_NAME}"

    ; Write uninstall information
    WriteUninstaller "$INSTDIR\uninstall.exe"

    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "DisplayName" "${PRODUCT_NAME}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "UninstallString" "$INSTDIR\uninstall.exe"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "URLInfoAbout" "${PRODUCT_WEB_SITE}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "DisplayIcon" "$INSTDIR\${APP_NAME}"
    WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "NoModify" 1
    WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}" "NoRepair" 1
    WriteRegStr HKCU "Software\${PRODUCT_REG_KEY}" "InstallDir" "$INSTDIR"
SectionEnd

Section -AdditionalIcons
    ; Desktop shortcut
    Delete "$DESKTOP\CrossDesk.lnk"
    CreateShortCut "$DESKTOP\${PRODUCT_NAME}.lnk" "$INSTDIR\${APP_NAME}" "" "$INSTDIR\${APP_ICON_NAME}" 0

    ; Start menu shortcut
    Delete "$SMPROGRAMS\CrossDesk.lnk"
    CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}.lnk" "$INSTDIR\${APP_NAME}" "" "$INSTDIR\${APP_ICON_NAME}" 0
    ; Refresh cached icons for shortcuts that still reference the executable.
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0x1000, p 0, p 0)'
SectionEnd

Section "Uninstall"
    ; Check if CrossDesk is running
    StrCpy $1 "${APP_NAME}"
    
    nsProcess::_FindProcess "$1"
    Pop $R0
    ${If} $R0 != 0
        StrCpy $1 "${LEGACY_APP_NAME}"
        nsProcess::_FindProcess "$1"
        Pop $R0
    ${EndIf}
    ${If} $R0 = 0
        MessageBox MB_ICONQUESTION|MB_YESNO "NextDesk is running. Do you want to close it and uninstall?" IDYES closeApp IDNO cancelUninstall
    ${Else}
        Goto uninstallApp
    ${EndIf}

closeApp:
    nsProcess::_KillProcess "$1"
    Pop $R0
    Sleep 500
    Goto uninstallApp

cancelUninstall:
    SetDetailsPrint both
    MessageBox MB_ICONEXCLAMATION|MB_OK "Uninstallation has been aborted."
    Abort

uninstallApp:
    ClearErrors
    ExecWait '"$INSTDIR\${APP_NAME}" --autostart-uninstall' $0
    ${If} ${Errors}
    ${OrIf} $0 != 0
        MessageBox MB_ICONEXCLAMATION|MB_OK "Could not remove NextDesk auto-start. Remove any remaining CrossDesk Autostart tasks in Task Scheduler."
    ${EndIf}
    Call un.UnregisterInstalledService
    Call un.RemoveVddDriver
    Call un.RemoveUsbmmiddDriver

    ; Delete main executable and uninstaller
    Delete "$INSTDIR\NEXTDESK-NOTICE.txt"
    Delete "$INSTDIR\LICENSE-GPL-3.0.txt"
    Delete "$INSTDIR\MiniRTC-THIRD-PARTY-NOTICES.md"
    Delete "$INSTDIR\LICENSE-MiniRTC-LGPL-3.0.txt"
    Delete "$INSTDIR\${APP_NAME}"
    Delete "$INSTDIR\${APP_ICON_NAME}"
    Delete "$INSTDIR\${LEGACY_APP_NAME}"
    Delete "$INSTDIR\crossdesk_updater.exe"
    Delete "$INSTDIR\crossdesk_service.exe"
    Delete "$INSTDIR\crossdesk_session_helper.exe"
    Delete "$INSTDIR\crossdesk_privacy_cursor_helper.exe"
    Delete "$INSTDIR\crossdesk_privacy_window.dll"
    Delete "$INSTDIR\nextdesk_updater.exe"
    Delete "$INSTDIR\nextdesk_service.exe"
    Delete "$INSTDIR\nextdesk_session_helper.exe"
    Delete "$INSTDIR\nextdesk_privacy_cursor_helper.exe"
    Delete "$INSTDIR\nextdesk_privacy_window.dll"
    Delete "$INSTDIR\uninstall.exe"

    ; Leave the install directory before removing it
    SetOutPath "$TEMP"

    ; Recursively delete installation directory
    RMDir /r "$INSTDIR"

    ; Delete desktop and start menu shortcuts
    Delete "$DESKTOP\${PRODUCT_NAME}.lnk"
    Delete "$SMPROGRAMS\${PRODUCT_NAME}.lnk"

    ; Delete registry uninstall entry
    DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${UNINSTALL_REG_KEY}"

    ; Delete remembered install dir
    DeleteRegKey HKCU "Software\${PRODUCT_REG_KEY}"

    ; Recursively delete CrossDesk folder in user AppData
    RMDir /r "$APPDATA\NextDesk"
    RMDir /r "$LOCALAPPDATA\NextDesk"
SectionEnd

; ------ Functions ------
Function LaunchApp
    ${If} $UpdateMode = 1
        Return
    ${EndIf}
    Exec "$INSTDIR\${APP_NAME}"
FunctionEnd

Function .onInstFailed
    SetErrorLevel 1
FunctionEnd

Function StopInstalledService
    StrCpy $2 "$INSTDIR\${APP_NAME}"
    IfFileExists "$2" service_stop_executable
    StrCpy $2 "$INSTDIR\${LEGACY_APP_NAME}"
    IfFileExists "$2" 0 stop_with_sc
service_stop_executable:
    IfFileExists "$INSTDIR\nextdesk_service.exe" 0 stop_with_sc

    DetailPrint "Stopping existing NextDesk service"
    ExecWait '"$2" --service-stop' $0
    ${If} $0 = 0
        Return
    ${EndIf}

stop_with_sc:
    DetailPrint "Stopping existing NextDesk service via Service Control Manager"
    ExecWait '"$SYSDIR\sc.exe" stop ${PRODUCT_SERVICE_NAME}' $0
    ${If} $0 != 0
    ${AndIf} $0 != 1060
    ${AndIf} $0 != 1062
        MessageBox MB_ICONSTOP|MB_OK "Failed to stop the existing NextDesk service. The installation will be aborted."
        Abort
    ${EndIf}
    Sleep 1500
FunctionEnd

; The installer is a 32-bit process, so "powershell.exe" resolves to the 32-bit
; shell, where \Windows\System32 is redirected to SysWOW64: pnputil is missing
; there and the PnpDevice module is not registered. Sysnative is the 32-bit
; process' view of the real System32 and yields the 64-bit shell. The installer
; and the uninstaller need their own copy: NSIS does not share functions.
Function ResolvePowerShell
    StrCpy $PowerShellExe "$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
    IfFileExists "$PowerShellExe" powerShellExeInstaller
    StrCpy $PowerShellExe "$WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe"
    IfFileExists "$PowerShellExe" powerShellExeInstaller
    StrCpy $PowerShellExe "powershell.exe"
    powerShellExeInstaller:
FunctionEnd

Function un.ResolvePowerShell
    StrCpy $PowerShellExe "$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
    IfFileExists "$PowerShellExe" powerShellExeUninstaller
    StrCpy $PowerShellExe "$WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe"
    IfFileExists "$PowerShellExe" powerShellExeUninstaller
    StrCpy $PowerShellExe "powershell.exe"
    powerShellExeUninstaller:
FunctionEnd

; The IddCx virtual display driver replaces the previous usbmmidd driver: it
; gives the compositor's frame to the encoder instead of routing it through a
; user-mode WUDF host, which is what capped capture at a few dozen frames per
; second. Any earlier install of either driver is removed first, so an upgrade
; leaves exactly one virtual display driver behind.
Function InstallVddDriver
    IfFileExists "$INSTDIR\vdd\scripts\vdd_install.ps1" 0 vdd_package_missing
    Call ResolvePowerShell
    DetailPrint "PowerShell: $PowerShellExe"

    DetailPrint "Removing any previous virtual display driver"
    nsExec::ExecToLog '"$PowerShellExe" -NoProfile -ExecutionPolicy Bypass -File "$INSTDIR\vdd\scripts\vdd_uninstall.ps1" -AppDir "$INSTDIR" -RemoveLegacyUsbmmidd'
    Pop $0
    Sleep 500

    DetailPrint "Installing the NextDesk virtual display driver"
    nsExec::ExecToLog '"$PowerShellExe" -NoProfile -ExecutionPolicy Bypass -File "$INSTDIR\vdd\scripts\vdd_install.ps1" -AppDir "$INSTDIR"'
    Pop $0
    ${If} $0 != 0
        MessageBox MB_ICONEXCLAMATION|MB_OK "The virtual display driver could not be installed (code $0). Remote access still works, but a host without a monitor cannot create a virtual display."
    ${EndIf}
    Return

vdd_package_missing:
    DetailPrint "Virtual display driver package missing; headless provisioning is unavailable"
FunctionEnd

Function RegisterInstalledService
    IfFileExists "$INSTDIR\${APP_NAME}" 0 missing_service_binary
    IfFileExists "$INSTDIR\nextdesk_service.exe" 0 missing_service_binary
    IfFileExists "$INSTDIR\nextdesk_session_helper.exe" 0 missing_service_binary

    DetailPrint "Registering NextDesk service"
    ExecWait '"$INSTDIR\${APP_NAME}" --service-install' $0
    ${If} $0 != 0
        MessageBox MB_ICONSTOP|MB_OK "Failed to register the NextDesk service. The installation will be aborted."
        Abort
    ${EndIf}

    ; Preserve an existing unattended opt-in and resume it after upgrades.
    ; A fresh install still registers the ordinary on-demand lock-screen service.
    SetRegView 64
    ReadRegDWORD $1 HKLM "Software\NextDesk\Unattended" "Enabled"
    SetRegView 32
    ${If} $1 = 1
        ExecWait '"$INSTDIR\${APP_NAME}" --service-start' $0
        ${If} $0 != 0
            MessageBox MB_ICONEXCLAMATION|MB_OK "Could not restart the unattended host. Run ${APP_NAME} --service-start from an administrator terminal."
        ${EndIf}
    ${EndIf}
    DetailPrint "NextDesk service registered"

    Return

missing_service_binary:
    MessageBox MB_ICONSTOP|MB_OK "NextDesk service files are missing from the installer package. The installation will be aborted."
    Abort
FunctionEnd

Function un.UnregisterInstalledService
    ; Also disarm unattended startup when removal must fall back to sc.exe.
    SetRegView 64
    DeleteRegKey HKLM "Software\NextDesk\Unattended"
    SetRegView 32
    IfFileExists "$INSTDIR\${APP_NAME}" 0 unregister_with_sc

    DetailPrint "Stopping NextDesk service"
    ExecWait '"$INSTDIR\${APP_NAME}" --service-stop' $0
    ${If} $0 = 0
        DetailPrint "Removing NextDesk service"
        ExecWait '"$INSTDIR\${APP_NAME}" --service-uninstall' $0
        ${If} $0 = 0
            Return
        ${EndIf}
    ${EndIf}

unregister_with_sc:
    DetailPrint "Removing NextDesk service via Service Control Manager"
    ExecWait '"$SYSDIR\sc.exe" stop ${PRODUCT_SERVICE_NAME}' $0
    ${If} $0 != 0
    ${AndIf} $0 != 1060
    ${AndIf} $0 != 1062
        MessageBox MB_ICONSTOP|MB_OK "Failed to stop the NextDesk service. Uninstall will be aborted."
        Abort
    ${EndIf}
    Sleep 1500

    ExecWait '"$SYSDIR\sc.exe" delete ${PRODUCT_SERVICE_NAME}' $0
    ${If} $0 != 0
    ${AndIf} $0 != 1060
        MessageBox MB_ICONSTOP|MB_OK "Failed to remove the NextDesk service. Uninstall will be aborted."
        Abort
    ${EndIf}
FunctionEnd

; Removes the virtual display driver and, on machines upgraded from a build that
; shipped usbmmidd, the driver that build installed too. Best effort: the
; remaining files are deleted afterwards, so this must run first.
Function un.RemoveVddDriver
    IfFileExists "$INSTDIR\vdd\scripts\vdd_uninstall.ps1" 0 un_vdd_without_script
    Call un.ResolvePowerShell
    DetailPrint "Removing the NextDesk virtual display driver"
    nsExec::ExecToLog '"$PowerShellExe" -NoProfile -ExecutionPolicy Bypass -File "$INSTDIR\vdd\scripts\vdd_uninstall.ps1" -AppDir "$INSTDIR" -RemoveLegacyUsbmmidd'
    Pop $0
    ${If} $0 != 0
        DetailPrint "Virtual display driver removal returned $0"
    ${EndIf}
    Return

un_vdd_without_script:
    nsExec::ExecToLog "$\"$PowerShellExe$\" -NoProfile -ExecutionPolicy Bypass -Command $\"Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $$_.FriendlyName -match 'Virtual Display Driver|IddSampleDriver|USB Mobile Monitor' } | Remove-PnpDevice -Confirm:$$false -ErrorAction SilentlyContinue$\""
    Pop $0
FunctionEnd

; The session helper (or an elevated CrossDesk) installs the bundled usbmmidd
; driver on first headless use and records HKLM\SOFTWARE\NextDesk\
; UsbmmiddDriverInstalled in the 64-bit registry view. Only a driver CrossDesk
; installed is removed here; one set up by the user for other software stays.
; deviceinstaller64.exe resolves usbmmIdd.dll relative to the working
; directory, so run it from the driver folder. Failures are logged, not fatal:
; the driver can still be removed from Device Manager.
Function un.RemoveUsbmmiddDriver
    IfFileExists "$INSTDIR\usbmmidd_v2\deviceinstaller64.exe" 0 done

    SetRegView 64
    ClearErrors
    ReadRegDWORD $0 HKLM "Software\${PRODUCT_REG_KEY}" "UsbmmiddDriverInstalled"
    ${If} ${Errors}
    ${OrIf} $0 != 1
        SetRegView lastused
        Return
    ${EndIf}

    DetailPrint "Removing the usbmmidd virtual display driver installed by CrossDesk"
    SetOutPath "$INSTDIR\usbmmidd_v2"
    ; Unplug every virtual monitor first (the driver allows up to four).
    StrCpy $1 0
unplug_loop:
    nsExec::ExecToLog '"$INSTDIR\usbmmidd_v2\deviceinstaller64.exe" enableidd 0'
    Pop $2
    IntOp $1 $1 + 1
    ${If} $2 = 0
    ${AndIf} $1 < 4
        Goto unplug_loop
    ${EndIf}
    nsExec::ExecToLog '"$INSTDIR\usbmmidd_v2\deviceinstaller64.exe" stop usbmmidd'
    Pop $2
    nsExec::ExecToLog '"$INSTDIR\usbmmidd_v2\deviceinstaller64.exe" remove usbmmidd'
    Pop $2
    ${If} $2 != 0
        DetailPrint "usbmmidd driver removal returned $2; remove 'USB Mobile Monitor Virtual Display' from Device Manager if it remains"
    ${EndIf}
    SetOutPath "$TEMP"

    DeleteRegValue HKLM "Software\${PRODUCT_REG_KEY}" "UsbmmiddDriverInstalled"
    DeleteRegKey /ifempty HKLM "Software\${PRODUCT_REG_KEY}"
    SetRegView lastused

done:
FunctionEnd
