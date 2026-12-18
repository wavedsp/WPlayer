Unicode true
RequestExecutionLevel user
ManifestDPIAware true
SetCompressor /SOLID lzma
SetDatablockOptimize on

!include MUI2.nsh
!include LogicLib.nsh
!include FileFunc.nsh
!include nsDialogs.nsh
!include x64.nsh
!include WinVer.nsh

!ifndef PRODUCT_NAME
  !define PRODUCT_NAME "WaveDSP"
!endif
!ifndef ARCH
  !define ARCH "x64"
!endif
!ifndef PRODUCT_KEY
  !define PRODUCT_KEY "WaveDSP"
!endif
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PRODUCT_KEY}"
!include "${PAYLOAD}\.prerequisites\shell-icons.nsh"

Name "${PRODUCT_NAME}"
OutFile "${OUTPUT_FILE}"
InstallDir "$PROGRAMFILES64\wavedsp"
BrandingText "WinSap and WPlayer"
!define MUI_ICON "${PAYLOAD}\WPlayer\wplayer.ico"
!define MUI_UNICON "${PAYLOAD}\WPlayer\wplayer.ico"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${PRODUCT_NAME}"
VIAddVersionKey "FileDescription" "WinSap and WPlayer installer (${ARCH})"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "Copyright (c) 2026 Tian Wang"
ShowInstDetails show
ShowUninstDetails show

Var Scope
Var UserDefaultDirectory
Var ForcedScope
Var Elevated
Var CustomDirectory
Var AllUsersRadio
Var CurrentUserRadio

!define MUI_ABORTWARNING
!define MUI_LICENSEPAGE_TEXT_BOTTOM "WinSap and WPlayer use the MIT license. Bundled third-party components retain their separate licenses and notices."
!define MUI_FINISHPAGE_TEXT "WinSap and WPlayer are installed in separate subfolders. Both are native applications and need no separate runtime.$\r$\n$\r$\nDesktop and Start menu shortcuts are ready. Your playlists, settings and audio files are not changed by installation or uninstallation."
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${PAYLOAD}\LICENSE"
Page custom ScopePage ScopeLeave
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
  ${IfNot} ${AtLeastWin10}
    MessageBox MB_OK|MB_ICONSTOP "WaveDSP requires Windows 10 or Windows 11." /SD IDOK
    SetErrorLevel 1633
    Quit
  ${EndIf}
!if "${ARCH}" == "ARM64"
  ${IfNot} ${IsNativeARM64}
    MessageBox MB_OK|MB_ICONSTOP "This installer is for Windows on ARM (ARM64). Use the x64 installer on x64 Windows." /SD IDOK
    SetErrorLevel 1633
    Quit
  ${EndIf}
!else
  ${IfNot} ${IsNativeAMD64}
    MessageBox MB_OK|MB_ICONSTOP "This installer requires x64 Windows. Use the ARM64 installer on Windows on ARM; 32-bit Windows is not supported." /SD IDOK
    SetErrorLevel 1633
    Quit
  ${EndIf}
!endif
  StrCpy $Scope "AllUsers"
  StrCpy $UserDefaultDirectory "$LOCALAPPDATA\Programs\wavedsp"
  StrCpy $ForcedScope "0"
  StrCpy $CustomDirectory "0"
  ${If} $INSTDIR != "$PROGRAMFILES64\wavedsp"
    StrCpy $CustomDirectory "1"
  ${EndIf}
  UserInfo::GetAccountType
  Pop $Elevated
  ${GetParameters} $0
  ClearErrors
  ${GetOptions} $0 "/CURRENTUSER" $1
  ${IfNot} ${Errors}
    StrCpy $Scope "CurrentUser"
    StrCpy $ForcedScope "1"
  ${EndIf}
  ClearErrors
  ${GetOptions} $0 "/ALLUSERS" $1
  ${IfNot} ${Errors}
    StrCpy $Scope "AllUsers"
    StrCpy $ForcedScope "1"
  ${EndIf}
  SetRegView 64
  Call SetScope
  ${If} $ForcedScope == "1"
    Call EnsureElevation
  ${EndIf}
FunctionEnd

Function SetScope
  ${If} $Scope == "AllUsers"
    SetShellVarContext all
    StrCpy $1 "$PROGRAMFILES64\wavedsp"
  ${Else}
    SetShellVarContext current
    StrCpy $1 "$UserDefaultDirectory"
  ${EndIf}
  ${If} $CustomDirectory != "1"
    ReadRegStr $0 SHCTX "${UNINSTALL_KEY}" "InstallLocation"
    ${If} $0 != ""
      StrCpy $INSTDIR $0
    ${Else}
      StrCpy $INSTDIR $1
    ${EndIf}
  ${EndIf}
