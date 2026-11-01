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
VIAddVersionKey "FileDescription" "WinSap and WPlayer installer"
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
Var SkipRuntime
Var RuntimeFound

!define MUI_ABORTWARNING
!define MUI_LICENSEPAGE_TEXT_BOTTOM "WinSap and WPlayer use the MIT license. Bundled third-party components retain their separate licenses and notices."
!define MUI_FINISHPAGE_TEXT "WinSap and WPlayer are installed in separate subfolders. WPlayer uses the shared .NET ${RUNTIME_LABEL} Desktop Runtime, which setup installs for all users when it is missing.$\r$\n$\r$\nDesktop and Start menu shortcuts are ready. Your playlists, settings and audio files are not changed by installation or uninstallation."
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
  ${IfNot} ${IsNativeAMD64}
    MessageBox MB_OK|MB_ICONSTOP "This installer requires x64 Windows. ARM64 and 32-bit Windows are not supported." /SD IDOK
    SetErrorLevel 1633
    Quit
  ${EndIf}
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
  StrCpy $SkipRuntime "0"
  ClearErrors
  ${GetOptions} $0 "/NORUNTIME" $1
  ${IfNot} ${Errors}
    StrCpy $SkipRuntime "1"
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
    ${If} $SkipRuntime == "1"
      StrCpy $0 "$0 /NORUNTIME"
    ${EndIf}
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

; The .NET host locates the shared runtime through the 32-bit registry view, then falls back to Program Files.
Function FindDesktopRuntime
  StrCpy $RuntimeFound "0"
  SetRegView 32
  ReadRegStr $5 HKLM "SOFTWARE\dotnet\Setup\InstalledVersions\x64" "InstallLocation"
  SetRegView 64
  ${If} $5 == ""
    StrCpy $5 "$PROGRAMFILES64\dotnet"
  ${EndIf}
  StrCpy $6 $5 1 -1
  ${If} $6 == "\"
    StrCpy $5 $5 -1
  ${EndIf}
  ClearErrors
  FindFirst $6 $7 "$5\shared\Microsoft.WindowsDesktop.App\${RUNTIME_LABEL}.*"
  ${DoWhile} $7 != ""
    ${If} ${FileExists} "$5\shared\Microsoft.WindowsDesktop.App\$7\PresentationFramework.dll"
    ${AndIf} ${FileExists} "$5\shared\Microsoft.NETCore.App\$7\coreclr.dll"
      StrCpy $RuntimeFound "1"
      ${Break}
    ${EndIf}
    FindNext $6 $7
  ${Loop}
  FindClose $6
  ClearErrors
FunctionEnd

Function EnsureDesktopRuntime
  Call FindDesktopRuntime
  ${If} $RuntimeFound == "1"
    DetailPrint "Using the installed .NET ${RUNTIME_LABEL} Desktop Runtime in $5."
    Return
  ${EndIf}
  ${If} $SkipRuntime == "1"
    DetailPrint "The .NET ${RUNTIME_LABEL} Desktop Runtime is not installed machine-wide; skipped by /NORUNTIME."
    Return
  ${EndIf}
  DetailPrint "Installing the .NET ${RUNTIME_VERSION} Desktop Runtime for all users..."
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "/oname=$PLUGINSDIR\windowsdesktop-runtime-win-x64.exe" "${PAYLOAD}\.prerequisites\windowsdesktop-runtime-win-x64.exe"
  StrCpy $0 ""
  ClearErrors
  ${If} $Elevated == "Admin"
    ExecWait '"$PLUGINSDIR\windowsdesktop-runtime-win-x64.exe" /install /quiet /norestart' $0
  ${Else}
    ExecShellWait "runas" "$PLUGINSDIR\windowsdesktop-runtime-win-x64.exe" "/install /quiet /norestart"
  ${EndIf}
  ClearErrors
  Delete "$PLUGINSDIR\windowsdesktop-runtime-win-x64.exe"
  ${If} $0 == "3010"
    SetRebootFlag true
  ${EndIf}
  Call FindDesktopRuntime
  ${If} $RuntimeFound != "1"
    MessageBox MB_OK|MB_ICONSTOP "The .NET ${RUNTIME_LABEL} Desktop Runtime (x64) could not be installed. Install it from https://dotnet.microsoft.com/download/dotnet/${RUNTIME_LABEL} and run setup again." /SD IDOK
    SetErrorLevel 1603
    Abort
  ${EndIf}
  DetailPrint "Installed the .NET ${RUNTIME_LABEL} Desktop Runtime in $5."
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
  Call EnsureDesktopRuntime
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
  WriteRegStr SHCTX "${UNINSTALL_KEY}" "DisplayName" "WaveDsp Audio (WPlayer and WinSap)"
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
