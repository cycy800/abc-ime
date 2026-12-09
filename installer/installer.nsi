; AbcIme installer - 智能 ABC 复刻输入法 (x64 TSF)
; Build: makensis installer.nsi  (from ime/ directory)
; NOTE: NSIS stub is 32-bit. regsvr32 MUST be called via Sysnative so the
;       real 64-bit one loads the x64 DLL; registry access must SetRegView 64.
Unicode true
ManifestDPIAware true
!include "LogicLib.nsh"
!include "x64.nsh"

!define APPNAME "智能ABC风格输入法"
!define APPVER "2.0.0.0"
!define CLSID_S "{6C1F3A20-9E4B-4D71-8A55-2B7D0E1C4F90}"
!define PROF_S "{A2E75C10-3B6F-4A28-9D41-7C0E5B8F1D62}"
!define REGKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\AbcIme"

; D1：安装包自身也带版本资源，与 DLL 的 VERSIONINFO 2.0.0.0 保持一致
VIProductVersion "2.0.0.0"
VIAddVersionKey "ProductName"     "${APPNAME}"
VIAddVersionKey "FileDescription" "智能ABC风格输入法 安装程序"
VIAddVersionKey "FileVersion"     "2.0.0.0"
VIAddVersionKey "ProductVersion"  "2.0.0.0"
VIAddVersionKey "CompanyName"     "AbcIme Project"
VIAddVersionKey "LegalCopyright"  "Copyright (C) 2026"

Name "${APPNAME} ${APPVER}"
OutFile "智能ABC风格输入法-安装包.exe"
InstallDir "$PROGRAMFILES64\AbcIme"
InstallDirRegKey HKLM "Software\AbcIme" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma

Function .onInit
  SetRegView 64
FunctionEnd

Page directory
Page instfiles
UninstPage uninstConfirm
UninstPage instfiles

; ============ 安装 ============
Section "Install"
  ; --- 清理 v1.0.0 32位视图残留（旧包把卸载键写进了 Wow6432Node） ---
  SetRegView 32
  ReadRegStr $0 HKLM "${REGKEY}" "UninstallString"
  ${If} $0 != ""
    DetailPrint "检测到旧版本，先卸载..."
    ExecWait '$0 /S _?=$INSTDIR'
    DeleteRegKey HKLM "${REGKEY}"
    DeleteRegKey HKLM "Software\AbcIme"
  ${EndIf}
  ; 64 位视图里的旧版同样处理
  SetRegView 64
  ReadRegStr $0 HKLM "${REGKEY}" "UninstallString"
  ${If} $0 != ""
    DetailPrint "检测到旧版本，先卸载..."
    ExecWait '$0 /S _?=$INSTDIR'
    DeleteRegKey HKLM "${REGKEY}"
    DeleteRegKey HKLM "Software\AbcIme"
  ${EndIf}

  ; --- 复制文件 ---
  SetOutPath "$INSTDIR"
  ; 旧 DLL 正被 ctfmon 等进程加载时无法覆盖——先试删，删不掉就给出明确指引，
  ; 避免出现「注册是新键、文件是旧 DLL」的半套安装。
  Delete "$INSTDIR\abc_ime.dll"
  Delete "$INSTDIR\abc_ime32.dll"
  IfFileExists "$INSTDIR\abc_ime.dll" 0 dll_free
    MessageBox MB_ICONEXCLAMATION|MB_OK "输入法 DLL 正被系统使用，无法替换。$\n$\n请先注销 Windows 并重新登录（登录后先不要切换到本输入法），然后立即重新运行本安装程序即可完成升级。"
    Abort
  dll_free:
  IfFileExists "$INSTDIR\abc_ime32.dll" 0 dll32_free
    MessageBox MB_ICONEXCLAMATION|MB_OK "32 位输入法 DLL 正被系统使用（WPS 等 32 位程序占用了它）。$\n$\n请先关闭 WPS、注销 Windows 并重新登录，然后立即重新运行本安装程序。"
    Abort
  dll32_free:
  File "abc_ime.dll"
  File "abc_ime32.dll"
  File /r /x "*.bak-*" "data"
  File /r "skins"
  WriteUninstaller "$INSTDIR\uninstall.exe"

  ; --- 注册 COM + TSF（64 位进程用 Sysnative 绕过 WOW64 重定向） ---
  ; 32 位应用（WPS 是 32 位）只能加载 32 位 TIP DLL，必须两套都注册；
  ; 注册表由被调用的 regsvr32 自身位数决定写入 64 位视图还是 WOW6432Node，天然分开。
  ${If} ${RunningX64}
    DetailPrint "正在注册输入法（64 位）..."
    ; /s 静默：取消 regsvr32「注册成功」弹窗（爸爸 2026-11-16）；注册是否成功仍由下方
    ; 88-101 行的两项校验提示（保留"不成功"提示，不静默）。
    ExecWait '"$WINDIR\Sysnative\regsvr32.exe" /s "$INSTDIR\abc_ime.dll"' $2
    ${If} $2 != 0
      MessageBox MB_ICONEXCLAMATION|MB_OK "64 位注册失败（regsvr32 退出码 $2）。$\n请以管理员身份重新运行安装程序。"
    ${EndIf}
    DetailPrint "正在注册输入法（32 位，供 WPS 等 32 位程序使用）..."
    ExecWait '"$WINDIR\SysWOW64\regsvr32.exe" /s "$INSTDIR\abc_ime32.dll"' $2
    ${If} $2 != 0
      MessageBox MB_ICONEXCLAMATION|MB_OK "32 位注册失败（regsvr32 退出码 $2）。$\n请确认 abc_ime32.dll 未被 WPS 等程序占用后重试。"
    ${EndIf}
  ${Else}
    MessageBox MB_ICONSTOP|MB_OK "本输入法仅支持 64 位 Windows 10/11。"
    Abort
  ${EndIf}
  ; 校验 1：COM 注册项（64 位视图）
  ReadRegStr $0 HKCR "CLSID\${CLSID_S}\InprocServer32" ""
  ${If} $0 == ""
    MessageBox MB_ICONEXCLAMATION|MB_OK "注册似乎未成功（未找到 64 位 COM 注册项）。$\n请确认以管理员身份运行安装程序。"
  ${EndIf}
  ; 校验 2：语言配置文件（HKLM 全机注册）
  ; 注意：Enable 是 REG_DWORD，必须用 ReadRegDWORD 数值读取；
  ; ReadRegStr 读 DWORD 的字符串格式不可靠（曾造成成功安装也弹「未写入」的误报）。
  ReadRegDWORD $1 HKLM "SOFTWARE\Microsoft\CTF\TIP\${CLSID_S}\LanguageProfile\0x00000804\${PROF_S}" "Enable"
  ${If} $1 != 1
    ReadRegDWORD $1 HKCU "SOFTWARE\Microsoft\CTF\TIP\${CLSID_S}\LanguageProfile\0x00000804\${PROF_S}" "Enable"
  ${EndIf}
  ${If} $1 != 1
    MessageBox MB_ICONEXCLAMATION|MB_OK "提示：语言配置文件未写入（HKLM/HKCU 均未找到）。$\n请截图此窗口连同 regsvr32 的弹窗一起反馈。"
  ${EndIf}

  ; --- 记录安装目录 + 控制面板卸载项（64 位视图） ---
  WriteRegStr HKLM "Software\AbcIme" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "${REGKEY}" "DisplayName" "${APPNAME}"
  WriteRegStr HKLM "${REGKEY}" "DisplayVersion" "${APPVER}"
  WriteRegStr HKLM "${REGKEY}" "Publisher" "Home rebuild project"
  WriteRegStr HKLM "${REGKEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegDWORD HKLM "${REGKEY}" "NoModify" 1
  WriteRegDWORD HKLM "${REGKEY}" "NoRepair" 1
  WriteRegStr HKLM "${REGKEY}" "DisplayIcon" "$INSTDIR\abc_ime.dll"