FunctionEnd

Function ScopePage
  ${If} $ForcedScope == "1"
    Abort
  ${EndIf}
  !insertmacro MUI_HEADER_TEXT "Installation scope" "Choose who can use WinSap and WPlayer."
  nsDialogs::Create 1018
  Pop $0
  ${NSD_CreateLabel} 0 0 100% 32u "Both applications are installed in separate WinSap and WPlayer subfolders. All-users installation requests administrator permission only after you select it."
  Pop $0
  ${NSD_CreateRadioButton} 0 45u 100% 20u "All users - $PROGRAMFILES64\wavedsp"
  Pop $AllUsersRadio
  ${NSD_CreateRadioButton} 0 78u 100% 30u "Only me - $UserDefaultDirectory"
  Pop $CurrentUserRadio
  ${If} $Scope == "AllUsers"
    ${NSD_Check} $AllUsersRadio
  ${Else}
    ${NSD_Check} $CurrentUserRadio
  ${EndIf}
  nsDialogs::Show
FunctionEnd

Function ScopeLeave
  ${NSD_GetState} $AllUsersRadio $0
  ${If} $0 == ${BST_CHECKED}
    StrCpy $Scope "AllUsers"
  ${Else}
    StrCpy $Scope "CurrentUser"
  ${EndIf}
  Call SetScope
  Call EnsureElevation
FunctionEnd

Function EnsureElevation
  ${If} $Scope == "AllUsers"
  ${AndIf} $Elevated != "Admin"
    IfSilent elevation_silent
    ClearErrors
    StrCpy $0 "/ALLUSERS"
    ${If} $CustomDirectory == "1"
      StrCpy $0 "$0 /D=$INSTDIR"
    ${EndIf}
    ExecShell "runas" "$EXEPATH" "$0"
    ${If} ${Errors}
      MessageBox MB_OK|MB_ICONEXCLAMATION "Administrator permission was not granted. Choose Only me, or retry the all-users installation."
      Abort
    ${EndIf}
    Quit
    elevation_silent:
    SetErrorLevel 740
    Quit
  ${EndIf}
FunctionEnd

Function .onVerifyInstDir
  ${GetRoot} "$INSTDIR" $0
  GetFullPathName $0 "$0\"
  ${If} $INSTDIR == ""
  ${OrIf} $INSTDIR == "$0"
  ${OrIf} $INSTDIR == "$WINDIR"
  ${OrIf} $INSTDIR == "$PROFILE"
  ${OrIf} $INSTDIR == "$PROGRAMFILES64"
  ${OrIf} $INSTDIR == "$LOCALAPPDATA"
    Abort
  ${EndIf}
FunctionEnd

Section "WinSap and WPlayer"
  Call EnsureElevation
  Call .onVerifyInstDir
  ReadINIStr $0 "$INSTDIR\install-mode.ini" "WaveDSP" "ProductKey"
  ${If} $0 != ""
  ${AndIf} $0 != "${PRODUCT_KEY}"
    MessageBox MB_OK|MB_ICONSTOP "This folder belongs to a different WaveDSP installation. Choose a different folder." /SD IDOK
    SetErrorLevel 1638
    Abort
  ${EndIf}
  !include "${PAYLOAD}\.prerequisites\check-files.nsh"
  SetOutPath "$INSTDIR"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteINIStr "$INSTDIR\install-mode.ini" "WaveDSP" "ProductKey" "${PRODUCT_KEY}"
  WriteINIStr "$INSTDIR\install-mode.ini" "WaveDSP" "Scope" "$Scope"
  !include "${PAYLOAD}\.prerequisites\install-files.nsh"
  ${If} ${Errors}
    MessageBox MB_OK|MB_ICONSTOP "Not all application files could be installed. Close both apps and retry, or use Uninstall.exe to remove this installation." /SD IDOK
    SetErrorLevel 1603
    Abort
  ${EndIf}
  CreateDirectory "$SMPROGRAMS\${PRODUCT_NAME}"
  SetOutPath "$INSTDIR\WinSap"
  CreateShortcut "$DESKTOP\${PRODUCT_NAME} - WinSap.lnk" "$INSTDIR\WinSap\winsap.exe" "" "$INSTDIR\WinSap\${WINSAP_SHELL_ICON}" 0
  CreateShortcut "$SMPROGRAMS\${PRODUCT_NAME}\WinSap.lnk" "$INSTDIR\WinSap\winsap.exe" "" "$INSTDIR\WinSap\${WINSAP_SHELL_ICON}" 0
  SetOutPath "$INSTDIR\WPlayer"
  CreateShortcut "$DESKTOP\${PRODUCT_NAME} - WPlayer.lnk" "$INSTDIR\WPlayer\wplayer.exe" "" "$INSTDIR\WPlayer\${WPLAYER_SHELL_ICON}" 0
  CreateShortcut "$SMPROGRAMS\${PRODUCT_NAME}\WPlayer.lnk" "$INSTDIR\WPlayer\wplayer.exe" "" "$INSTDIR\WPlayer\${WPLAYER_SHELL_ICON}" 0
  CreateShortcut "$SMPROGRAMS\${PRODUCT_NAME}\Uninstall.lnk" "$INSTDIR\Uninstall.exe"
  WriteRegStr SHCTX "${UNINSTALL_KEY}" "DisplayName" "WaveDSP Audio (WPlayer and WinSap)"
  WriteRegStr SHCTX "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr SHCTX "${UNINSTALL_KEY}" "Publisher" "Tian Wang"
  WriteRegStr SHCTX "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr SHCTX "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\WPlayer\${WPLAYER_SHELL_ICON}"
  WriteRegStr SHCTX "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr SHCTX "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD SHCTX "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD SHCTX "${UNINSTALL_KEY}" "NoRepair" 1
  ${If} ${Errors}
    MessageBox MB_OK|MB_ICONSTOP "The apps were copied, but shortcuts or uninstall registration could not be completed. Retry setup or use Uninstall.exe." /SD IDOK
    SetErrorLevel 1603
    Abort
  ${EndIf}
  System::Call 'shell32::SHChangeNotify(i 0x2000, i 0x1005, w "$DESKTOP\${PRODUCT_NAME} - WinSap.lnk", p 0)'
  System::Call 'shell32::SHChangeNotify(i 0x2000, i 0x1005, w "$DESKTOP\${PRODUCT_NAME} - WPlayer.lnk", p 0)'
  System::Call 'shell32::SHChangeNotify(i 0x2000, i 0x1005, w "$SMPROGRAMS\${PRODUCT_NAME}\WinSap.lnk", p 0)'
  System::Call 'shell32::SHChangeNotify(i 0x2000, i 0x1005, w "$SMPROGRAMS\${PRODUCT_NAME}\WPlayer.lnk", p 0)'
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

