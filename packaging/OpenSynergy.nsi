; OpenSynergy Windows 7 x86 installer (NSIS).
; Built from Linux/macOS by scripts/build-windows-cross.sh (makensis), or on
; Windows with makensis. SRCDIR/OUTFILE/VERSION can be overridden with -D.

!ifndef SRCDIR
  !define SRCDIR "build-win-cross"
!endif
!ifndef VERSION
  !define VERSION "0.1.0"
!endif
!ifndef OUTFILE
  !define OUTFILE "dist\OpenSynergy-${VERSION}-win7-x86-setup.exe"
!endif

Name "OpenSynergy ${VERSION}"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES32\OpenSynergy"
InstallDirRegKey HKLM "Software\OpenSynergy" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma

Page directory
Page instfiles
UninstPage uninstConfirm
UninstPage instfiles

Section "OpenSynergy" SecMain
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