SectionEnd

; ============ 卸载 ============
Section "Uninstall"
  SetRegView 64
  ; --- 爸爸 2026-11-16：先杀死占用 64 位 DLL 的 TSF 宿主线程（ctfmon），再解除注册、
  ;     删文件。ctfmon 加载着 abc_ime.dll，不杀它 regsvr32 /u 与 Delete 会因文件
  ;     句柄占用而失败。注意：32 位 NSIS stub 直接跑 System32\taskkill 会被 WoW64
  ;     重定向到 32 位版、杀不了 64 位 ctfmon，必须走 Sysnative 调 64 位 taskkill
  ;     （与下方 regsvr32 走 Sysnative 同理）。Sysnative 仅 64 位系统存在，故杀线程
  ;     与注销一并放进 RunningX64 守卫。ctfmon 是系统托管进程，杀后自动重启，安全；
  ;     taskkill 找不到进程时静默返回，不阻塞卸载。
  ${If} ${RunningX64}
    DetailPrint "正在结束占用 64 位输入法的宿主进程（ctfmon）..."
    ExecWait '"$WINDIR\Sysnative\taskkill.exe" /F /IM ctfmon.exe'
    Sleep 1000
    ; --- 解除 DLL 注册（COM + TSF 语言配置，静默 /s，对应 DllUnregisterServer） ---
    DetailPrint "正在注销输入法（64 位）..."
    ExecWait '"$WINDIR\Sysnative\regsvr32.exe" /u /s "$INSTDIR\abc_ime.dll"'
    DetailPrint "正在注销输入法（32 位）..."
    ExecWait '"$WINDIR\SysWOW64\regsvr32.exe" /u /s "$INSTDIR\abc_ime32.dll"'
  ${EndIf}
  Delete "$INSTDIR\abc_ime.dll"
  Delete "$INSTDIR\abc_ime32.dll"
  RMDir /r "$INSTDIR\data"
  RMDir /r "$INSTDIR\skins"
  Delete "$INSTDIR\install.bat"
  Delete "$INSTDIR\uninstall.bat"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  DeleteRegKey HKLM "${REGKEY}"
  DeleteRegKey HKLM "Software\AbcIme"
  ; --- 兜底：删 DllRegisterServer 写的注册键（regsvr32 /u 正常会删，这里补刀防残留）。
  ;     与 abc_tip.cpp DllRegisterServer 写的键一一对应：HKCR\CLSID、HKLM+HKCU 的
  ;     CTF\TIP\{CLSID}（含 LanguageProfile\...\{PROF}，随父键递归删除）。
  DeleteRegKey HKCR "CLSID\${CLSID_S}"
  DeleteRegKey HKLM "SOFTWARE\Microsoft\CTF\TIP\${CLSID_S}"
  DeleteRegKey HKCU "SOFTWARE\Microsoft\CTF\TIP\${CLSID_S}"
  MessageBox MB_ICONINFORMATION|MB_OK "卸载完成。如输入法列表仍有残留，注销或重启系统后消失。" /SD IDOK
SectionEnd

Function .onInstSuccess
  ; 爸爸 2026-11-16：把「安装完成 + 现在查看安装目录？」改成「安装成功」提示。
  MessageBox MB_ICONINFORMATION|MB_OK "安装成功。$\n$\n输入法已注册为「智能ABC风格输入法」，可用 Win+空格 或任务栏语言菜单切换。$\n若列表中未出现，请注销重新登录（或重启 ctfmon）后再试。" /SD IDOK
FunctionEnd
