// combo_test.cpp — 用户 2026-12-07 15:34 反馈问题真机复现宿主（隔离桌面）
//  1) Shift+. 应输出中文书名号》  2) 候选态回退/空格  3) s3x 翻页选"失效"
// 编译：g++ -std=c++17 -O2 -mwindows -static combo_test.cpp -o combo_test.exe -luuid -lole32
#include <windows.h>
#include <msctf.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

static const CLSID CLSID_AbcIme   = {0x6C1F3A20,0x9E4B,0x4D71,{0x8A,0x55,0x2B,0x7D,0x0E,0x1C,0x4F,0x90}};
static const GUID  GUID_AbcProfile = {0xa2e75c10,0x3b6f,0x4a28,{0x9d,0x41,0x7c,0x0e,0x5b,0x8f,0x1d,0x62}};
static const LANGID LANG_ZH_CN = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
static std::ofstream g_out;
static void log(const std::string& s){ g_out << s << "\n"; g_out.flush(); }

static bool ActivateSmartAbc(){
  if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return false;
  bool ok=false; ITfInputProcessorProfiles* p=NULL;
  if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles,NULL,CLSCTX_INPROC_SERVER,
                                 IID_ITfInputProcessorProfiles,(void**)&p)) && p){
    if (SUCCEEDED(p->ActivateLanguageProfile(CLSID_AbcIme,LANG_ZH_CN,GUID_AbcProfile))){
      LANGID al=0; GUID ag;
      if (SUCCEEDED(p->GetActiveLanguageProfile(CLSID_AbcIme,&al,&ag))&&IsEqualGUID(ag,GUID_AbcProfile)) ok=true;
    }
    p->Release();
  }
  CoUninitialize(); return ok;
}
// 2026-12-07 根因：ActivateLanguageProfile 是 per-thread，只激活本线程（combo_test），
// 不能跨进程激活 notepad 的输入法——notepad 一直用系统默认输入法（QQ 拼音）。
// 必须把中文默认输入法设为 SmartABC，并在启动 notepad 前调用，新 notepad 才继承 SmartABC。
static bool SetAbcDefault(){
  bool ok=false;
  if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return false;
  ITfInputProcessorProfiles* p=NULL;
  if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles,NULL,CLSCTX_INPROC_SERVER,
                                 IID_ITfInputProcessorProfiles,(void**)&p)) && p){
    ok = SUCCEEDED(p->SetDefaultLanguageProfile(LANG_ZH_CN, CLSID_AbcIme, GUID_AbcProfile));
    p->Release();
  }
  CoUninitialize(); return ok;
}
static void pump(DWORD ms){ DWORD e=GetTickCount()+ms; while(GetTickCount()<e){ MSG m; while(PeekMessageW(&m,NULL,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);} Sleep(4);} }
static void tap(WORD vk){ INPUT in={}; in.type=INPUT_KEYBOARD; in.ki.wVk=vk; SendInput(1,&in,sizeof(in)); pump(28); in.ki.dwFlags=KEYEVENTF_KEYUP; SendInput(1,&in,sizeof(in)); pump(40); }
static void type_ascii(const char* s){ for(const char* p=s;*p;++p) tap((WORD)std::toupper((unsigned char)*p)); }
static void chord(WORD mod, WORD key){
  INPUT in={}; in.type=INPUT_KEYBOARD;
  in.ki.wVk=mod; in.ki.dwFlags=0; SendInput(1,&in,sizeof(in)); pump(20);
  in.ki.wVk=key; in.ki.dwFlags=0; SendInput(1,&in,sizeof(in)); pump(25);
  in.ki.dwFlags=KEYEVENTF_KEYUP; SendInput(1,&in,sizeof(in)); pump(25);
  in.ki.wVk=mod; in.ki.dwFlags=KEYEVENTF_KEYUP; SendInput(1,&in,sizeof(in)); pump(40);
}
static std::string utf8(const std::wstring& w){ int n=WideCharToMultiByte(CP_UTF8,0,w.c_str(),(int)w.size(),NULL,0,NULL,NULL); std::string s(n,'\0'); WideCharToMultiByte(CP_UTF8,0,w.c_str(),(int)w.size(),&s[0],n,NULL,NULL); return s; }
// 直读编辑控件文本（替代剪贴板读回）：跨进程对 EDIT/RICHEDIT 用 WM_GETTEXT 生效，
// 不受 IME 残留态吞 Ctrl+A/C 影响，避免读到上次剪贴板残留。
static std::string readEditText(HWND ed){
  if(!ed) return "<no-edit>";
  wchar_t buf[8192]; int n=GetWindowTextW(ed,buf,8191);
  if(n<=0){ // 兜底：SendMessage WM_GETTEXT
    n=(int)SendMessageW(ed,WM_GETTEXT,8191,(LPARAM)buf);
  }
  buf[n>0?n:0]=0; return utf8(std::wstring(buf));
}
static std::string lower(std::string s){ for(auto& c:s) c=(char)std::tolower((unsigned char)c); return s; }
static std::string baseName(const char* exe){ std::string s=exe; size_t p=s.find_last_of("\\/"); if(p!=std::string::npos)s=s.substr(p+1); size_t d=s.find_last_of('.'); if(d!=std::string::npos)s=s.substr(0,d); return lower(s); }
// 2026-12-07 诊断：枚举进程加载的 abc 模块（含路径），确认被测 notepad 用的是哪个部署目录。
// CreateToolhelp32Snapshot 对刚启动的 UWP notepad 常 snap-fail，改用 EnumProcessModules + 重试。
static std::string enumAbcModules(DWORD pid){
  std::string out;
  for(int attempt=0; attempt<5 && out.empty(); ++attempt){
    HANDLE h=OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ,FALSE,pid);
    if(!h){ out="(open-fail)"; break; }
    HMODULE mods[2048]; DWORD needed=0;
    if(EnumProcessModules(h,mods,sizeof(mods),&needed)){
      int cnt=(int)(needed/sizeof(HMODULE)); if(cnt>2048)cnt=2048;
      for(int i=0;i<cnt;++i){
        wchar_t mp[MAX_PATH*2]={};
        if(GetModuleFileNameExW(h,mods[i],mp,MAX_PATH*2)){
          std::wstring m=mp;
          if(m.find(L"abc")!=std::wstring::npos){ out += utf8(m); out += "; "; }
        }
      }
    } else {
      if(attempt==4) out="(enum-fail)";
    }
    CloseHandle(h);
    if(out.empty()) Sleep(200);
  }
  return out.empty()?"(none)":out;
}
static DWORD sessionOf(DWORD pid){
  HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid); if(!h)return 0;
  DWORD sid=0; if(!ProcessIdToSessionId(pid,&sid)) sid=0; CloseHandle(h); return sid;
}
static std::string procName(DWORD pid){
  HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid); if(!h) return "";
  wchar_t buf[MAX_PATH]; DWORD sz=MAX_PATH; std::string name;
  if (QueryFullProcessImageNameW(h,0,buf,&sz)) name=utf8(std::wstring(buf,sz));
  CloseHandle(h); size_t p=name.find_last_of("\\/"); if(p!=std::string::npos)name=name.substr(p+1);
  size_t d=name.find_last_of('.'); if(d!=std::string::npos)name=name.substr(0,d); return lower(name);
}
static bool editClass(const wchar_t* cls){ std::wstring cs=cls;
  return (cs==L"EDIT"||cs==L"RICHEDIT"||cs==L"RICHEDIT50W"||cs==L"RichEditD2DPT"||cs==L"RichEditD20W"
    ||cs.find(L"bosa_sdm")!=std::wstring::npos||cs.find(L"Microsoft Office Word")!=std::wstring::npos); }
