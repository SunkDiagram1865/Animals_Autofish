; 猛兽派对自动钓鱼 —— NSIS 安装包脚本
; 只打包程序运行必需文件；不含日志文件(夹)与配置文件（首次运行时自动生成）。
Unicode true

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "nsDialogs.nsh"
!include "FileFunc.nsh"

!define APPNAME    "猛兽派对自动钓鱼"
!define APPVERSION "1.4.2"
!define PUBLISHER  "Autofish"
!define EXENAME    "Autofish.exe"
; PAYLOAD / OUTFILE 可由 makensis 命令行 /D 覆盖，便于在任意机器上构建：
;   makensis /DPAYLOAD=<payload 绝对路径> /DOUTFILE=<输出 exe 路径> installer\AutofishSetup.nsi
!ifndef PAYLOAD
  !define PAYLOAD "payload"
!endif
!ifndef OUTFILE
  !define OUTFILE "Animals_Autofish_v1.4.2.exe"
!endif
!define REGKEY     "Software\Microsoft\Windows\CurrentVersion\Uninstall\Autofish"

; 快捷方式选项（默认都不创建，用户在安装前手动勾选）
Var hDesktopCheck
Var hStartMenuCheck
Var CreateDesktopShortcut
Var CreateStartMenuShortcut
Var KeepUserData
Var hKeepDataCheck
Var ArgOpt

Name "${APPNAME} ${APPVERSION}"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Autofish"
InstallDirRegKey HKCU "${REGKEY}" "InstallLocation"
RequestExecutionLevel user
SetCompressor /SOLID lzma
ShowInstDetails show
ShowUnInstDetails show
BrandingText "${APPNAME} ${APPVERSION}"

!define MUI_ICON   "${PAYLOAD}\Assets\icon.ico"
!define MUI_UNICON "${PAYLOAD}\Assets\icon.ico"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\${EXENAME}"
!define MUI_FINISHPAGE_RUN_TEXT "立即运行 ${APPNAME}"
!define MUI_FINISHPAGE_RUN_NOTCHECKED

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
Page custom ShortcutPageCreate ShortcutPageLeave
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
UninstPage custom un.KeepDataPageCreate un.KeepDataPageLeave
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"

; 静默安装也可用 /DESKTOPSHORTCUT /STARTMENUSHORTCUT 显式创建（默认都不创建）
Function .onInit
  StrCpy $CreateDesktopShortcut "0"
  StrCpy $CreateStartMenuShortcut "0"
  ${GetParameters} $R0
  ${GetOptions} $R0 "/DESKTOPSHORTCUT" $ArgOpt
  ${If} ${Errors}
    StrCpy $CreateDesktopShortcut "0"
  ${Else}
    StrCpy $CreateDesktopShortcut "1"
  ${EndIf}
  ${GetOptions} $R0 "/STARTMENUSHORTCUT" $ArgOpt
  ${If} ${Errors}
    StrCpy $CreateStartMenuShortcut "0"
  ${Else}
    StrCpy $CreateStartMenuShortcut "1"
  ${EndIf}
FunctionEnd

Function ShortcutPageCreate
  !insertmacro MUI_HEADER_TEXT "快捷方式" "请选择是否创建快捷方式（默认都不创建）。"
  nsDialogs::Create 1018
  Pop $0
  ${If} $0 == error
    Abort
  ${EndIf}

  ${NSD_CreateLabel} 0 0 100% 24u "安装程序可以创建以下快捷方式。两项默认都不勾选，请按需选择："
  Pop $0

  ${NSD_CreateCheckbox} 0 34u 100% 12u "创建桌面快捷方式"
  Pop $hDesktopCheck
  ${If} $CreateDesktopShortcut == 1
    ${NSD_Check} $hDesktopCheck
  ${EndIf}

  ${NSD_CreateCheckbox} 0 54u 100% 12u "在开始菜单中显示"
  Pop $hStartMenuCheck
  ${If} $CreateStartMenuShortcut == 1
    ${NSD_Check} $hStartMenuCheck
  ${EndIf}

  nsDialogs::Show
FunctionEnd

Function ShortcutPageLeave
  ${NSD_GetState} $hDesktopCheck $CreateDesktopShortcut
  ${NSD_GetState} $hStartMenuCheck $CreateStartMenuShortcut
FunctionEnd

; 卸载选项：默认保留用户数据；静默卸载可用 /DELETEUSERDATA 改为删除
Function un.onInit
  StrCpy $KeepUserData "1"
  ${GetParameters} $R0
  ${GetOptions} $R0 "/DELETEUSERDATA" $ArgOpt
  ${If} ${Errors}
    StrCpy $KeepUserData "1"
  ${Else}
    StrCpy $KeepUserData "0"
  ${EndIf}
FunctionEnd

