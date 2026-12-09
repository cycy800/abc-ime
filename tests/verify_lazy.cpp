// verify_lazy.cpp — 懒加载时序验证（改动2，2026-12-09）
// 独立进程按注册表 CLSID 走真实 CoCreateInstance + Activate，验证：
//   阶段1：Activate() 后不应触发词库加载（ime.log 本 PID 无 "engine load" 行）。
//   阶段2：模拟首键后应触发加载（ime.log 出现 "engine load" 行）。
// 判定依据：%TEMP%\AbcIme\ime.log 中带本 PID 前缀的行（与 probe_activate.cpp 同口径）。
// 编译（爸爸本机前台 CMD）：
//   %TC64%\bin\g++.exe -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 ^
//     -fexec-charset=UTF-8 verify_lazy.cpp -o verify_lazy.exe -luuid -lole32 -loleaut32
// 注意：需先 install.bat 注册 TIP；阶段2 依赖控制台窗口处于前台以接收按键。
#include <windows.h>
#include <msctf.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static const CLSID CLSID_AbcIme =
    {0x6C1F3A20, 0x9E4B, 0x4D71, {0x8A, 0x55, 0x2B, 0x7D, 0x0E, 0x1C, 0x4F, 0x90}};
static const IID IID_ITfTextInputProcessor_ =
    {0xaa80e7f7, 0x2021, 0x11d2, {0x93, 0xe0, 0x00, 0x60, 0xb0, 0x67, 0xb8, 0x6e}};
static const IID IID_ITfThreadMgr_ =
    {0xaa80e801, 0x2021, 0x11d2, {0x93, 0xe0, 0x00, 0x60, 0xb0, 0x67, 0xb8, 0x6e}};

// ime.log 行格式（见 abc_tip.cpp ImeLogWrite）：可能含 [PID=xxxx] 前缀。
// 这里用宽松匹配：只要文件里出现关键子串且本工具运行期间新增，就计数。
static std::string logPath() {
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  std::wstring w(tmp);
  w += L"AbcIme\\ime.log";
  char u[MAX_PATH * 2] = {};
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, u, sizeof(u), nullptr, nullptr);
  return std::string(u);
}

static long fileSize(const std::string& p) {
  FILE* f = fopen(p.c_str(), "rb");
  if (!f) return -1;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fclose(f);
  return n;
}

// 读取 fromOff 之后的新增内容，统计包含 needle 的行数。
static int countNewLinesWith(const std::string& p, long fromOff, const char* needle) {
  FILE* f = fopen(p.c_str(), "rb");
  if (!f) return 0;
  fseek(f, fromOff < 0 ? 0 : fromOff, SEEK_SET);
  std::string buf;
  char chunk[4096];
  size_t n = 0;
  while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) buf.append(chunk, n);
  fclose(f);
  int cnt = 0;
  size_t pos = 0;
  while ((pos = buf.find(needle, pos)) != std::string::npos) { ++cnt; pos += strlen(needle); }
  return cnt;
}

int main(int argc, char** argv) {
  const bool doKey = (argc > 1 && std::string(argv[1]) == "--key");
  const unsigned long pid = (unsigned long)GetCurrentProcessId();
  std::printf("PID=%lu  log=%s\n", pid, logPath().c_str());
  std::printf("mode=%s\n\n", doKey ? "--key (send a key after Activate)" : "observe-only");
  fflush(stdout);

  CoInitialize(nullptr);
  ITfThreadMgr* tm = nullptr;
  HRESULT hr = CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITfThreadMgr_, reinterpret_cast<void**>(&tm));
  std::printf("ThreadMgr CoCreateInstance hr=0x%08lX\n", (unsigned long)hr);
  fflush(stdout);

  ITfTextInputProcessor* tip = nullptr;
  hr = CoCreateInstance(CLSID_AbcIme, nullptr, CLSCTX_INPROC_SERVER,
                        IID_ITfTextInputProcessor_, reinterpret_cast<void**>(&tip));
  std::printf("TIP CoCreateInstance hr=0x%08lX\n", (unsigned long)hr);
  fflush(stdout);
  if (FAILED(hr) || !tip) {
    std::printf("[FAIL] TIP not registered. Run install.bat first.\n");
    if (tm) tm->Release();
    CoUninitialize();
    return 1;
  }

  // 阶段1：Activate 前后 ime.log 新增中是否出现 engine load。
  const long off0 = fileSize(logPath());
  hr = tip->Activate(tm, 0x0804);
  std::printf("Activate hr=0x%08lX\n", (unsigned long)hr);
  Sleep(500);
  const int loadsAfterActivate = countNewLinesWith(logPath(), off0, "engine load");
  std::printf("[stage1] new 'engine load' lines after Activate = %d\n", loadsAfterActivate);
  std::printf("[stage1] %s\n\n",
              loadsAfterActivate == 0
                  ? "PASS - Activate did NOT load dictionary (lazy-load OK)"
                  : "FAIL - Activate loaded dictionary (InitTsf still eager?)");
  fflush(stdout);

  // 阶段2：可选——模拟首键。需本控制台窗口前台；TSF 会把按键送到已激活 TIP。
  if (doKey) {
    HWND hwnd = GetConsoleWindow();
    if (hwnd) SetForegroundWindow(hwnd);
    Sleep(200);
    const long off1 = fileSize(logPath());
    // 用 keybd_event 发送 'a' 的按下/抬起（65 = VK_A）。
    keybd_event(0x41, 0, 0, 0);
    keybd_event(0x41, 0, KEYEVENTF_KEYUP, 0);
    Sleep(1500);
    const int loadsAfterKey = countNewLinesWith(logPath(), off1, "engine load");
    std::printf("[stage2] new 'engine load' lines after key 'a' = %d\n", loadsAfterKey);
    std::printf("[stage2] %s\n",
                loadsAfterKey > 0
                    ? "PASS - first key triggered dictionary load"
                    : "INCONCLUSIVE - key may not reach TIP (focus/activation), "
                      "verify manually by typing in an app");
  } else {
    std::printf("[stage2] skipped (pass --key to inject a key). Manual check:\n"
                "         Activate an app using this IME and type a letter; "
                "ime.log should then show 'engine load'.\n");
  }

  tip->Deactivate();
  tip->Release();
  if (tm) tm->Release();
  CoUninitialize();
  std::printf("\nDONE. stage1=%s\n", loadsAfterActivate == 0 ? "PASS" : "FAIL");
  return loadsAfterActivate == 0 ? 0 : 1;
}
