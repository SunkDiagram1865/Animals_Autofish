; 猛兽派对自动钓鱼 —— NSIS 安装包脚本
; 只打包程序运行必需文件；不含日志文件(夹)与配置文件（首次运行时自动生成）。
Unicode true

!include "MUI2.nsh"
!include "LogicLib.nsh"

!define APPNAME    "猛兽派对自动钓鱼"
!define APPVERSION "1.3.5"
!define PUBLISHER  "Autofish"
!define EXENAME    "Autofish.exe"
; PAYLOAD / OUTFILE 可由 makensis 命令行 /D 覆盖，便于在任意机器上构建：
;   makensis /DPAYLOAD=<payload 绝对路径> /DOUTFILE=<输出 exe 路径> installer\AutofishSetup.nsi
!ifndef PAYLOAD
  !define PAYLOAD "payload"
!endif
!ifndef OUTFILE
  !define OUTFILE "Animals_Autofish_v1.3.5.exe"
!endif
!define REGKEY     "Software\Microsoft\Windows\CurrentVersion\Uninstall\Autofish"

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
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"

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

  ; 快捷方式
  CreateDirectory "$SMPROGRAMS\${APPNAME}"
  CreateShortCut "$SMPROGRAMS\${APPNAME}\${APPNAME}.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\Assets\icon.ico" 0
  CreateShortCut "$SMPROGRAMS\${APPNAME}\卸载 ${APPNAME}.lnk" "$INSTDIR\uninstall.exe" "" "$INSTDIR\Assets\icon.ico" 0
  CreateShortCut "$DESKTOP\${APPNAME}.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\Assets\icon.ico" 0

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
  ; 只删除程序文件，保留用户数据（config.json / prefs.json / logs）
  Delete "$INSTDIR\${EXENAME}"
  Delete "$INSTDIR\AutofishEngine.exe"
  Delete "$INSTDIR\onnxruntime.dll"
  Delete "$INSTDIR\concrt140.dll"
  Delete "$INSTDIR\msvcp140.dll"
  Delete "$INSTDIR\msvcp140_1.dll"
  Delete "$INSTDIR\msvcp140_2.dll"
  Delete "$INSTDIR\msvcp140_atomic_wait.dll"
  Delete "$INSTDIR\msvcp140_codecvt_ids.dll"
  Delete "$INSTDIR\vcruntime140.dll"
  Delete "$INSTDIR\vcruntime140_1.dll"
  Delete "$INSTDIR\vcruntime140_threads.dll"
  Delete "$INSTDIR\Assets\icon.ico"
  Delete "$INSTDIR\Assets\tension_bg.jpg"
  Delete "$INSTDIR\Assets\extend_dialog.jpg"
  Delete "$INSTDIR\models\ch_PP-OCRv4_det_infer.onnx"
  Delete "$INSTDIR\models\ch_PP-OCRv4_rec_infer.onnx"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR\Assets"
  RMDir "$INSTDIR\models"
  ; 若目录内仍有用户数据则保留该目录
  RMDir "$INSTDIR"

  Delete "$SMPROGRAMS\${APPNAME}\${APPNAME}.lnk"
  Delete "$SMPROGRAMS\${APPNAME}\卸载 ${APPNAME}.lnk"
  RMDir "$SMPROGRAMS\${APPNAME}"
  Delete "$DESKTOP\${APPNAME}.lnk"

  DeleteRegKey HKCU "${REGKEY}"
SectionEnd