static BOOL CALLBACK enumFindEdit(HWND c, LPARAM lp){ wchar_t cls[64]={}; GetClassNameW(c,cls,63); if(editClass(cls)){ *(HWND*)lp=c; return FALSE; } return TRUE; }
static HWND g_foundWin=NULL; static std::string g_wantProc;
static BOOL CALLBACK enumByProc(HWND h, LPARAM){
  DWORD wp=0; GetWindowThreadProcessId(h,&wp);
  if (IsWindowVisible(h)&&procName(wp)==g_wantProc){
    wchar_t cls[64]={}; GetClassNameW(h,cls,63);
    HWND ed=NULL; EnumChildWindows(h,enumFindEdit,(LPARAM)&ed);
    if (ed){ g_foundWin=h; return FALSE; }
  } return TRUE;
}
static HWND g_lastHwnd=NULL; static DWORD g_lastPid=0;
static HWND launchWait(const char* exe, const char* args, DWORD timeoutMs){
  SHELLEXECUTEINFOA sei={}; sei.cbSize=sizeof(sei); sei.fMask=SEE_MASK_NOCLOSEPROCESS; sei.lpVerb="open";
  sei.lpFile=exe; sei.lpParameters=args; sei.nShow=SW_SHOWNORMAL;
  if (!ShellExecuteExA(&sei)){ log("  ShellExecuteEx err="+std::to_string(GetLastError())); return NULL; }
  DWORD pid=0; if(sei.hProcess){ pid=GetProcessId(sei.hProcess); CloseHandle(sei.hProcess); }
  g_lastPid=pid; g_wantProc=baseName(exe);
  DWORD start=GetTickCount(); g_foundWin=NULL;
  while(GetTickCount()-start<timeoutMs){ g_foundWin=NULL; EnumWindows(enumByProc,0); if(g_foundWin)break; pump(250); }
  g_lastHwnd=g_foundWin; if(!g_foundWin) log("  no window ["+g_wantProc+"]");
  return g_foundWin;
}
static BOOL CALLBACK enumByProcAlive(HWND h, LPARAM lp){ DWORD wp=0; GetWindowThreadProcessId(h,&wp); if(wp==(DWORD)lp&&IsWindowVisible(h)){ *(BOOL*)lp=TRUE; return FALSE; } return TRUE; }
static void waitWindowGone(DWORD pid, DWORD timeoutMs){ if(!pid)return; DWORD s=GetTickCount(); while(GetTickCount()-s<timeoutMs){ bool alive=false; EnumWindows(enumByProcAlive,(LPARAM)&alive); if(!alive)break; pump(200);} }
static HWND g_editHwnd=NULL;
static bool findEditable(HWND h){ g_editHwnd=NULL; EnumChildWindows(h,enumFindEdit,(LPARAM)&g_editHwnd); return g_editHwnd!=NULL; }
static void clickCenter(HWND h){ RECT r; GetClientRect(h,&r); POINT pt={(r.right-r.left)/2,(r.bottom-r.top)/2}; ClientToScreen(h,&pt); SetCursorPos(pt.x,pt.y); pump(50); INPUT in={}; in.type=INPUT_MOUSE; in.mi.dwFlags=MOUSEEVENTF_LEFTDOWN; SendInput(1,&in,sizeof(in)); pump(40); in.mi.dwFlags=MOUSEEVENTF_LEFTUP; SendInput(1,&in,sizeof(in)); pump(60); }