Function un.onInit
  SetRegView 64
  ReadINIStr $Scope "$INSTDIR\install-mode.ini" "WaveDSP" "Scope"
  ReadINIStr $0 "$INSTDIR\install-mode.ini" "WaveDSP" "ProductKey"
  ${If} $0 != "${PRODUCT_KEY}"
    MessageBox MB_OK|MB_ICONSTOP "The installation identity could not be verified. No files were removed." /SD IDOK
    SetErrorLevel 1603
    Quit
  ${EndIf}
  ${If} $Scope == "AllUsers"
    UserInfo::GetAccountType
    Pop $0
    ${If} $0 != "Admin"
      IfSilent un_elevation_silent
      ClearErrors
      ExecShell "runas" "$INSTDIR\Uninstall.exe"
      ${If} ${Errors}
        MessageBox MB_OK|MB_ICONSTOP "Administrator permission is required to remove this all-users installation."
      ${EndIf}
      Quit
      un_elevation_silent:
      SetErrorLevel 740
      Quit
    ${EndIf}
    SetShellVarContext all
  ${ElseIf} $Scope == "CurrentUser"
    SetShellVarContext current
  ${Else}
    MessageBox MB_OK|MB_ICONSTOP "The installation scope could not be verified. No files were removed." /SD IDOK
    SetErrorLevel 1603
    Quit
  ${EndIf}
FunctionEnd

Section "Uninstall"
  !include "${PAYLOAD}\.prerequisites\check-files.nsh"
  !include "${PAYLOAD}\.prerequisites\uninstall-files.nsh"
  ${If} ${Errors}
    MessageBox MB_OK|MB_ICONSTOP "Some application files could not be removed. Close both apps and retry. Your personal files were not removed." /SD IDOK
    SetErrorLevel 1603
    Abort
  ${EndIf}
  Delete "$DESKTOP\${PRODUCT_NAME} - WinSap.lnk"
  Delete "$DESKTOP\${PRODUCT_NAME} - WPlayer.lnk"
  Delete "$SMPROGRAMS\${PRODUCT_NAME}\WinSap.lnk"
  Delete "$SMPROGRAMS\${PRODUCT_NAME}\WPlayer.lnk"
  Delete "$SMPROGRAMS\${PRODUCT_NAME}\Uninstall.lnk"
  RMDir "$SMPROGRAMS\${PRODUCT_NAME}"
  DeleteRegKey SHCTX "${UNINSTALL_KEY}"
  Delete "$INSTDIR\install-mode.ini"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  ${If} ${Errors}
    DetailPrint "The installation folder was retained because it contains additional files."
    ClearErrors
  ${EndIf}
SectionEnd
