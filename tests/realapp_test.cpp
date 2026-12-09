// realapp_test.cpp — 真实文字处理程序适配性测试宿主（2026-12-07，爸爸 #5）
// 对记事本 / 写字板 / WPS文字：启动真实程序 -> 激活智能ABC -> SendInput 真实按键输入
// -> 剪贴板读回全文 -> 对比期望。验证 IME 与真实接收程序的候选/上屏/选字适配。
// 编译：g++ -std=c++17 -O2 -mwindows -static realapp_test.cpp -o realapp_test.exe -luuid -lole32
#include <windows.h>
#include <msctf.h>
#include <tlhelp32.h>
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
  bool ok = false;
  ITfInputProcessorProfiles* p = NULL;
  if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, NULL, CLSCTX_INPROC_SERVER,
                                 IID_ITfInputProcessorProfiles, (void**)&p)) && p) {
    if (SUCCEEDED(p->ActivateLanguageProfile(CLSID_AbcIme, LANG_ZH_CN, GUID_AbcProfile))) {
      LANGID al = 0; GUID ag;
      if (SUCCEEDED(p->GetActiveLanguageProfile(CLSID_AbcIme, &al, &ag))
          && IsEqualGUID(ag, GUID_AbcProfile)) ok = true;
    }
    p->Release();
  }
  CoUninitialize();
  return ok;
}

static void pump(DWORD ms){ DWORD e=GetTickCount()+ms; while(GetTickCount()<e){ MSG m; while(PeekMessageW(&m,NULL,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);} Sleep(4);} }
static void tap(WORD vk){ INPUT in={}; in.type=INPUT_KEYBOARD; in.ki.wVk=vk; SendInput(1,&in,sizeof(in)); pump(28); in.ki.dwFlags=KEYEVENTF_KEYUP; SendInput(1,&in,sizeof(in)); pump(40); }
static void type_ascii(const char* s){ for(const char* p=s;*p;++p) tap((WORD)std::toupper((unsigned char)*p)); }
// 组合键：按住 mod，按 key，松 key，松 mod
static void chord(WORD mod, WORD key){
  INPUT in={}; in.type=INPUT_KEYBOARD;
  in.ki.wVk=mod; in.ki.dwFlags=0; SendInput(1,&in,sizeof(in)); pump(20);
  in.ki.wVk=key; in.ki.dwFlags=0; SendInput(1,&in,sizeof(in)); pump(25);
  in.ki.dwFlags=KEYEVENTF_KEYUP; SendInput(1,&in,sizeof(in)); pump(25);
  in.ki.wVk=mod; in.ki.dwFlags=KEYEVENTF_KEYUP; SendInput(1,&in,sizeof(in)); pump(40);
}

static std::string utf8(const std::wstring& w){ int n=WideCharToMultiByte(CP_UTF8,0,w.c_str(),(int)w.size(),NULL,0,NULL,NULL); std::string s(n,'\0'); WideCharToMultiByte(CP_UTF8,0,w.c_str(),(int)w.size(),&s[0],n,NULL,NULL); return s; }

static std::string readAllViaClipboard(){
  chord(VK_CONTROL,(WORD)'A'); pump(80);
  chord(VK_CONTROL,(WORD)'C'); pump(150);
  std::wstring ws;
  if (OpenClipboard(NULL)) {
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) { wchar_t* p = (wchar_t*)GlobalLock(h); if (p) { ws = p; GlobalUnlock(h); } }
    CloseClipboard();
  }
  return utf8(ws);
}
// 清空剪贴板（诊断 Edge 输入是否真正上屏：读回非空才说明复制到了 textarea 内容）
static void clearClipboard(){
  if (OpenClipboard(NULL)) { EmptyClipboard(); CloseClipboard(); }
}
// 只读剪贴板（不发 Ctrl+A/C，调用方已发过）
static std::string readClipboardOnly(){
  std::wstring ws;
  if (OpenClipboard(NULL)) {
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) { wchar_t* p = (wchar_t*)GlobalLock(h); if (p) { ws = p; GlobalUnlock(h); } }
    CloseClipboard();
  }
  return utf8(ws);
}

static std::string lower(std::string s){ for(auto& c:s) c=(char)std::tolower((unsigned char)c); return s; }
static std::string procName(DWORD pid){
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return "";
  wchar_t buf[MAX_PATH]; DWORD sz=MAX_PATH; std::string name;
  if (QueryFullProcessImageNameW(h, 0, buf, &sz)) name = utf8(std::wstring(buf, sz));
  CloseHandle(h);
  size_t pos = name.find_last_of("\\/");
  if (pos!=std::string::npos) name = name.substr(pos+1);
  size_t dot = name.find_last_of('.');
  if (dot!=std::string::npos) name = name.substr(0, dot);
  return lower(name);
}
static std::string baseName(const char* exe){
  std::string s = exe;
  size_t pos = s.find_last_of("\\/");
  if (pos!=std::string::npos) s = s.substr(pos+1);
  size_t dot = s.find_last_of('.');
  if (dot!=std::string::npos) s = s.substr(0, dot);
  return lower(s);
}