// 清理残留进程
static void cleanupProc(const char* name){
  std::string want=baseName(name); HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
  if(snap==INVALID_HANDLE_VALUE)return; PROCESSENTRY32W pe; pe.dwSize=sizeof(pe);
  if(Process32FirstW(snap,&pe)){ do{ std::string exe=lower(utf8(pe.szExeFile)); size_t d=exe.find_last_of('.'); if(d!=std::string::npos)exe=exe.substr(0,d); if(exe==want){ HANDLE h=OpenProcess(PROCESS_TERMINATE,FALSE,pe.th32ProcessID); if(h){TerminateProcess(h,0);CloseHandle(h);} } }while(Process32NextW(snap,&pe)); }
  CloseHandle(snap); pump(400);
}

// 测试目标程序：从环境变量 ABC_IME_TEST_TARGET 读取，缺省回退到系统默认 notepad.exe。
// 不再硬编码任何用户机器的绝对路径（历史 bug：曾写死某用户目录下的 notepad.exe）。
static const char* testTargetExe(){
  const char* p=GetEnvironmentVariableA("ABC_IME_TEST_TARGET",NULL);
  return (p && p[0]) ? p : "notepad.exe";
}
// 启动 notepad + 激活 IME + 聚焦，返回编辑控件
static HWND startNotepad(){
  HWND hwnd=launchWait(testTargetExe(),NULL,15000);
  if(!hwnd) return NULL;
  DWORD fgT=GetWindowThreadProcessId(GetForegroundWindow(),NULL), myT=GetCurrentThreadId();
  AttachThreadInput(myT,fgT,TRUE); SetForegroundWindow(hwnd); SetFocus(hwnd); AttachThreadInput(myT,fgT,FALSE);
  pump(600);
  HWND ed=NULL; if(findEditable(hwnd))ed=g_editHwnd; else ed=hwnd;
  DWORD edT=GetWindowThreadProcessId(ed,NULL);
  if(edT){ AttachThreadInput(myT,edT,TRUE); SetForegroundWindow(hwnd); SetFocus(ed); AttachThreadInput(myT,edT,FALSE); }
  clickCenter(ed); pump(300);
  bool ime = ActivateSmartAbc(); pump(300);
  log("  IME_SELECTED="+std::string(ime?"SmartABC":"FAILED"));
  SetForegroundWindow(hwnd);
  if(edT){ AttachThreadInput(myT,edT,TRUE); SetFocus(ed); AttachThreadInput(myT,edT,FALSE); }
  clickCenter(ed);
  tap(VK_ESCAPE); pump(200);   // 仅清 IME 编码态；文档清空交给 main 的第一个 clearDoc()（EM_REPLACESEL 直清，绕过 IME）
  return ed;
}
// 清文档（每 CASE 前）：2026-12-07 修复——
//  1) 先 3×ESC 清 IME 编码/候选态（实测 ESC 能把 code 清回 []，见轨迹 CASE4 起点 code=[]）；
//  2) 清文档改用窗口消息 EM_SETSEL+EM_REPLACESEL 直清编辑控件，**绕过 IME**——
//     键盘 Ctrl+A 会被 IME 吞成 'a'（AppendCode c=a，见轨迹 clearDoc 处），
//     既不清文档、又污染 code 成前缀，导致 CASE 间残留累积（a→anihao→as3x→ajintian...）。
static void clearDoc(){
  for(int i=0;i<3;++i){ tap(VK_ESCAPE); pump(60); }   // 清 IME 编码/候选态 → code=[]
  if(g_editHwnd){                                     // 直清文档，不经过键盘/IME
    SendMessageW(g_editHwnd, EM_SETSEL, 0, -1);
    SendMessageW(g_editHwnd, EM_REPLACESEL, TRUE, (LPARAM)L"");
  }
  pump(150);
}
static void endProc(){ if(g_lastPid){ HANDLE hp=OpenProcess(PROCESS_TERMINATE,FALSE,g_lastPid); if(hp){TerminateProcess(hp,0);CloseHandle(hp);} } pump(800); }

