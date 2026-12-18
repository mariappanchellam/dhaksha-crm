; Dhaksha CRM - Windows installer of the application (NSIS).
; Installs the desktop application for one Windows user; no administrator rights are needed.
; The application connects to the Dhaksha CRM server whose address is asked during setup.
;   makensis -DSRC=<folder made by scripts/deploy_windows.py> -DVERSION=1.0.1 -DOUT=<setup.exe> installer.nsi
;   silent:  DhakshaCRM-Setup.exe /S /SERVER=https://crm.example.com
Unicode true
!include "MUI2.nsh"
!include "nsDialogs.nsh"
!include "FileFunc.nsh"

!ifndef VERSION
  !define VERSION "1.0.0"
!endif
!define APP "Dhaksha CRM"
!define REGKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\DhakshaCRM"
!define SETTINGS "Software\Dhaksha\DhakshaCRM"   ; where the application keeps its settings

Name "${APP}"
OutFile "${OUT}"
InstallDir "$LOCALAPPDATA\Programs\Dhaksha CRM"
InstallDirRegKey HKCU "${REGKEY}" "InstallLocation"
RequestExecutionLevel user
SetCompressor /SOLID lzma
!define MUI_ICON "app.ico"
!define MUI_UNICON "app.ico"

Var ServerUrl
Var ServerField

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "This installs the Dhaksha CRM application.$\r$\n$\r$\nWith it you sign in to the Dhaksha CRM server to follow crashes, repairs, stock, invoices and payments.$\r$\n$\r$\nYou need the server address from Dhaksha. Your data stays on the server; updating or removing this application does not touch it."
!define MUI_FINISHPAGE_RUN "$INSTDIR\dhaksha_crm.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Start Dhaksha CRM now"

!insertmacro MUI_PAGE_WELCOME
Page custom ServerPage ServerPageLeave
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${APP}"
VIAddVersionKey "FileDescription" "${APP} setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "CompanyName" "Dhaksha"
VIAddVersionKey "LegalCopyright" "Dhaksha"

Function .onInit
  ; keep an address entered earlier; /SERVER=... on the command line wins
  ReadRegStr $ServerUrl HKCU "${SETTINGS}" "serverUrl"
  ; (GetOptions cannot be used: it cuts the value at the "/" of "https://")
  ${GetParameters} $R0
  StrCpy $R1 ""
  StrLen $R2 $R0
  StrCpy $R3 0
  find:
    IntCmp $R3 $R2 parsed 0 parsed
    StrCpy $R4 $R0 8 $R3
    StrCmp $R4 "/SERVER=" found
    IntOp $R3 $R3 + 1
    Goto find
  found:
    IntOp $R3 $R3 + 8
    StrCpy $R1 $R0 "" $R3
    StrCpy $R5 0
  cut:
    StrCpy $R4 $R1 1 $R5
    StrCmp $R4 "" parsed
    StrCmp $R4 " " 0 next
    StrCpy $R1 $R1 $R5
    Goto parsed
  next:
    IntOp $R5 $R5 + 1
    Goto cut
  parsed:
  StrCmp $R1 "" +2
  StrCpy $ServerUrl $R1
  StrCmp $ServerUrl "" 0 +2
  StrCpy $ServerUrl "https://"
FunctionEnd

Function ServerPage
  !insertmacro MUI_HEADER_TEXT "Server address" "Where is the Dhaksha CRM server?"
  nsDialogs::Create 1018
  Pop $0
  ${NSD_CreateLabel} 0 0 100% 36u "Enter the address you received from Dhaksha, for example$\r$\nhttps://crm.example.com"
  Pop $0
  ${NSD_CreateText} 0 44u 100% 13u "$ServerUrl"
  Pop $ServerField
  ${NSD_CreateLabel} 0 66u 100% 30u "You can change it later on the sign-in screen of the application (field $\"Server address$\")."
  Pop $0
  nsDialogs::Show
FunctionEnd

Function ServerPageLeave
  ${NSD_GetText} $ServerField $ServerUrl
  StrCpy $0 $ServerUrl 4
  StrCmp $0 "http" +3
  MessageBox MB_ICONEXCLAMATION "The address must start with https:// (or http:// inside your own network)."
  Abort
FunctionEnd

Section "Install"
  nsExec::Exec 'taskkill /F /IM dhaksha_crm.exe'
  Sleep 500
  ; a clean program folder: files of an older version must not stay behind
  RMDir /r "$INSTDIR\qml"
  SetOutPath "$INSTDIR"
  File /r "${SRC}\*.*"

  StrCmp $ServerUrl "https://" +2
  WriteRegStr HKCU "${SETTINGS}" "serverUrl" "$ServerUrl"

  CreateShortCut "$SMPROGRAMS\${APP}.lnk" "$INSTDIR\dhaksha_crm.exe"
  CreateShortCut "$DESKTOP\${APP}.lnk" "$INSTDIR\dhaksha_crm.exe"

  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr HKCU "${REGKEY}" "DisplayName" "${APP}"
  WriteRegStr HKCU "${REGKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${REGKEY}" "Publisher" "Dhaksha"
  WriteRegStr HKCU "${REGKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${REGKEY}" "DisplayIcon" "$INSTDIR\dhaksha_crm.exe"
  WriteRegStr HKCU "${REGKEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegDWORD HKCU "${REGKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${REGKEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  nsExec::Exec 'taskkill /F /IM dhaksha_crm.exe'
  Sleep 500
  Delete "$SMPROGRAMS\${APP}.lnk"
  Delete "$DESKTOP\${APP}.lnk"
  DeleteRegKey HKCU "${REGKEY}"
  RMDir /r "$INSTDIR"
  ; The lists kept for offline reading and work that still waits to be sent stay in the user's AppData folder.
SectionEnd