// 编辑控件类名判定（含 WPS 文档宿主 bosa_sdm_Microsoft Office Word 等）
static bool editClass(const wchar_t* cls){
  std::wstring cs = cls;
  return (cs==L"EDIT"||cs==L"RICHEDIT"||cs==L"RICHEDIT50W"
    ||cs==L"RichEditD2DPT"||cs==L"RichEditD20W"
    ||cs==L"WpsDocHost"||cs==L"WpsEdit"||cs==L"WpsDocEdit"
    ||cs.find(L"bosa_sdm")!=std::wstring::npos
    ||cs.find(L"Microsoft Office Word")!=std::wstring::npos);
}
static BOOL CALLBACK enumFindEdit(HWND c, LPARAM lp){
  wchar_t cls[64]={}; GetClassNameW(c, cls, 63);
  if (editClass(cls)) { *(HWND*)lp=c; return FALSE; }
  return TRUE;
}

// EnumWindows 回调用的全局（裸回调不能捕获；避免把 std::string* 当 HWND* 写导致崩溃）
static HWND g_foundWin = NULL;
static std::string g_wantProc;
static BOOL CALLBACK enumByProc(HWND h, LPARAM){
  DWORD wp=0; GetWindowThreadProcessId(h,&wp);
  if (IsWindowVisible(h) && procName(wp)==g_wantProc) {
    wchar_t cls[64]={}; GetClassNameW(h, cls, 63);
    std::wstring cs = cls;
    // 要求窗口是文档宿主：含编辑子控件（notepad/wordpad/wps）或浏览器主窗口（Edge Chrome_WidgetWin）
    HWND ed=NULL;
    EnumChildWindows(h, enumFindEdit, (LPARAM)&ed);
    bool isBrowser = cs.find(L"Chrome_WidgetWin")!=std::wstring::npos
                  || cs.find(L"Chrome_RenderWidgetHostHWND")!=std::wstring::npos;
    if (ed || isBrowser) { g_foundWin=h; return FALSE; }
  }
  return TRUE;
}
static BOOL CALLBACK enumByProcAlive(HWND h, LPARAM lp){
  DWORD wp=0; GetWindowThreadProcessId(h,&wp);
  if (wp==(DWORD)lp && IsWindowVisible(h)) { *(BOOL*)lp=TRUE; return FALSE; }
  return TRUE;
}

static HWND g_lastHwnd = NULL;
static DWORD g_lastPid = 0;
static HWND launchWait(const char* exe, const char* args, DWORD timeoutMs){
  SHELLEXECUTEINFOA sei = {};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS;
  sei.lpVerb = "open";
  sei.lpFile = exe;
  sei.lpParameters = args;
  sei.nShow = SW_SHOWNORMAL;
  if (!ShellExecuteExA(&sei)) { log("  ShellExecuteEx err=" + std::to_string(GetLastError())); return NULL; }
  DWORD pid = 0;
  if (sei.hProcess) { pid = GetProcessId(sei.hProcess); CloseHandle(sei.hProcess); }
  g_lastPid = pid;
  g_wantProc = baseName(exe);
  DWORD start = GetTickCount();
  g_foundWin = NULL;
  while (GetTickCount()-start < timeoutMs) {
    g_foundWin = NULL;
    EnumWindows(enumByProc, 0);
    if (g_foundWin) break;
    pump(250);
  }
  g_lastHwnd = g_foundWin;
  if (!g_foundWin) log("  no window for proc [" + g_wantProc + "] in " + std::to_string(timeoutMs) + "ms");
  return g_foundWin;
}

// 等进程窗口全部消失（测试后清理，避免下一程序误取旧前台窗口）
static void waitWindowGone(DWORD pid, DWORD timeoutMs){
  if (!pid) return;
  DWORD start = GetTickCount();
  while (GetTickCount()-start < timeoutMs) {
    bool alive = false;
    EnumWindows(enumByProcAlive, (LPARAM)&alive);
    if (!alive) break;
    pump(200);
  }
}

// 枚举子窗口找可编辑控件（精确类名匹配，避免 MsoCommandBarDock 等含"Doc"误匹配）
static HWND g_editHwnd = NULL;
static bool findEditable(HWND h){
  g_editHwnd = NULL;
  EnumChildWindows(h, enumFindEdit, (LPARAM)&g_editHwnd);
  return g_editHwnd != NULL;
}

