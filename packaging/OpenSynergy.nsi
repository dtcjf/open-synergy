; OpenSynergy Windows installer (NSIS Modern UI 2).
; Built from Linux/macOS by scripts/build-windows-cross.sh (Win7 x86) or
; scripts/build-windows-cross-x64.sh (Win10/11 x64, passes -DX64).
!include "MUI2.nsh"

!ifndef SRCDIR
  !define SRCDIR "build-win-cross"
!endif
!ifndef VERSION
  !define VERSION "0.0.2"
!endif

!ifdef X64
  !define OSYN_PLATFORM "win10-x64"
  !define OSYN_INSTALLDIR "$PROGRAMFILES64\OpenSynergy"
!else
  !define OSYN_PLATFORM "win7-x86"
  !define OSYN_INSTALLDIR "$PROGRAMFILES32\OpenSynergy"
!endif

!ifndef OUTFILE
  !define OUTFILE "dist\OpenSynergy-${VERSION}-${OSYN_PLATFORM}-setup.exe"
!endif

Name "OpenSynergy ${VERSION}"
OutFile "${OUTFILE}"
InstallDir "${OSYN_INSTALLDIR}"
InstallDirRegKey HKLM "Software\OpenSynergy" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma

!define MUI_ICON "assets\OpenSynergy.ico"
!define MUI_UNICON "assets\OpenSynergy.ico"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\OpenSynergy.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Launch OpenSynergy"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "SimpChinese"

Function .onInit
!ifdef X64
  SetRegView 64
!endif
FunctionEnd

Section "OpenSynergy Core (Required)" SecMain
  SectionIn RO
!ifdef X64
  SetRegView 64
  IfFileExists "$PROGRAMFILES32\OpenSynergy\Uninstall.exe" 0 +2
    ExecWait '"$PROGRAMFILES32\OpenSynergy\Uninstall.exe" /S _?=$PROGRAMFILES32\OpenSynergy'
!endif

  ; Stop running GUI and background service before replacing binaries on upgrade.
  nsExec::ExecToLog 'taskkill /F /IM OpenSynergy.exe'
  IfFileExists "$INSTDIR\open-synergy-cli.exe" 0 +2
    ExecWait '"$INSTDIR\open-synergy-cli.exe" --stop-service'

  SetOutPath "$INSTDIR"
  File "${SRCDIR}\OpenSynergy.exe"
  File "${SRCDIR}\open-synergy-cli.exe"

  WriteUninstaller "$INSTDIR\Uninstall.exe"

  CreateDirectory "$SMPROGRAMS\OpenSynergy"
  CreateShortcut "$SMPROGRAMS\OpenSynergy\OpenSynergy.lnk" "$INSTDIR\OpenSynergy.exe"
  CreateShortcut "$SMPROGRAMS\OpenSynergy\Uninstall OpenSynergy.lnk" "$INSTDIR\Uninstall.exe"

  WriteRegStr HKLM "Software\OpenSynergy" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy" "DisplayName" "OpenSynergy"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy" "Publisher" "OpenSynergy"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy" "DisplayIcon" "$INSTDIR\OpenSynergy.exe"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy" "NoModify" 1
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy" "NoRepair" 1
SectionEnd

Section "Desktop Shortcut" SecDesktop
  CreateShortcut "$DESKTOP\OpenSynergy.lnk" "$INSTDIR\OpenSynergy.exe"
SectionEnd

Section "Allow Windows Firewall (TCP 24800 & UDP 24801)" SecFirewall
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="OpenSynergy TCP"'
  nsExec::ExecToLog 'netsh advfirewall firewall add rule name="OpenSynergy TCP" dir=in action=allow protocol=TCP localport=24800 profile=private,domain'
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="OpenSynergy Discovery"'
  nsExec::ExecToLog 'netsh advfirewall firewall add rule name="OpenSynergy Discovery" dir=in action=allow protocol=UDP localport=24801 profile=private,domain'
SectionEnd

Section "Uninstall"
!ifdef X64
  SetRegView 64
!endif
  nsExec::ExecToLog 'taskkill /F /IM OpenSynergy.exe'
  IfFileExists "$INSTDIR\open-synergy-cli.exe" 0 +2
    ExecWait '"$INSTDIR\open-synergy-cli.exe" --uninstall-service'

  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="OpenSynergy TCP"'
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="OpenSynergy Discovery"'

  Delete "$DESKTOP\OpenSynergy.lnk"
  Delete "$INSTDIR\OpenSynergy.exe"
  Delete "$INSTDIR\open-synergy-cli.exe"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"

  Delete "$SMPROGRAMS\OpenSynergy\OpenSynergy.lnk"
  Delete "$SMPROGRAMS\OpenSynergy\Uninstall OpenSynergy.lnk"
  RMDir "$SMPROGRAMS\OpenSynergy"

  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy"
  DeleteRegKey HKLM "Software\OpenSynergy"
SectionEnd