Function un.KeepDataPageCreate
  !insertmacro MUI_HEADER_TEXT "卸载选项" "请选择是否保留用户数据。"
  nsDialogs::Create 1018
  Pop $0
  ${If} $0 == error
    Abort
  ${EndIf}

  ${NSD_CreateLabel} 0 0 100% 36u "卸载程序会删除程序文件。请选择是否保留以下用户数据（默认保留）：$\r$\nconfig.json、prefs.json、logs 文件夹、Screenshots 文件夹。"
  Pop $0

  ${NSD_CreateCheckbox} 0 52u 100% 12u "保留用户数据（config.json、prefs.json、logs、Screenshots）"
  Pop $hKeepDataCheck
  ${If} $KeepUserData == 1
    ${NSD_Check} $hKeepDataCheck
  ${EndIf}

  ${NSD_CreateLabel} 0 76u 100% 24u "取消勾选将一并删除上述用户数据，删除后无法恢复。"
  Pop $0

  nsDialogs::Show
FunctionEnd

Function un.KeepDataPageLeave
  ${NSD_GetState} $hKeepDataCheck $KeepUserData
FunctionEnd

; ---------------- 安装 ----------------
Section "主程序（必需）" SecMain
  SectionIn RO

  ; 若程序正在运行，提示先关闭（静默安装时默认继续）
  FindWindow $0 "" "${APPNAME}"
  ${If} $0 <> 0
    MessageBox MB_OKCANCEL|MB_ICONEXCLAMATION \
      "检测到「${APPNAME}」正在运行。$\r$\n请先关闭程序窗口，再点击「确定」继续安装；点击「取消」退出安装。" \
      /SD IDOK IDcancel abort_install
  ${EndIf}

  SetOutPath "$INSTDIR"
  ; payload 内只有程序必需文件：主程序、引擎、onnxruntime、VC 运行时、models、Assets
  File /r "${PAYLOAD}\*.*"

  ; 快捷方式（默认关闭，按用户在安装前的勾选创建）
  ${If} $CreateStartMenuShortcut == 1
    CreateDirectory "$SMPROGRAMS\${APPNAME}"
    CreateShortCut "$SMPROGRAMS\${APPNAME}\${APPNAME}.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\Assets\icon.ico" 0
    CreateShortCut "$SMPROGRAMS\${APPNAME}\卸载 ${APPNAME}.lnk" "$INSTDIR\uninstall.exe" "" "$INSTDIR\Assets\icon.ico" 0
  ${EndIf}
  ${If} $CreateDesktopShortcut == 1
    CreateShortCut "$DESKTOP\${APPNAME}.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\Assets\icon.ico" 0
  ${EndIf}

  ; 卸载信息（当前用户，无需管理员）
  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr HKCU "${REGKEY}" "DisplayName"     "${APPNAME}"
  WriteRegStr HKCU "${REGKEY}" "DisplayVersion"  "${APPVERSION}"
  WriteRegStr HKCU "${REGKEY}" "Publisher"       "${PUBLISHER}"
  WriteRegStr HKCU "${REGKEY}" "DisplayIcon"     "$INSTDIR\Assets\icon.ico"
  WriteRegStr HKCU "${REGKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${REGKEY}" "UninstallString" "$\"$INSTDIR\uninstall.exe$\""
  WriteRegStr HKCU "${REGKEY}" "QuietUninstallString" "$\"$INSTDIR\uninstall.exe$\" /S"
  WriteRegDWORD HKCU "${REGKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${REGKEY}" "NoRepair" 1

  Goto done
abort_install:
  Abort "安装已取消。"
done:
SectionEnd

; ---------------- 卸载 ----------------
Section "Uninstall"
  ; 删除全部程序文件（框架依赖版文件较多）；用户数据按卸载页勾选结果
  ; （默认保留）决定是否保留：config.json / prefs.json / logs / Screenshots / 自检日志。
  FindFirst $0 $1 "$INSTDIR\*.*"
  UninstLoop:
    StrCmp $1 "" UninstDone
    StrCmp $1 "." UninstNext
    StrCmp $1 ".." UninstNext
    StrCmp $1 "uninstall.exe" UninstNext
    ${If} $KeepUserData == 1
      StrCmp $1 "config.json" UninstNext
      StrCmp $1 "prefs.json" UninstNext
      StrCmp $1 "logs" UninstNext
      StrCmp $1 "Screenshots" UninstNext
      StrCmp $1 "autofish_selftest.log" UninstNext
      StrCmp $1 "autofish_dialog.log" UninstNext
    ${EndIf}
    IfFileExists "$INSTDIR\$1\*.*" 0 UninstDelFile
      RMDir /r "$INSTDIR\$1"
      Goto UninstNext
    UninstDelFile:
      Delete "$INSTDIR\$1"
    UninstNext:
      FindNext $0 $1
      Goto UninstLoop
  UninstDone:
    FindClose $0
    Delete "$INSTDIR\uninstall.exe"
    ; 若目录内仍有用户数据则保留该目录
    RMDir "$INSTDIR"

    Delete "$SMPROGRAMS\${APPNAME}\${APPNAME}.lnk"
    Delete "$SMPROGRAMS\${APPNAME}\卸载 ${APPNAME}.lnk"
    RMDir "$SMPROGRAMS\${APPNAME}"
    Delete "$DESKTOP\${APPNAME}.lnk"

    DeleteRegKey HKCU "${REGKEY}"
SectionEnd