// 鼠标点击编辑区中心（与用户点击等效，确保真实键盘焦点）
static void clickCenter(HWND h){
  RECT r; GetClientRect(h, &r);
  POINT pt = { (r.right-r.left)/2, (r.bottom-r.top)/2 };
  ClientToScreen(h, &pt);
  SetCursorPos(pt.x, pt.y); pump(50);
  INPUT in = {}; in.type = INPUT_MOUSE;
  in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN; SendInput(1,&in,sizeof(in)); pump(40);
  in.mi.dwFlags = MOUSEEVENTF_LEFTUP;   SendInput(1,&in,sizeof(in)); pump(60);
}

static std::string readWmGetText(HWND ed){
  int n = GetWindowTextLengthW(ed);
  std::wstring ws(n+2, L'\0');
  SendMessageW(ed, WM_GETTEXT, (WPARAM)(n+2), (LPARAM)ws.data());
  return utf8(ws.c_str());
}

static int testApp(const char* name, const char* exe, const char* args){
  log("===== APP " + std::string(name) + " =====");
  HWND hwnd = launchWait(exe, args, 15000);
  if (!hwnd) { log("  LAUNCH_FAIL " + std::string(exe)); return 1; }
  log("  window=0x" + std::to_string((unsigned)(ULONG_PTR)hwnd) + " pid=" + std::to_string(g_lastPid));
  // 用 AttachThreadInput 强制前台+焦点（跨线程 SetFocus 需线程连接）
  DWORD fgT = GetWindowThreadProcessId(GetForegroundWindow(), NULL);
  DWORD myT = GetCurrentThreadId();
  AttachThreadInput(myT, fgT, TRUE);
  SetForegroundWindow(hwnd);
  SetFocus(hwnd);
  AttachThreadInput(myT, fgT, FALSE);
  pump(600);
  HWND ed = NULL;
  if (findEditable(hwnd)) { ed = g_editHwnd; }
  else { ed = hwnd; }
  // 用编辑控件所在线程 AttachThreadInput + SetFocus，确保真实键盘焦点
  DWORD edT = GetWindowThreadProcessId(ed, NULL);
  DWORD myT = GetCurrentThreadId();
  if (edT) {
    AttachThreadInput(myT, edT, TRUE);
    SetForegroundWindow(hwnd);
    SetFocus(ed);
    AttachThreadInput(myT, edT, FALSE);
  }
  clickCenter(ed);
  { wchar_t cls[64]={}; GetClassNameW(ed, cls, 63); log("  edit=0x" + std::to_string((unsigned)(ULONG_PTR)ed) + " cls=[" + utf8(cls) + "]"); }
  pump(300);
  log("  fg=0x" + std::to_string((unsigned)(ULONG_PTR)GetForegroundWindow()));
  bool ime = ActivateSmartAbc();
  log("  IME_SELECTED=" + std::string(ime?"SmartABC":"FAILED"));
  pump(300);
  // 激活后再设焦点一次 + 清残留编码
  SetForegroundWindow(hwnd);
  if (edT) { AttachThreadInput(myT, edT, TRUE); SetFocus(ed); AttachThreadInput(myT, edT, FALSE); }
  clickCenter(ed);
  tap(VK_ESCAPE); pump(200);
  log("  fg2=0x" + std::to_string((unsigned)(ULONG_PTR)GetForegroundWindow()));

  // 清空文档
  chord(VK_CONTROL,(WORD)'A'); pump(80); tap(VK_DELETE); pump(200);

  struct W { const char* code; const char* expect; };
  std::vector<W> words = { {"nihao","你好"}, {"womenzai","我们在"}, {"d8n3","电脑"}, {"zhiban","值班"} };
  std::string all;
  for (auto& w : words) {
    type_ascii(w.code); pump(200);
    tap(VK_SPACE); pump(300);
    tap((WORD)'1'); pump(300);
    all += w.expect;
  }
  pump(400);
  tap(VK_ESCAPE); pump(200);   // 取消任何残留编码态，确保 IME 空态便于 Ctrl+A/C
  std::string got = readAllViaClipboard();
  log("  got=[" + got + "]");
  log("  exp=[" + all + "]");
  bool ok = (got == all);
  log("  RESULT " + std::string(ok?"OK":"FAIL") + (ok?"":"  (文本不一致)"));
  // 关闭：TerminateProcess 强制结束（不弹"保存更改"框，避免残留干扰下一程序）
  if (g_lastPid) { HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, g_lastPid); if (hp) { TerminateProcess(hp, 0); CloseHandle(hp); } }
  pump(800);
  return ok?0:1;
}

