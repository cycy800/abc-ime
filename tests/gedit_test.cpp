// End-to-end IME test host with a standard Win32 EDIT control.
// Unlike Win11 Notepad, WM_GETTEXT works reliably here, so the readback is trustworthy.
#include <windows.h>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>
#include <msctf.h>   // ITfInputProcessorProfiles：显式选择/激活输入法（取代 Ctrl+Shift 盲切）

// 智能ABC 的两个 GUID（与注册表 CTF\TIP\{...} 完全一致，见 Register.cpp）
static const CLSID CLSID_AbcIme   = {0x6C1F3A20,0x9E4B,0x4D71,{0x8A,0x55,0x2B,0x7D,0x0E,0x1C,0x4F,0x90}};
static const GUID  GUID_AbcProfile = {0xa2e75c10,0x3b6f,0x4a28,{0x9d,0x41,0x7c,0x0e,0x5b,0x8f,0x1d,0x62}};
static const LANGID LANG_ZH_CN = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED); // 0x0804

static HWND g_main = NULL;
static HWND g_edit = NULL;

// 爸爸指示「先选择输入法」：用 TSF 系统 API 显式激活智能ABC，而不是 Ctrl+Shift 盲切。
// 激活后立即 GetActiveLanguageProfile 回验——只有确实选中智能ABC 才返回 true，
// 杜绝「以为切过去了、其实还在别的输入法上」导致 pick 结果不可信。
static bool ActivateSmartAbc(std::string& log)
{
    log += "ACTIVATE begin\n";
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
        log += "  CoInitializeEx failed\n"; return false;
    }
    bool ok = false;
    ITfInputProcessorProfiles* p = NULL;
    // 对照清风 Register.cpp:315（Win7 legacy 路径）：用 CLSID_TF_InputProcessorProfiles
    // 创建 ITfInputProcessorProfiles。此前误用 CLSID_TF_ThreadMgr（那是 ITfThreadMgr 的类，
    // 不跨 IID 到 Profiles）导致 CoCreateInstance 返回 0x80004002 E_NOTFOUND——
    // 这正是「输入法没选对」的技术根子。
    HRESULT hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, NULL, CLSCTX_INPROC_SERVER,
                                  IID_ITfInputProcessorProfiles, (void**)&p);
    if (SUCCEEDED(hr) && p) {
        hr = p->ActivateLanguageProfile(CLSID_AbcIme, LANG_ZH_CN, GUID_AbcProfile);
        if (SUCCEEDED(hr)) {
            LANGID activeLang = 0; GUID activeGuid;
            // GetActiveLanguageProfile(rclsid, &langid, &guid)：rclsid 是输入（查询哪个 TIP 的
            // 激活 profile），返回该 TIP 当前激活的 language/profile。回验 activeGuid == 我们的
            // GUID_AbcProfile 才确认确实切到智能ABC（而非仍停在别的输入法上）。
            if (SUCCEEDED(p->GetActiveLanguageProfile(CLSID_AbcIme, &activeLang, &activeGuid))
                && IsEqualGUID(activeGuid, GUID_AbcProfile)) {
                ok = true;
                log += "  activated SmartABC; GetActiveLanguageProfile confirms profile=A2E75C10\n";
            } else {
                log += "  ActivateLanguageProfile OK but active profile != A2E75C10 (not confirmed)\n";
            }
        } else {
            log += "  ActivateLanguageProfile failed hr=0x";
            char hb[12]; sprintf(hb, "%08lX", (unsigned long)hr); log += hb; log += "\n";
        }
        p->Release();
    } else {
        log += "  CoCreateInstance(ITfInputProcessorProfiles) failed hr=0x";
        char hb[12]; sprintf(hb, "%08lX", (unsigned long)hr); log += hb; log += "\n";
    }
    log += "ACTIVATE end ok=" + std::string(ok ? "true" : "false") + "\n";
    CoUninitialize();
    return ok;
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_CREATE:
        g_edit = CreateWindowExW(0, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL,
                                 12, 12, 620, 260, h, (HMENU)1,
                                 (HINSTANCE)GetWindowLongPtrW(h, GWLP_HINSTANCE), NULL);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, w, l);
    }
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    while (GetTickCount() < end) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(4);
    }
}

