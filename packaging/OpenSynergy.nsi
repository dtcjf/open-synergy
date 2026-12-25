; OpenSynergy Windows installer (NSIS Modern UI 2).
; Built from Linux/macOS by scripts/build-windows-cross.sh (Win7 x86) or
; scripts/build-windows-cross-x64.sh (Win10/11 x64, passes -DX64).
!include "MUI2.nsh"

!ifndef SRCDIR
  !define SRCDIR "build-win-cross"
!endif
!ifndef VERSION
  !define VERSION "0.0.6"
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
RequestExecutionLevel admin
SetCompressor /SOLID lzma

Var SvcWasRunning

!define MUI_ICON "assets\OpenSynergy.ico"
!define MUI_UNICON "assets\OpenSynergy.ico"
!define MUI_ABORTWARNING
; Launch OpenSynergy through explorer.exe so it runs with the logged-in user's non-elevated token.
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchAsUser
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

Function LaunchAsUser
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\OpenSynergy.exe"'
FunctionEnd

Function .onInit
  SetShellVarContext all
!ifdef X64
  SetRegView 64
!endif
  ; Read existing install dir AFTER SetRegView 64 so x64 upgrades do not fall back to Program Files (x86).
  ReadRegStr $0 HKLM "Software\OpenSynergy" "InstallDir"
  StrCmp $0 "" +2
    StrCpy $INSTDIR "$0"
FunctionEnd

Section "OpenSynergy Core (Required)" SecMain
  SectionIn RO
  SetShellVarContext all
!ifdef X64
  SetRegView 64
!endif

  ; Remember whether the lock-screen service was running before upgrading.
  StrCpy $SvcWasRunning "0"
  nsExec::Exec 'cmd /C sc query OpenSynergy | find /I "RUNNING"'
  Pop $0
  StrCmp $0 "0" 0 +2
    StrCpy $SvcWasRunning "1"

!ifdef X64
  ; Migrate cleanly from older 32-bit installs and remove leftover Uninstall.exe/directory.
  IfFileExists "$PROGRAMFILES32\OpenSynergy\Uninstall.exe" 0 +4
    ExecWait '"$PROGRAMFILES32\OpenSynergy\Uninstall.exe" /S _?=$PROGRAMFILES32\OpenSynergy'
    Delete "$PROGRAMFILES32\OpenSynergy\Uninstall.exe"
    RMDir "$PROGRAMFILES32\OpenSynergy"
!endif

  ; Stop running GUI, CLI, and background service before replacing binaries on upgrade.
  ; Note: With SetShellVarContext all, $APPDATA resolves to %ProgramData% (CSIDL_COMMON_APPDATA).
  IfFileExists "$APPDATA\OpenSynergy\bin\open-synergy-cli.exe" 0 +2
    ExecWait '"$APPDATA\OpenSynergy\bin\open-synergy-cli.exe" --stop-service'
  IfFileExists "$INSTDIR\open-synergy-cli.exe" 0 +2
    ExecWait '"$INSTDIR\open-synergy-cli.exe" --stop-service'
  nsExec::ExecToLog 'taskkill /F /IM OpenSynergy.exe'
  nsExec::ExecToLog 'taskkill /F /IM open-synergy-cli.exe'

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

  ; Re-install/update protected service binary and restart if service was active before upgrade.
  StrCmp $SvcWasRunning "1" 0 +2
    ExecWait '"$INSTDIR\open-synergy-cli.exe" --install-service'
SectionEnd

Section "Desktop Shortcut" SecDesktop
  SetShellVarContext all
  CreateShortcut "$DESKTOP\OpenSynergy.lnk" "$INSTDIR\OpenSynergy.exe"
SectionEnd

Section "Allow Windows Firewall (TCP 24800 & UDP 24801)" SecFirewall
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="OpenSynergy TCP"'
  nsExec::ExecToLog 'netsh advfirewall firewall add rule name="OpenSynergy TCP" dir=in action=allow protocol=TCP localport=24800 profile=private,domain'
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="OpenSynergy Discovery"'
  nsExec::ExecToLog 'netsh advfirewall firewall add rule name="OpenSynergy Discovery" dir=in action=allow protocol=UDP localport=24801 profile=private,domain'
SectionEnd

Section "Uninstall"
  SetShellVarContext all
!ifdef X64
  SetRegView 64
!endif
  ; With SetShellVarContext all, $APPDATA resolves to %ProgramData% (CSIDL_COMMON_APPDATA).
  IfFileExists "$APPDATA\OpenSynergy\bin\open-synergy-cli.exe" 0 +2
    ExecWait '"$APPDATA\OpenSynergy\bin\open-synergy-cli.exe" --uninstall-service'
  IfFileExists "$INSTDIR\open-synergy-cli.exe" 0 +2
    ExecWait '"$INSTDIR\open-synergy-cli.exe" --uninstall-service'
  nsExec::ExecToLog 'taskkill /F /IM OpenSynergy.exe'
  nsExec::ExecToLog 'taskkill /F /IM open-synergy-cli.exe'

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

  ; Remove service protected directory (%ProgramData%\OpenSynergy) and per-user launch-at-login entry.
  RMDir /r "$APPDATA\OpenSynergy"
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "OpenSynergy"

  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\OpenSynergy"
  DeleteRegKey HKLM "Software\OpenSynergy"
SectionEnd