// Edge 浏览器输入框适配性：启动 msedge 打开本地 textarea 页面（autofocus），IME 输入，剪贴板读回
static int testEdge(const char* name, const char* exe, const char* args){
  log("===== APP " + std::string(name) + " =====");
  HWND hwnd = launchWait(exe, args, 20000);
  if (!hwnd) { log("  LAUNCH_FAIL " + std::string(exe)); return 1; }
  log("  window=0x" + std::to_string((unsigned)(ULONG_PTR)hwnd));
  DWORD fgT = GetWindowThreadProcessId(GetForegroundWindow(), NULL);
  DWORD myT = GetCurrentThreadId();
  AttachThreadInput(myT, fgT, TRUE);
  SetForegroundWindow(hwnd); SetFocus(hwnd);
  AttachThreadInput(myT, fgT, FALSE);
  pump(1200);
  clickCenter(hwnd);   // 点击 textarea（铺满页面）聚焦
  tap(VK_TAB); pump(200);   // Tab 确保 textarea DOM 焦点
  pump(400);
  bool ime = ActivateSmartAbc();
  log("  IME_SELECTED=" + std::string(ime?"SmartABC":"FAILED"));
  pump(400);
  SetForegroundWindow(hwnd); clickCenter(hwnd); tap(VK_TAB); pump(300);

  chord(VK_CONTROL,(WORD)'A'); pump(80); tap(VK_DELETE); pump(200);
  struct W { const char* code; const char* expect; };
  std::vector<W> words = { {"nihao","你好"}, {"womenzai","我们在"}, {"zhiban","值班"} };
  std::string all;
  for (auto& w : words) {
    type_ascii(w.code); pump(200);
    tap(VK_SPACE); pump(300);
    tap((WORD)'1'); pump(300);
    all += w.expect;
  }
  pump(400);
  tap(VK_ESCAPE); pump(200);
  clearClipboard(); pump(100);
  chord(VK_CONTROL,(WORD)'A'); pump(80);
  chord(VK_CONTROL,(WORD)'C'); pump(150);
  std::string got = readClipboardOnly();
  log("  got=[" + got + "]");
  log("  exp=[" + all + "]");
  bool ok = (got == all);
  log("  RESULT " + std::string(ok?"OK":"FAIL") + (ok?"":"  (文本不一致)"));
  if (g_lastPid) { HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, g_lastPid); if (hp) { TerminateProcess(hp, 0); CloseHandle(hp); } }
  pump(800);
  return ok?0:1;
}

// 清理该程序所有进程（防多实例残留挡住下一测试；爸爸"每次打开一个实例"）
static void cleanupProc(const char* name){
  std::string want = baseName(name);
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return;
  PROCESSENTRY32W pe; pe.dwSize = sizeof(pe);
  if (Process32FirstW(snap, &pe)) {
    do {
      std::string exe = lower(utf8(pe.szExeFile));
      size_t dot = exe.find_last_of('.'); if (dot!=std::string::npos) exe = exe.substr(0,dot);
      if (exe == want) {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
        if (h) { TerminateProcess(h, 0); CloseHandle(h); }
      }
    } while (Process32NextW(snap, &pe));
  }
  CloseHandle(snap);
  pump(400);
}

// D3：输入页不再写死 D:\ime_test_input.html，改为「本测试 exe 所在目录」拼 file:/// URL。
// 这样程序目录整体搬到任意盘符 / 中文路径都能跑，测试数据跟着 exe 走。
static std::string FileUrlBeside(const char* name)
{
  char p[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameA(nullptr, p, (DWORD)sizeof(p));
  std::string s(p, (n > 0 && n < sizeof(p)) ? n : 0);
  const size_t pos = s.find_last_of("\\/");
  s = (pos == std::string::npos) ? std::string() : s.substr(0, pos + 1);
  std::replace(s.begin(), s.end(), '\\', '/');
  return "file:///" + s + name;
}

// 测试目标程序：从环境变量 ABC_IME_TEST_TARGET 读取，缺省回退到系统默认 notepad.exe。
// 不再硬编码任何用户机器的绝对路径（历史 bug：曾写死某用户目录下的 notepad.exe）。
static const char* notepadExe(){
  const char* p=GetEnvironmentVariableA("ABC_IME_TEST_TARGET",NULL);
  return (p && p[0]) ? p : "notepad.exe";
}

int main(){
  g_out.open("realapp_test_result.txt", std::ios::binary | std::ios::trunc);
  log("START");
  int fail = 0;
  cleanupProc("notepad");   fail += testApp("notepad", notepadExe(), NULL);
  cleanupProc("wordpad");   fail += testApp("wordpad", "C:\\Program Files\\Windows NT\\Accessories\\wordpad.exe", NULL);
  cleanupProc("wps");       fail += testApp("wps", "C:\\Program Files (x86)\\kingsoft\\WPS Office\\11.8.2.10972\\office6\\wps.exe", NULL);
  cleanupProc("msedge");    fail += testEdge("edge", "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
                   FileUrlBeside("ime_test_input.html").c_str());
  log("===== 完成 FAILURES=" + std::to_string(fail) + " =====");
  g_out.flush();
  return 0;
}