static void tap(WORD vk)
{
    INPUT in = {};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    SendInput(1, &in, sizeof(in));
    pump(35);
    in.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &in, sizeof(in));
    pump(45);
}

static void type_ascii(const char* s)
{
    for (const char* p = s; *p; ++p)
        tap((WORD)std::toupper((unsigned char)*p));
}

static std::string utf8(const std::wstring& w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, NULL, NULL);
    return s;
}

static std::wstring read_edit()
{
    int n = GetWindowTextLengthW(g_edit);
    std::wstring s(n, L'\0');
    if (n > 0) GetWindowTextW(g_edit, &s[0], n + 1);
    return s;
}

static void clear_edit()
{
    SendMessageW(g_edit, WM_SETTEXT, 0, (LPARAM)L"");
    SetFocus(g_edit);
    pump(120);
}

int main()
{
    // ASCII output path: narrow std::ofstream cannot open UTF-8 Chinese dirs on Windows.
    const char* out_path = "gedit_test_result.txt";
    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    out << "START" << std::endl;

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"AbcImeTestHost";
    RegisterClassW(&wc);

    g_main = CreateWindowExW(0, wc.lpszClassName, L"Smart ABC IME test host",
                             WS_OVERLAPPEDWINDOW, 60, 60, 660, 340,
                             NULL, NULL, wc.hInstance, NULL);
    if (!g_main) {
        out << "ERROR: CreateWindow failed\n";
        return 1;
    }
    ShowWindow(g_main, SW_SHOWNORMAL);
    UpdateWindow(g_main);
    SetForegroundWindow(g_main);
    SetFocus(g_edit);
    pump(400);
    out << "WINDOW_READY" << std::endl;

    // 爸爸指示「先选择输入法」：显式激活智能ABC + 回验，取代 Ctrl+Shift 盲切。
    std::string actlog;
    bool imeOk = ActivateSmartAbc(actlog);
    out << "IME_SELECTED=" << (imeOk ? "SmartABC" : "FAILED") << std::endl;
    out << actlog;
    pump(500);
    SetFocus(g_edit);
    if (!imeOk) {
        // 没选对输入法：结果不可信，明确标注后仍跑完（便于留痕），但结论不算数。
        out << "WARNING: SmartABC not confirmed active; pick results may reflect another IME" << std::endl;
    }

    struct Case { const char* code; int picks; WORD pick; const char* expect; };
    std::vector<Case> cases = {
        { "nihao",    1, (WORD)'1',    "你好" },
        { "nihao",    1, VK_SPACE,     "你好" },
        { "womenzai", 2, (WORD)'1',    "我们在" },
        { "d8n3",     1, (WORD)'1',    "电脑" },
    };

    int failed = 0;
    for (const auto& c : cases) {
        out << "CASE " << c.code << " begin" << std::endl;
        clear_edit();
        type_ascii(c.code);
        pump(250);
        tap(VK_SPACE);
        pump(400);
        out << "  after space=[" << utf8(read_edit()) << "]" << std::endl;
        for (int i = 0; i < c.picks; ++i) {
            tap(c.pick);
            pump(400);
            out << "  after pick " << i << "=[" << utf8(read_edit()) << "]" << std::endl;
        }
        std::string got = utf8(read_edit());
        out << c.code << " pick=" << (c.pick == VK_SPACE ? "space" : "1")
            << " x" << c.picks << " => [" << got << "] expect [" << c.expect << "]" << std::endl;
        if (got != c.expect) ++failed;
    }
    out << "FAILURES=" << failed << std::endl;
    out.flush();
    return 0;
}
