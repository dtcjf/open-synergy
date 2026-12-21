; OpenSynergy Windows installer (NSIS).
; Built from Linux/macOS by scripts/build-windows-cross.sh (Win7 x86) or
; scripts/build-windows-cross-x64.sh (Win10/11 x64, passes -DX64), or on
; Windows with makensis. SRCDIR/OUTFILE/VERSION can be overridden with -D.

!ifndef SRCDIR
  !define SRCDIR "build-win-cross"
!endif
!ifndef VERSION
  !define VERSION "0.1.0"
!endif

; -DX64 selects the native 64-bit Windows 10/11 installer.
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

Page directory
Page instfiles
UninstPage uninstConfirm
UninstPage instfiles

Function .onInit
!ifdef X64
  ; InstallDirRegKey below reads the native 64-bit registry view.
  SetRegView 64
!endif
FunctionEnd

Section "OpenSynergy" SecMain
!ifdef X64
  SetRegView 64
  ; Upgrading from the 32-bit (Win7) build: remove it first so the old
  ; service, Start Menu shortcuts and Apps & Features entry are not duplicated.
  IfFileExists "$PROGRAMFILES32\OpenSynergy\Uninstall.exe" 0 +2
    ExecWait '"$PROGRAMFILES32\OpenSynergy\Uninstall.exe" /S _?=$PROGRAMFILES32\OpenSynergy'
!endif

  ; Stop existing background service before overwriting executables on upgrade.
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

Section "Uninstall"
!ifdef X64
  SetRegView 64
!endif
  IfFileExists "$INSTDIR\open-synergy-cli.exe" 0 +2
    ExecWait '"$INSTDIR\open-synergy-cli.exe" --uninstall-service'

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