int main(){
  g_out.open("combo_test_result.txt", std::ios::binary | std::ios::trunc);
  log("START");
  // 2026-12-07：启动 notepad 前把中文默认输入法设为 SmartABC，notepad 才会继承 SmartABC
  // （ActivateLanguageProfile 是 per-thread，不能跨进程激活 notepad）。
  log("SetAbcDefault="+std::string(SetAbcDefault()?"OK":"FAIL"));
  cleanupProc("notepad");
  HWND ed = startNotepad();
  if(!ed){ log("LAUNCH_FAIL"); return 1; }
  log("notepad ready edit=0x"+std::to_string((unsigned)(ULONG_PTR)ed));
  // 2026-12-07 诊断：记录 combo_test 自身会话 + 被测 notepad 的会话与 abc 模块，
  // 确认 combo_test 跑在主桌面还是隔离桌面、notepad 加载的是哪个部署目录的 DLL。
  log("self pid="+std::to_string((DWORD)GetCurrentProcessId())+
      " session="+std::to_string(sessionOf(GetCurrentProcessId())));
  // 记录 notepad 窗口/编辑框/前台窗口分别属于哪个进程——UWP notepad 的
  // ShellExecuteEx PID 与真实窗口进程可能不同，必须记录 ed/前台的实际 PID。
  DWORD edPid=0, edTid=0; if(ed){ edTid=GetWindowThreadProcessId(ed,&edPid); }
  HWND fg=GetForegroundWindow(); DWORD fgPid=0, fgTid=0; if(fg){ fgTid=GetWindowThreadProcessId(fg,&fgPid); }
  log("ed pid="+std::to_string(edPid)+" tid="+std::to_string(edTid)+
      " session="+std::to_string(sessionOf(edPid))+
      " abcmods=["+enumAbcModules(edPid)+"]");
  log("fg pid="+std::to_string(fgPid)+" tid="+std::to_string(fgTid)+
      " session="+std::to_string(sessionOf(fgPid)));
  log("shell pid="+std::to_string(g_lastPid)+" session="+std::to_string(sessionOf(g_lastPid))+
      " abcmods=["+enumAbcModules(g_lastPid)+"]");

  // ---- 用例1: Shift+. 期望 》（修复验证）----
  clearDoc();
  log("===== CASE1 Shift+. -> 期望 》 =====");
  // 注意：不能 tap(LSHIFT)——tap 是"按下即松"，单独按 Shift 会触发 ToggleChinese 切中英，
  // 且 . 按下时 Shift 已松开。必须用 chord 保持 Shift 按住再按 .。
  chord(VK_LSHIFT, VK_OEM_PERIOD); pump(200);
  std::string r1 = readEditText(ed);
  log("  got=["+r1+"]  "+((r1=="》")?"OK":"FAIL"));

  // ---- 用例2: 基础输入验证（确认 IME 工作）----
  clearDoc();
  log("===== CASE2 基础 nihao -> 你好 =====");
  type_ascii("nihao"); pump(150);
  tap(VK_SPACE); pump(250);
  tap((WORD)'1'); pump(300);
  std::string r2 = readEditText(ed);
  log("  got=["+r2+"]  "+((r2=="你好")?"OK":"FAIL"));

  // ---- 用例3: s3x 候选 -> 回退（复现"屏幕无字母、回退无效"）----
  clearDoc();
  log("===== CASE3 s3x 候选 -> 回退 =====");
  type_ascii("s3x"); pump(150);
  tap(VK_SPACE); pump(300);
  tap(VK_BACK); pump(200);
  std::string r3a = readEditText(ed);
  log("  回退1 got=["+r3a+"]");
  tap(VK_BACK); pump(200);
  std::string r3b = readEditText(ed);
  log("  回退2 got=["+r3b+"]");

  // ---- 用例4: s3x 翻页选失效 ----
  clearDoc();
  log("===== CASE4 s3x 候选 -> 翻页 -> 选失效 =====");
  type_ascii("s3x"); pump(150);
  tap(VK_SPACE); pump(300);
  for(int i=0;i<7;++i){ tap(VK_OEM_PLUS); pump(120); }
  tap((WORD)'6'); pump(300);
  std::string r4 = readEditText(ed);
  log("  got=["+r4+"]  "+((r4=="失效")?"OK":"FAIL"));

  // ---- 用例5: 长句 ----
  clearDoc();
  log("===== CASE5 长句 jintiantamenyaoquxuexiao =====");
  type_ascii("jintiantamenyaoquxuexiao"); pump(150);
  tap(VK_SPACE); pump(300);
  tap((WORD)'1'); pump(300);
  std::string r5 = readEditText(ed);
  log("  got=["+r5+"]  "+((r5=="今天他们要去学校")?"OK":"FAIL"));

  // ---- 用例6: 提交后退格应删字（code 空时退格放行给应用）----
  // 2026-12-07 对话框真机：退格删不掉字。根因=运行 DLL（deploy8 旧版）在 code=0
  // 仍吞退格做 DeleteLastCode（空操作），不放行给应用。本用例验证 deploy10 已修复。
  clearDoc();
  log("===== CASE6 提交后(你好)退格删'好' =====");
  type_ascii("nihao"); pump(150);
  tap(VK_SPACE); pump(250);
  tap((WORD)'1'); pump(300);
  std::string r6a = readEditText(ed);
  log("  提交后 doc=["+r6a+"]");
  tap(VK_BACK); pump(200);
  std::string r6b = readEditText(ed);
  log("  退格后 doc=["+r6b+"]  "+((r6b=="你")?"OK":"FAIL"));

  // ---- 用例7: Alt 单独按下不应产生任何字符 ----
  // 2026-12-07 对话框真机：按 Alt 冒出一个 'v'。根因=运行 DLL 把 Alt 劫持成字母。
  // 本用例验证 deploy10：Alt 应被 IsPassThroughKey 放行，不吞、不产字符。
  clearDoc();
  log("===== CASE7 Alt 不产生字符 =====");
  tap(VK_MENU); pump(200);
  std::string r7 = readEditText(ed);
  log("  Alt后 doc=["+r7+"]  "+((r7.empty())?"OK":"FAIL"));

  endProc();
  // 拷贝 IME 诊断日志供状态机分析（DLL 已改为 %TEMP%\AbcIme\ime.log）
  {
    wchar_t tmp[MAX_PATH * 2] = {};
    const DWORD tn = GetTempPathW((DWORD)(sizeof(tmp) / sizeof(tmp[0])), tmp);
    std::wstring src;
    if (tn > 0 && tn < (DWORD)(sizeof(tmp) / sizeof(tmp[0])))
      src = std::wstring(tmp) + L"AbcIme\\ime.log";
    if (!src.empty() && CopyFileW(src.c_str(), L"combo_ime.log", FALSE))
      log("ime.log copied -> combo_ime.log");
    else
      log("ime.log copy failed (err=" + std::to_string(GetLastError()) + ")");
  }
  log("DONE");
  g_out.flush();
  return 0;
}
