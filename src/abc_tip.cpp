// abc_tip.cpp — x64 智能 ABC 风格输入法 TSF 文字服务实现
//   1) DLL 导出 / 类工厂 / COM 对象 / 注册
//   2) 智能 ABC 按键状态机（字母累积、空格转换、数字选字、翻页、以词定字…）
//   3) 上屏（ITfInsertAtSelection 优先，composition 用 ITfRange::SetText）
//   4) 三个 Win32 无焦点 GDI 自绘窗口（状态条 / 编码窗 / 候选窗）
//
// 约束：不使用任何 UI 框架；不联网。
// 审查 💭11：旧注释「不修改 abc_core.{h,cpp}」是 A/B/C 方案落地前的历史约束，
// 早已过时——第一次止血（递归锁 mu_、load 失败可见、用户词库转义/原子写）与本轮
// 治理（排序收敛、热路径 DP、单字母例外注释）都改了 abc_core.{h,cpp}。
// 真正的约束是：引擎层保持纯 ISO C++17、无 Windows 依赖，可脱离 TSF 独立编译测试。

#include "abc_tip.h"
#include "abc_settings.h"
#include "abc_eat.h"   // 中文态字母键吞/放行决策（纯函数，verify_ctrlcombo 编译级单测）

#include <shlwapi.h>
#include <cstdio>
#include <cstdarg>
#include <cwchar>
#include <cstring>
#include <new>
#include <utility>
#include <algorithm>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <thread>
#include <exception>   // std::exception：后台冷词补全线程 catch 用（不吞异常红线，显式包含不依赖传递包含）

// 图标资源 ID：与 abc_ime.rc 的 IDI_ABC_LOGO / 注册表 IconIndex 保持同一数值。
#define IDI_ABC_LOGO 101

// ---------------------------------------------------------------------------
// 本 DLL 自身的两个 GUID 定义（abc_tip.h 中只有 EXTERN_C 声明，故仅此一个定义点）
// TSF 接口 IID 与键盘 TIP 类别 GUID 一律使用系统头文件/libuuid.a 提供的值，不自编。
// ---------------------------------------------------------------------------
EXTERN_C const CLSID CLSID_AbcIme =
    { 0x6c1f3a20, 0x9e4b, 0x4d71, { 0x8a,0x55,0x2b,0x7d,0x0e,0x1c,0x4f,0x90 } };
EXTERN_C const GUID GUID_AbcProfile =
    { 0xa2e75c10, 0x3b6f, 0x4a28, { 0x9d,0x41,0x7c,0x0e,0x5b,0x8f,0x1d,0x62 } };

// ---------------------------------------------------------------------------
// 全局状态
// ---------------------------------------------------------------------------
GlobalState g;
UiState g_ui;
// 当前进程内持有键盘焦点的 TIP 实例（候选窗点选时要用它上屏）。
// TSF 每个进程各加载一份 DLL，所以进程内单例即可。
static CTextService* g_activeTip = nullptr;

static const wchar_t* kWindowClass = L"AbcImeWindowClass";
static const wchar_t* kDesc = L"智能 ABC 风格输入法";

// ---------------------------------------------------------------------------
// 轻量诊断日志：只在失败路径写，落在 %TEMP%\AbcIme\ime.log（上限 512KB 自动截断）。
// 用来区分三种「打不出字」：①按键没到 TIP ②编辑会话请求失败 ③写入被应用拒绝。
//
// 审查 5.6-2：分成两个入口，共用同一份落盘实现，避免两份代码漂移：
//   · ImeLog        —— 常规按键 / 编辑会话跟踪，仍受设置窗口「诊断日志」开关控制；
//   · ImeLogAlways  —— 致命诊断专用（词库加载失败、APPDATA 缺失、用户库导入失败、
//                      用户数据写盘失败），不受 debugLog 开关影响，默认安装也留证据。
// 只把这几类致命诊断改成 Always，不改设置窗口 UI 行为，也不把常规日志全量强制打开。
// ---------------------------------------------------------------------------
namespace {
std::mutex  g_logMu;
std::once_flag g_logOnce;
char        g_logPath[MAX_PATH * 4] = {};
std::string g_logBuf;
int         g_logLines = 0;
const int   kLogFlushLines = 64;            // 攒够 64 行落盘一次，按键路径不碰文件
const size_t kLogBufSoftCap = 256u * 1024u; // 写盘持续失败时防止内存无限增长

void InitLogPath()
{
    wchar_t tmp[MAX_PATH * 2] = {};
    const DWORD n = GetTempPathW((DWORD)(sizeof(tmp) / sizeof(tmp[0])), tmp);
    std::wstring p;
    if (n > 0 && n < (DWORD)(sizeof(tmp) / sizeof(tmp[0]))) {
        p = std::wstring(tmp) + L"AbcIme";
        CreateDirectoryW(p.c_str(), nullptr);
        p += L"\\ime.log";
    }
    if (!p.empty())
        WideCharToMultiByte(CP_ACP, 0, p.c_str(), -1, g_logPath, (int)sizeof(g_logPath),
                            nullptr, nullptr);
}

void FlushLogLocked()
{
    if (g_logBuf.empty()) { g_logLines = 0; return; }
    if (g_logPath[0] != 0) {
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (GetFileAttributesExA(g_logPath, GetFileExInfoStandard, &fad) &&
            fad.nFileSizeLow > 512u * 1024u)
            DeleteFileA(g_logPath);
        FILE* f = fopen(g_logPath, "a");
        if (f != nullptr) {
            fwrite(g_logBuf.data(), 1, g_logBuf.size(), f);
            fclose(f);
        }
    }
    g_logBuf.clear();
    g_logLines = 0;
}

// P6：环形缓冲落盘。常规日志先攒在内存，满 64 行/隐藏窗口/卸载时一次写盘；
// 致命诊断（ImeLogAlways）立即落盘，保证崩溃现场有证据。
void ImeLogWrite(const char* fmt, va_list ap, bool immediate)
{
    std::call_once(g_logOnce, InitLogPath);
    char msg[1024] = {};
    vsnprintf(msg, sizeof(msg), fmt, ap);
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    char line[1152] = {};
    _snprintf(line, sizeof(line) - 1, "[%02d:%02d:%02d.%03d][%lu] %s\n",
              st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
              GetCurrentProcessId(), msg);
    std::lock_guard<std::mutex> lk(g_logMu);
    if (g_logPath[0] == 0) return;
    g_logBuf += line;
    ++g_logLines;
    if (immediate || g_logLines >= kLogFlushLines || g_logBuf.size() >= kLogBufSoftCap)
        FlushLogLocked();
}
}  // namespace

void ImeLogFlush()
{
    std::call_once(g_logOnce, InitLogPath);
    std::lock_guard<std::mutex> lk(g_logMu);
    FlushLogLocked();
}

void ImeLog(const char* fmt, ...)
{
    // 常规按键/会话跟踪只在设置窗口打开「诊断日志」时记录（默认关）
    if (!g_set.debugLog) return;
    va_list ap;
    va_start(ap, fmt);
    ImeLogWrite(fmt, ap, false);
    va_end(ap);
}

void ImeLogAlways(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    ImeLogWrite(fmt, ap, true);
    va_end(ap);
}

// ---------------------------------------------------------------------------
// 编码转换 / GUID 格式化
// ---------------------------------------------------------------------------
std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string WideToUtf8(const std::wstring& s)
{
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string u((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &u[0], n, nullptr, nullptr);
    return u;
}

std::wstring GuidToWide(REFGUID guid)
{
    wchar_t buf[64];
    std::swprintf(buf, 64,
        L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
        (unsigned long)guid.Data1, (unsigned)guid.Data2, (unsigned)guid.Data3,
        (unsigned)guid.Data4[0], (unsigned)guid.Data4[1],
        (unsigned)guid.Data4[2], (unsigned)guid.Data4[3], (unsigned)guid.Data4[4],
        (unsigned)guid.Data4[5], (unsigned)guid.Data4[6], (unsigned)guid.Data4[7]);
    return std::wstring(buf);
}

std::wstring DllDirWide()
{
    size_t p = g.dllPath.find_last_of(L"\\/");
    if (p == std::wstring::npos) return L".";
    return g.dllPath.substr(0, p);
}

void DllAddRef()  { InterlockedIncrement(&g.refCount); }
void DllRelease() { InterlockedDecrement(&g.refCount); }

// ---------------------------------------------------------------------------
// 注册表辅助
// ---------------------------------------------------------------------------
static bool RegSetStr(HKEY root, const std::wstring& sub, const wchar_t* name,
                      const std::wstring& value)
{
    HKEY hk = nullptr;
    if (RegCreateKeyExW(root, sub.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, &hk, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(hk, name, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(value.c_str()),
                            (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(hk);
    return r == ERROR_SUCCESS;
}

static bool RegSetDword(HKEY root, const std::wstring& sub, const wchar_t* name, DWORD value)
{
    HKEY hk = nullptr;
    if (RegCreateKeyExW(root, sub.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, &hk, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r = RegSetValueExW(hk, name, 0, REG_DWORD,
                            reinterpret_cast<const BYTE*>(&value), sizeof(DWORD));
    RegCloseKey(hk);
    return r == ERROR_SUCCESS;
}

static HRESULT RegisterCategories()
{
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool uninit = SUCCEEDED(hrInit);
    ITfCategoryMgr* pcm = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ITfCategoryMgr, reinterpret_cast<void**>(&pcm));
    if (SUCCEEDED(hr) && pcm) {
        // 只声明键盘 TIP 类别（GUID_TFCAT_TIP_KEYBOARD 来自 msctf.h / libuuid.a）。
        // 不注册任何 TIPCAP_UIELEMENT* 类别：本 TIP 自绘 GDI 窗口，不实现 UIElement 契约。
        // 失败必须传播：类别未注册时输入法不会出现在系统输入法列表。
        hr = pcm->RegisterCategory(CLSID_AbcIme, GUID_TFCAT_TIP_KEYBOARD, CLSID_AbcIme);
        pcm->Release();
    }
    if (uninit) CoUninitialize();
    return hr;
}

static void UnregisterCategories()
{
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool uninit = SUCCEEDED(hrInit);
    ITfCategoryMgr* pcm = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ITfCategoryMgr, reinterpret_cast<void**>(&pcm));
    if (SUCCEEDED(hr) && pcm) {
        pcm->UnregisterCategory(CLSID_AbcIme, GUID_TFCAT_TIP_KEYBOARD, CLSID_AbcIme);
        pcm->Release();
    }
    if (uninit) CoUninitialize();
}

// ---------------------------------------------------------------------------
// DLL 入口与导出
// ---------------------------------------------------------------------------
extern "C" BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    (void)lpvReserved;
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g.module = reinterpret_cast<HMODULE>(hinstDLL);
        std::wstring buf(32768, L'\0');
        DWORD n = GetModuleFileNameW(g.module, &buf[0], (DWORD)buf.size());
        if (n > 0) { buf.resize(n); g.dllPath = buf; }
        InitializeCriticalSection(&g.cs);
        g.csInit = true;
        DisableThreadLibraryCalls(g.module);
        // 改动1（2026-12-09）：原 ImeLogAlways("DLL_ATTACH...") 已删除。
        // loader lock 内做文件 I/O 会全局串行化所有 DLL 加载；诊断改用
        // Activate() 之后的日志点（loader lock 外）。
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        // W5：窗口销毁已移到最后一个服务对象析构（loader lock 内不碰 USER32）。
        if (g.csInit) { DeleteCriticalSection(&g.cs); g.csInit = false; }
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv)
{
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualCLSID(rclsid, CLSID_AbcIme)) return CLASS_E_CLASSNOTAVAILABLE;
    static CClassFactory factory(CLSID_AbcIme);
    return factory.QueryInterface(riid, ppv);
}

STDAPI DllCanUnloadNow(void)
{
    // 自绘窗口还活着时不允许卸载，否则窗口过程指向已卸载的代码
    if (g_ui.hwndStatus != nullptr) return S_FALSE;
    if (AbcSettingsWindowOpen()) return S_FALSE;
    return (g.refCount == 0 && g.serverLocks == 0) ? S_OK : S_FALSE;
}

STDAPI DllRegisterServer(void)
{
    if (g.dllPath.empty()) return E_UNEXPECTED;
    const std::wstring clsid = GuidToWide(CLSID_AbcIme);
    const std::wstring prof  = GuidToWide(GUID_AbcProfile);
    const std::wstring clsKey = L"CLSID\\" + clsid;
    const std::wstring inproc = clsKey + L"\\InprocServer32";
    const std::wstring tipRoot = L"SOFTWARE\\Microsoft\\CTF\\TIP\\" + clsid;
    const std::wstring profileKey = tipRoot + L"\\LanguageProfile\\0x00000804\\" + prof;

    bool ok = true;
    ok &= RegSetStr(HKEY_CLASSES_ROOT, clsKey,  nullptr, kDesc);
    ok &= RegSetStr(HKEY_CLASSES_ROOT, inproc, nullptr, g.dllPath);
    ok &= RegSetStr(HKEY_CLASSES_ROOT, inproc, L"ThreadingModel", L"Apartment");
    // COM 默认图标：指向本 DLL 内嵌的 abclogo（负索引 = 资源 ID）
    {
        wchar_t iconRef[1024] = {};
        std::swprintf(iconRef, 1024, L"\"%ls\",-%d", g.dllPath.c_str(), IDI_ABC_LOGO);
        ok &= RegSetStr(HKEY_CLASSES_ROOT, clsKey + L"\\DefaultIcon", nullptr, iconRef);
    }
    // 语言配置：HKCU（当前用户）与 HKLM（全机）都写。
    // 提权安装时 regsvr32 的 HKCU 可能是提权账户的 hive 而非登录账户，
    // 因此 HKLM 为主（微软自带输入法同样注册在 HKLM CTF\TIP，提权下必然可写）。
    // IconIndex=0：语言栏既可能按资源 ID、也可能按 ExtractIcon 序号解析；
    // abc_ime.rc 已把 abclogo 同时登记为资源 0 与 101，两种口径都命中本图标。
    const bool hkcuOk =
        RegSetStr(HKEY_CURRENT_USER, profileKey, L"Description", kDesc) &&
        RegSetStr(HKEY_CURRENT_USER, profileKey, L"Display Description", kDesc) &&
        RegSetStr(HKEY_CURRENT_USER, profileKey, L"IconFile", g.dllPath) &&
        RegSetDword(HKEY_CURRENT_USER, profileKey, L"IconIndex", 0) &&
        RegSetDword(HKEY_CURRENT_USER, profileKey, L"Enable", 1);
    const bool hklmOk =
        RegSetStr(HKEY_LOCAL_MACHINE, profileKey, L"Description", kDesc) &&
        RegSetStr(HKEY_LOCAL_MACHINE, profileKey, L"Display Description", kDesc) &&
        RegSetStr(HKEY_LOCAL_MACHINE, profileKey, L"IconFile", g.dllPath) &&
        RegSetDword(HKEY_LOCAL_MACHINE, profileKey, L"IconIndex", 0) &&
        RegSetDword(HKEY_LOCAL_MACHINE, profileKey, L"Enable", 1);
    ok &= (hkcuOk || hklmOk);

    const HRESULT hrCat = RegisterCategories();
    if (FAILED(hrCat)) ok = false;
    return ok ? S_OK : E_FAIL;
}

STDAPI DllUnregisterServer(void)
{
    const std::wstring clsid = GuidToWide(CLSID_AbcIme);
    SHDeleteKeyW(HKEY_CLASSES_ROOT, (L"CLSID\\" + clsid).c_str());
    SHDeleteKeyW(HKEY_CURRENT_USER, (L"SOFTWARE\\Microsoft\\CTF\\TIP\\" + clsid).c_str());
    SHDeleteKeyW(HKEY_LOCAL_MACHINE, (L"SOFTWARE\\Microsoft\\CTF\\TIP\\" + clsid).c_str());
    UnregisterCategories();
    return S_OK;
}

// ---------------------------------------------------------------------------
// CClassFactory
// ---------------------------------------------------------------------------
CClassFactory::CClassFactory(REFCLSID clsid) : m_ref(1), m_clsid(clsid) {}

STDMETHODIMP CClassFactory::QueryInterface(REFIID riid, void** ppv)
{
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
        *ppv = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) CClassFactory::AddRef()  { return (ULONG)InterlockedIncrement(&m_ref); }
STDMETHODIMP_(ULONG) CClassFactory::Release()
{
    ULONG r = (ULONG)InterlockedDecrement(&m_ref);
    if (r == 0) delete this;
    return r;
}
STDMETHODIMP CClassFactory::CreateInstance(IUnknown* punkOuter, REFIID riid, void** ppv)
{
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (punkOuter != nullptr) return CLASS_E_NOAGGREGATION;
    CTextService* p = new (std::nothrow) CTextService();
    if (p == nullptr) return E_OUTOFMEMORY;
    HRESULT hr = p->QueryInterface(riid, ppv);
    p->Release();
    return hr;
}
STDMETHODIMP CClassFactory::LockServer(BOOL fLock)
{
    if (fLock) { InterlockedIncrement(&g.serverLocks); DllAddRef(); }
    else       { InterlockedDecrement(&g.serverLocks); DllRelease(); }
    return S_OK;
}

// ---------------------------------------------------------------------------
// CEditSession
// ---------------------------------------------------------------------------
CEditSession::CEditSession(CTextService* owner, EditOp op, std::wstring text,
                           ITfContext* pic, ITfComposition* comp)
    : m_ref(1), m_owner(owner), m_op(op), m_text(std::move(text)),
      m_pic(pic), m_comp(comp)
{
    if (m_pic)  m_pic->AddRef();
    if (m_comp) m_comp->AddRef();
    // 异步会话可能晚于服务对象释放（切窗口/失焦/卸载），持有 owner 引用防止悬空解引用
    if (m_owner) m_owner->AddRef();
}

CEditSession::~CEditSession()
{
    if (m_comp) { m_comp->Release(); m_comp = nullptr; }
    if (m_pic)  { m_pic->Release();  m_pic  = nullptr; }
    if (m_owner) { m_owner->Release(); m_owner = nullptr; }
}

STDMETHODIMP CEditSession::QueryInterface(REFIID riid, void** ppv)
{
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
        *ppv = static_cast<ITfEditSession*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}
STDMETHODIMP_(ULONG) CEditSession::AddRef()  { return (ULONG)InterlockedIncrement(&m_ref); }
STDMETHODIMP_(ULONG) CEditSession::Release()
{
    ULONG r = (ULONG)InterlockedDecrement(&m_ref);
    if (r == 0) delete this;
    return r;
}
STDMETHODIMP CEditSession::DoEditSession(TfEditCookie ec)
{
    // 清风判据：先标 executed，再跑操作；「没跑过」与「跑了没写成」必须可区分。
    // 同步路径的 RequestEdit 会在 Release 前读这两个位，避免宿主谎报失败时重投造成双写。
    m_executed = true;
    // 用会话自带的上下文：异步执行时活文档焦点可能已经变了，
    // 重新 GetFocus 会写到别的窗口（或在 WPS/Word 里直接取到 null 而丢字）。
    ITfContext* pic = m_pic;
    HRESULT hr = E_FAIL;
    if (pic != nullptr) {
        switch (m_op) {
        case EditOp::InsertText:
            hr = m_owner->DoInsertText(ec, pic, m_text); break;
        case EditOp::StartComposition:
            hr = m_owner->DoStartComposition(ec, pic, m_text); break;
        case EditOp::SetCompositionText:
            hr = m_owner->DoSetCompositionText(ec, pic, m_text, m_comp); break;
        case EditOp::CommitComposition:
            hr = m_owner->DoCommitComposition(ec, pic, m_text, m_comp); break;
        case EditOp::CancelComposition:
            hr = m_owner->DoCancelComposition(ec, pic, m_comp); break;
        default:
            break;   // 五种编辑操作全覆盖，default 仅为 -Wswitch-default 兜底
        }
        UiUpdateCaretFromContext(pic, ec);
    }
    m_success = SUCCEEDED(hr);
    if (FAILED(hr))
        ImeLog("DoEditSession op=%d hr=0x%08lX pic=%p", (int)m_op,
               (unsigned long)hr, (void*)pic);
    // 异步会话走这里自减引用（见 CTextService::RequestEdit）
    if (m_selfRelease) { m_selfRelease = false; Release(); }
    return hr;
}

// ---------------------------------------------------------------------------
// 三个自绘窗口
// ---------------------------------------------------------------------------
static LRESULT CALLBACK UiWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

// ---- 配色：全部取自当前皮肤（skins\*.ini -> g_skin），换肤不改代码 ----
// 保留 kXxx 名字，是让上千行绘制代码不必逐个改；值改为宏展开到结构字段。
#define kCardBg     (g_skin.bg)
#define kCardBg2    (g_skin.bg2)
#define kBorder     (g_skin.border)
#define kText       (g_skin.text)
#define kIndex      (g_skin.index)
#define kSelBg      (g_skin.selbg)
#define kSelText    (g_skin.seltext)
#define kAccent     (g_skin.accent)
#define kMuted      (g_skin.muted)
#define kOff        (g_skin.off)
#define kSep        (g_skin.sep)
#define kBadgeText  (g_skin.badgeText)
#define kRadius     (g_skin.radius)

namespace {
const int      kCandArrowW = 20;                    // 翻页箭头点击区宽度

// 编码文字色（2026-12-08）：编码框内编码/已锁定词统一纯色、无透明度与渐变。
// 浅色主题用纯黑，深色主题用皮肤文字色（浅色）保证深底可读——按主题略有不同。
COLORREF CodeTextRef()
{
    const int r  = GetRValue(g_skin.text);
    const int g  = GetGValue(g_skin.text);
    const int b  = GetBValue(g_skin.text);
    const int lum = (r * 299 + g * 587 + b * 114) / 1000;
    if (lum < 96) return g_skin.text;      // 深色主题：主题浅色文字
    return RGB(0, 0, 0);                   // 浅色主题：纯黑
}

// P5：文本度量缓存（字体 + 文本 -> 宽度）。字体重建/窗口销毁时清空，
// 避免 HFONT 句柄被系统复用后命中旧宽度。
static std::unordered_map<HFONT, std::unordered_map<std::wstring, int>> g_measureCache;

void ClearMeasureCache() { g_measureCache.clear(); }

int MeasureW(HDC hdc, HFONT f, const std::wstring& s)
{
    if (s.empty()) return 0;
    // P5：候选页刷新/重绘时同一批候选反复量宽，命中缓存后不再逐次量。
    auto fit = g_measureCache.find(f);
    if (fit != g_measureCache.end()) {
        auto sit = fit->second.find(s);
        if (sit != fit->second.end()) return sit->second;
    }
    HFONT old = (HFONT)SelectObject(hdc, f);
    SIZE sz = { 0, 0 };
    GetTextExtentPoint32W(hdc, s.c_str(), (int)s.size(), &sz);
    SelectObject(hdc, old);
    if (g_measureCache.size() > 8) g_measureCache.clear();   // 字体频繁重建时兜底
    g_measureCache[f][s] = sz.cx;
    return sz.cx;
}

// P4：按颜色缓存画刷（渐变卡片逐扫描线填色不再每行建/删画刷）。
static std::unordered_map<COLORREF, HBRUSH> g_brushCache;
static HBRUSH CachedBrush(COLORREF c)
{
    auto it = g_brushCache.find(c);
    if (it != g_brushCache.end()) return it->second;
    if (g_brushCache.size() > 512) {                   // 皮肤反复切换时兜底
        for (auto& kv : g_brushCache) DeleteObject(kv.second);
        g_brushCache.clear();
    }
    HBRUSH b = CreateSolidBrush(c);
    if (b) g_brushCache[c] = b;
    return b;
}

void FillRoundRect(HDC hdc, const RECT& rc, COLORREF fill, COLORREF border, int r)
{
    HRGN rgn = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, r, r);
    FillRgn(hdc, rgn, CachedBrush(fill));
    if (border != fill) FrameRgn(hdc, rgn, CachedBrush(border), 1, 1);
    DeleteObject(rgn);
}

// 竖向渐变圆角卡片：top/bottom 相同则退化为纯色（皮肤不写 bg2 时走这条）
void FillRoundRectV(HDC hdc, const RECT& rc, COLORREF top, COLORREF bottom,
                    COLORREF border, int r)
{
    if (top == bottom) { FillRoundRect(hdc, rc, top, border, r); return; }
    HRGN rgn = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, r, r);
    const int h = rc.bottom - rc.top;
    const int sr = GetRValue(top),  sg = GetGValue(top),  sb = GetBValue(top);
    const int er = GetRValue(bottom), eg = GetBValue(bottom), eb = GetBValue(bottom);
    (void)eb;
    if (h > 0) {
        const int saved = SaveDC(hdc);
        SelectClipRgn(hdc, rgn);
        const int span = (h > 1) ? (h - 1) : 1;
        for (int y = rc.top; y < rc.bottom; ++y) {
            const int t = y - rc.top;
            const int rr = sr + (er - sr) * t / span;
            const int gg = sg + (eg - sg) * t / span;
            const int bb2 = sb + (GetBValue(bottom) - sb) * t / span;
            RECT line = { rc.left, y, rc.right, y + 1 };
            FillRect(hdc, &line, CachedBrush(RGB(rr, gg, bb2)));
        }
        RestoreDC(hdc, saved);
    }
    if (border != top || border != bottom) FrameRgn(hdc, rgn, CachedBrush(border), 1, 1);
    DeleteObject(rgn);
}

// 状态条徽标图标：从本 DLL 资源加载 abclogo（LR_SHARED，系统托管，无需释放）。
static HICON StatusLogo()
{
    static HICON ico = nullptr;
    if (ico == nullptr && g.module != nullptr)
        ico = (HICON)LoadImageW(g.module, MAKEINTRESOURCEW(IDI_ABC_LOGO),
                                IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR | LR_SHARED);
    return ico;
}

// 状态条尺寸：展开 = 自适应宽度 × kStatusH；收起 = 方形图标
const int kStatusH     = 30;
const int kStatusIconW = 30;

// 状态条展开态布局：绘制与量宽共用同一套计算，保证像素与命中区不错位。
// draw=false 时只计算（用于 UiReposition 取窗口宽度）。
// items[0] = 中/英徽标，items[1..] = 全角 / 标点 / 方案；返回窗口总宽度。
static int LayoutStatus(HDC hdc, int h, bool draw, RECT* collapseBtn,
                        std::vector<RECT>* items)
{
    std::vector<std::wstring> segs;
    std::wstring cur;
    for (wchar_t ch : g_ui.statusText) {
        if (ch == L'|') { segs.push_back(cur); cur.clear(); }
        else cur += ch;
    }
    segs.push_back(cur);

    HFONT old = (HFONT)SelectObject(hdc, g_ui.font);
    SetBkMode(hdc, TRANSPARENT);
    const COLORREF accentBg = g_ui.chinese ? kAccent : kMuted;
    RECT badge = { 4, 4, 28, h - 4 };
    if (items) {
        items->assign(segs.size() + 1, RECT{ 0, 0, 0, 0 });
        (*items)[0] = badge;
    }
    if (draw) {
        // 徽标改为 abclogo 图标；底色用卡片色，中/英状态由描边色（accent/muted）区分
        FillRoundRect(hdc, badge, kCardBg, accentBg, 10);
        HICON logo = StatusLogo();
        if (logo != nullptr) {
            DrawIconEx(hdc, badge.left + 2, badge.top + 1, logo,
                       (badge.right - badge.left) - 4, (badge.bottom - badge.top) - 2,
                       0, nullptr, DI_NORMAL);
        } else {
            SetTextColor(hdc, kBadgeText);
            RECT br = badge;
            DrawTextW(hdc, g_ui.chinese ? L"中" : L"英", -1, &br,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }
    int x = 34;
    for (size_t i = 1; i < segs.size(); ++i) {
        if (segs[i].empty()) continue;
        const int tw = MeasureW(hdc, g_ui.font, segs[i]);
        RECT tr = { x, 0, x + tw + 2, h };
        if (items) (*items)[i] = tr;
        if (draw) {
            SetTextColor(hdc, kMuted);
            DrawTextW(hdc, segs[i].c_str(), -1, &tr,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        x += tw + 10;
        if (i + 1 < segs.size()) {
            if (draw) {
                HPEN pen = CreatePen(PS_SOLID, 1, kSep);
                HPEN op = (HPEN)SelectObject(hdc, pen);
                MoveToEx(hdc, x - 4, 9, nullptr);
                LineTo(hdc, x - 4, h - 9);
                SelectObject(hdc, op);
                DeleteObject(pen);
            }
            x += 6;
        }
    }
    // 右侧收起按钮（‹）：点一下把状态条收成图标
    RECT cb = { x + 2, 4, x + 22, h - 4 };
    if (collapseBtn) *collapseBtn = cb;
    if (draw) {
        SetTextColor(hdc, kIndex);
        RECT cr = cb;
        DrawTextW(hdc, L"\u2039", -1, &cr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(hdc, old);
    return cb.right + 6;
}

void ApplyRoundRegion(HWND h, int r)
{
    RECT rc;
    GetClientRect(h, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    HRGN rgn = CreateRoundRectRgn(0, 0, rc.right + 1, rc.bottom + 1, r, r);
    SetWindowRgn(h, rgn, TRUE);   // 系统接管 rgn 所有权
}

// ---------------------------------------------------------------------------
// 候选窗：QQ 拼音「智能ABC风格」的竖排列表——
//   每行「序号. 候选」，每页 9 个，底部一行「‹ 页码 ›」翻页条。
// 绘制、量宽、量高、命中区必须共用下面这套度量，否则点击会错行。
// ---------------------------------------------------------------------------
int CandRowHeight(HDC hdc)
{
    HFONT old = (HFONT)SelectObject(hdc, g_ui.fontCand);
    TEXTMETRICW tm = {};
    GetTextMetricsW(hdc, &tm);
    SelectObject(hdc, old);
    int rh = (int)tm.tmHeight + 8;
    if (rh < 24) rh = 24;
    if (rh > 44) rh = 44;
    return rh;
}

int CandPageBarHeight()
{
    return g_ui.candPages > 1 ? 22 : 0;
}

// 序号列宽：按本页最大序号度量，候选文本左边界统一对齐成一列
int CandIndexWidth(HDC hdc)
{
    if (g_ui.candTexts.empty()) return 0;
    return MeasureW(hdc, g_ui.fontSmall, std::to_wstring(g_ui.candTexts.size()));
}

int CandWindowWidth(HDC hdc)
{
    if (g_ui.candTexts.empty()) return 220;
    const int iw = CandIndexWidth(hdc);
    int maxRow = 0;
    for (size_t i = 0; i < g_ui.candTexts.size(); ++i) {
        const int row = iw + 12 + MeasureW(hdc, g_ui.fontCand, g_ui.candTexts[i]);
        if (row > maxRow) maxRow = row;
    }
    int w = 24 + maxRow;
    if (g_ui.candPages > 1) {
        const std::wstring pg = std::to_wstring(g_ui.candPageNo) + L"/" +
                                std::to_wstring(g_ui.candPages);
        const int pw = kCandArrowW + 8 + MeasureW(hdc, g_ui.fontSmall, pg) +
                       8 + kCandArrowW + 16;
        if (pw > w) w = pw;
    }
    return w;
}

int CandWindowHeight(HDC hdc)
{
    if (g_ui.candTexts.empty()) return 40;
    // D-20261213-02 候选框长度（高度）固定：按满 pageSize 行定高，条目不足时
    // 下方留白、窗口不随条目数变矮，翻页/候选数变化时不上下跳动。
    int rows = (int)g_ui.candTexts.size();
    if (g_ui.candFullRows > rows) rows = g_ui.candFullRows;
    return 10 + rows * CandRowHeight(hdc) + CandPageBarHeight();
}
}  // namespace

// P5：双缓冲位图/DC 按窗口尺寸缓存，仅在尺寸变化时重建（候选窗每次刷新不重分配）。
static HDC     g_memDc   = nullptr;
static HBITMAP g_memBmp  = nullptr;
static int     g_memW    = 0;
static int     g_memH    = 0;

static void UiPaintWindow(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC hdcScreen = BeginPaint(hwnd, &ps);
    if (hdcScreen == nullptr) return;
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int w = rc.right, h = rc.bottom;
    if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return; }

    // 双缓冲，避免闪烁（DC/位图跨帧复用）
    HDC hdc = g_memDc;
    if (hdc == nullptr) {
        hdc = CreateCompatibleDC(hdcScreen);
        if (hdc == nullptr) { EndPaint(hwnd, &ps); return; }
        g_memDc = hdc;
    }
    if (g_memBmp == nullptr || g_memW != w || g_memH != h) {
        HBITMAP nb = CreateCompatibleBitmap(hdcScreen, w, h);
        if (nb == nullptr) { EndPaint(hwnd, &ps); return; }
        SelectObject(hdc, nb);
        if (g_memBmp != nullptr) DeleteObject(g_memBmp);
        g_memBmp = nb;
        g_memW = w;
        g_memH = h;
    }
    FillRect(hdc, &rc, CachedBrush(kCardBg));   // 底色随皮肤，深色皮肤不留白边
    SetBkMode(hdc, TRANSPARENT);

    if (hwnd == g_ui.hwndStatus) {
        // 胶囊状态条 / 收起图标：皮肤卡片（可渐变）
        FillRoundRectV(hdc, rc, kCardBg, kCardBg2, kBorder,
                       g_ui.statusCollapsed && !g_ui.statusHover ? kRadius / 2 + 6
                                                                 : kRadius + 4);
        if (g_ui.statusCollapsed && !g_ui.statusHover) {
            // 收起态：只有一个圆角方块图标（abclogo），悬停即展开
            const COLORREF bg = g_ui.chinese ? kAccent : kMuted;
            RECT badge = { 2, 2, w - 2, h - 2 };
            FillRoundRect(hdc, badge, kCardBg, bg, 9);
            HICON logo = StatusLogo();
            if (logo != nullptr) {
                DrawIconEx(hdc, badge.left + 3, badge.top + 3, logo,
                           (badge.right - badge.left) - 6, (badge.bottom - badge.top) - 6,
                           0, nullptr, DI_NORMAL);
            } else {
                HFONT old = (HFONT)SelectObject(hdc, g_ui.font);
                SetTextColor(hdc, kBadgeText);
                RECT br = badge;
                DrawTextW(hdc, g_ui.chinese ? L"中" : L"英", -1, &br,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(hdc, old);
            }
        } else {
            // 展开态：蓝色徽标 + 全角/标点/方案 + 右侧收起按钮（‹）
            LayoutStatus(hdc, h, true, &g_ui.statusCollapse, &g_ui.statusItems);
        }
    } else if (hwnd == g_ui.hwndCode) {
        // 编码窗三段纯色（2026-12-08）：
        //   已锁定词（黑） + 待选段首选词（蓝高亮） + 剩余编码（黑）。
        // 编码文字统一纯色、无透明度/渐变；浅色主题纯黑、深色主题用主题文字色。
        FillRoundRectV(hdc, rc, kCardBg, kCardBg2, kBorder, kRadius + 1);
        HFONT old = (HFONT)SelectObject(hdc, g_ui.font);
        SetBkMode(hdc, TRANSPARENT);
        int x = 12;
        const int y = (h - MeasureW(hdc, g_ui.font, L"中")) / 2;
        const COLORREF codeColor = CodeTextRef();
        auto drawPart = [&](const std::wstring& s, COLORREF color, bool ellipsis) {
            if (s.empty()) return;
            SetTextColor(hdc, color);
            RECT tr = { x, y, w - 10, h };
            SIZE sz = {};
            GetTextExtentPoint32W(hdc, s.c_str(), (int)s.size(), &sz);
            DrawTextW(hdc, s.c_str(), -1, &tr,
                      DT_LEFT | DT_NOPREFIX | DT_SINGLELINE |
                      (ellipsis ? DT_END_ELLIPSIS : 0));
            x += sz.cx;
        };
        drawPart(g_ui.codeConv, codeColor, false);
        if (!g_ui.codeConv.empty() && !g_ui.codePendWord.empty()) {
            // 已锁定段与待选段之间的分隔线（只绘制，不计入文本宽度）
            RECT sepLine = { x + 2, y + 2, x + 3, h - y - 2 };
            FillRect(hdc, &sepLine, CachedBrush(codeColor));
            x += 5;
        }
        drawPart(g_ui.codePendWord, kSelText, false);   // 待选词：蓝色高亮
        drawPart(g_ui.codePending, codeColor, true);    // 余码：编码文字色
        SelectObject(hdc, old);
    } else if (hwnd == g_ui.hwndCand) {
        // 候选窗：竖排列表（QQ 拼音 ABC 风格），每行「序号 + 候选」，底部翻页条
        FillRoundRectV(hdc, rc, kCardBg, kCardBg2, kBorder, kRadius);
        g_ui.candItems.clear();          // 重建点击命中区（与本次绘制一致）
        g_ui.candPrev = g_ui.candNext = g_ui.candPageBox = RECT{ 0, 0, 0, 0 };
        const int rowH  = CandRowHeight(hdc);
        const int idxW  = CandIndexWidth(hdc);
        const int barH  = CandPageBarHeight();
        int y = 5;
        for (size_t i = 0; i < g_ui.candTexts.size(); ++i) {
            const bool sel = ((int)i == g_ui.candSel);
            const bool hov = ((int)i == g_ui.candHoverRow);
            RECT row = { 4, y, w - 4, y + rowH };
            if (sel || hov) FillRoundRect(hdc, row, kSelBg, kSelBg, 6);
            g_ui.candItems.push_back(row);        // 整行可点，不必精确点字

            HFONT old = (HFONT)SelectObject(hdc, g_ui.fontSmall);
            SetTextColor(hdc, sel ? kSelText : kIndex);
            const std::wstring num = std::to_wstring(i + 1);
            RECT ir = { 8, y, 8 + idxW, y + rowH };
            DrawTextW(hdc, num.c_str(), -1, &ir, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, g_ui.fontCand);
            SetTextColor(hdc, sel ? kSelText : (hov ? kAccent : kText));
            RECT tr = { 8 + idxW + 10, y, w - 10, y + rowH };
            DrawTextW(hdc, g_ui.candTexts[i].c_str(), -1, &tr,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(hdc, old);
            y += rowH;
        }
        if (barH > 0) {
            // 底部翻页条：‹ 上一页 | 页码 | 下一页 ›，三个独立命中区
            const int by = h - barH - 2;
            const bool atFirst = (g_ui.candPageNo <= 1);
            const bool atLast  = (g_ui.candPageNo >= g_ui.candPages);
            const std::wstring pgNum = std::to_wstring(g_ui.candPageNo) + L"/" +
                                       std::to_wstring(g_ui.candPages);
            HFONT old = (HFONT)SelectObject(hdc, g_ui.fontSmall);
            const int pw = MeasureW(hdc, g_ui.fontSmall, pgNum);
            const int cx = w / 2;
            g_ui.candPrev    = { cx - pw / 2 - 8 - kCandArrowW, by, cx - pw / 2 - 8, by + barH };
            g_ui.candPageBox = { cx - pw / 2 - 6, by, cx + pw / 2 + 6, by + barH };
            g_ui.candNext    = { cx + pw / 2 + 8, by, cx + pw / 2 + 8 + kCandArrowW, by + barH };

            if (g_ui.candHover == 0 && !atFirst)
                FillRoundRect(hdc, g_ui.candPrev, kSelBg, kSelBg, 5);
            if (g_ui.candHover == 1 && !atLast)
                FillRoundRect(hdc, g_ui.candNext, kSelBg, kSelBg, 5);

            SetTextColor(hdc, atFirst ? kOff : (g_ui.candHover == 0 ? kSelText : kMuted));
            RECT pr = g_ui.candPrev;
            DrawTextW(hdc, L"\u2039", -1, &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            SetTextColor(hdc, kIndex);
            RECT nr = g_ui.candPageBox;
            DrawTextW(hdc, pgNum.c_str(), -1, &nr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            SetTextColor(hdc, atLast ? kOff : (g_ui.candHover == 1 ? kSelText : kMuted));
            RECT xr = g_ui.candNext;
            DrawTextW(hdc, L"\u203A", -1, &xr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, old);
        }
    }

    BitBlt(hdcScreen, 0, 0, w, h, hdc, 0, 0, SRCCOPY);
    EndPaint(hwnd, &ps);
}

// ---------------------------------------------------------------------------
// 状态条位置 / 收起状态持久化：%APPDATA%\AbcIme\ui.txt（一行：anchorX anchorY collapsed）
// 保证下次登录后仍停在爸爸拖到的位置与形态。
// ---------------------------------------------------------------------------
static std::wstring UiPrefFile()
{
    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return std::wstring();
    std::wstring dir = std::wstring(buf) + L"\\AbcIme";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\ui.txt";
}

static void LoadStatusPrefs()
{
    const std::wstring p = UiPrefFile();
    if (p.empty()) return;
    FILE* f = _wfopen(p.c_str(), L"rb");
    if (f == nullptr) return;
    int x = 0, y = 0, collapsed = 0;
    if (fscanf(f, "%d %d %d", &x, &y, &collapsed) == 3) {
        if (x > 0 && y > 0) {
            g_ui.statusAnchor    = { x, y };
            g_ui.statusAnchorSet = true;
        }
        g_ui.statusCollapsed = (collapsed != 0);
    }
    fclose(f);
}

static void SaveStatusPrefs()
{
    const std::wstring p = UiPrefFile();
    if (p.empty()) return;
    FILE* f = _wfopen(p.c_str(), L"wb");
    if (f == nullptr) return;
    fprintf(f, "%ld %ld %d\n", (long)g_ui.statusAnchor.x, (long)g_ui.statusAnchor.y,
            g_ui.statusCollapsed ? 1 : 0);
    fclose(f);
}

static LRESULT CALLBACK UiWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    const bool interactive = (hwnd == g_ui.hwndCand) || (hwnd == g_ui.hwndStatus);
    const bool isStatus    = (hwnd == g_ui.hwndStatus);
    switch (msg) {
    case WM_PAINT:        UiPaintWindow(hwnd); return 0;
    case WM_ERASEBKGND:   return 1;
    case WM_ABC_APPLY_UI:
        // A1：wp=1 携带 AbcSettings*（设置线程 → UI 线程）：写内存 + 落盘 + 重载资源
        //     wp=2         取当前设置副本；wp=0 仅重载资源（旧调用）
        if (wp == 1 && lp != 0) {
            auto* s = reinterpret_cast<AbcSettings*>(lp);
            g_set = *s;
            const bool ok = AbcSaveSettings();
            AbcApplyToUi();
            return ok ? 1 : 0;
        }
        if (wp == 2 && lp != 0) {
            *reinterpret_cast<AbcSettings*>(lp) = g_set;
            return 1;
        }
        AbcApplyToUi();
        return 0;
    case WM_NCHITTEST:
        // 候选窗点选上屏、状态条点选/拖动；编码窗保持穿透。
        return interactive ? HTCLIENT : HTNOWHERE;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;   // 点击不激活本窗口，文档输入焦点保持不变
    case WM_SETCURSOR:
        if (isStatus) {
            POINT pt;
            if (GetCursorPos(&pt)) {
                RECT wr;
                GetWindowRect(hwnd, &wr);
                POINT cp = { pt.x - wr.left, pt.y - wr.top };   // 客户区坐标
                bool onItem = false;
                if (!g_ui.statusCollapsed || g_ui.statusHover) {
                    for (const RECT& r : g_ui.statusItems)
                        if (PtInRect(&r, cp)) { onItem = true; break; }
                    if (PtInRect(&g_ui.statusCollapse, cp)) onItem = true;
                }
                SetCursor(LoadCursorW(nullptr, (LPCWSTR)(onItem ? IDC_HAND : IDC_SIZEALL)));
                return TRUE;
            }
        } else if (interactive) {
            SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_HAND));
            return TRUE;
        }
        break;
    case WM_RBUTTONUP:
        if (isStatus) {
            // 右键菜单：设置属性 / 关于
            HMENU menu = CreatePopupMenu();
            if (menu) {
                AppendMenuW(menu, MF_STRING, 1, L"设置属性...");
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, 2, L"关于智能ABC风格输入法");
                POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
                ClientToScreen(hwnd, &pt);
                SetForegroundWindow(hwnd);
                const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTBUTTON,
                                               pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(menu);
                PostMessageW(hwnd, WM_NULL, 0, 0);
                if (cmd == 1)      AbcOpenSettingsWindow();
                else if (cmd == 2) MessageBoxW(hwnd, L"智能 ABC 风格输入法  v2.0.4\n\n"
                    L"遵循智能 ABC 输入习惯的 x64 / x86 TSF 文字服务：\n"
                    L"全拼 · 简拼 · 混拼 · 双打 · 音形笔形 · v/i 模式 · 词频记忆 · 自造词\n\n"
                    L"复刻自智能 ABC 5.0（Windows 经典输入法）",
                    L"关于", MB_OK | MB_ICONINFORMATION);
            }
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
        if (isStatus) {
            // 按住即可拖动状态条：记录起点与窗口原点，光标是否移动超过阈值再判定
            SetCapture(hwnd);
            g_ui.statusDragging = true;
            g_ui.dragMoved      = false;
            GetCursorPos(&g_ui.dragStart);
            RECT wr;
            GetWindowRect(hwnd, &wr);
            g_ui.dragOrigin.x = wr.left;
            g_ui.dragOrigin.y = wr.top;
            return 0;
        }
        if (interactive) return 0;    // 吞掉，避免系统提示音
        break;
    case WM_MOUSEMOVE:
        if (isStatus) {
            if (g_ui.statusDragging) {
                POINT pt;
                GetCursorPos(&pt);
                const int dx = pt.x - g_ui.dragStart.x;
                const int dy = pt.y - g_ui.dragStart.y;
                if (!g_ui.dragMoved && (dx > 3 || dx < -3 || dy > 3 || dy < -3))
                    g_ui.dragMoved = true;
                if (g_ui.dragMoved)
                    SetWindowPos(hwnd, HWND_TOPMOST, g_ui.dragOrigin.x + dx,
                                 g_ui.dragOrigin.y + dy, 0, 0,
                                 SWP_NOSIZE | SWP_NOACTIVATE);
                return 0;
            }
            if (g_ui.statusCollapsed && !g_ui.statusHover) {
                // 收起为图标时，鼠标悬停即展开
                g_ui.statusHover = true;
                UiReposition();
                InvalidateRect(hwnd, nullptr, TRUE);
            }
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }
        if (hwnd == g_ui.hwndCand) {
            // 悬停翻页箭头：记录并重绘高亮；移出后自动清除
            const POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            int hov = -1;
            if (PtInRect(&g_ui.candPrev, pt))      hov = 0;
            else if (PtInRect(&g_ui.candNext, pt)) hov = 1;
            if (hov != g_ui.candHover) {
                g_ui.candHover = hov;
                InvalidateRect(hwnd, nullptr, TRUE);
            }
            // 清风候选窗鼠标反馈：箭头之外，整行也可悬停高亮
            int rowHov = -1;
            if (hov == -1) {
                for (size_t i = 0; i < g_ui.candItems.size(); ++i) {
                    if (PtInRect(&g_ui.candItems[i], pt)) { rowHov = (int)i; break; }
                }
            }
            if (rowHov != g_ui.candHoverRow) {
                g_ui.candHoverRow = rowHov;
                InvalidateRect(hwnd, nullptr, TRUE);
            }
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }
        break;
    case WM_MOUSELEAVE:
        if (isStatus) {
            if (g_ui.statusHover) {
                // 离开图标区域：收回到图标形态
                g_ui.statusHover = false;
                UiReposition();
                InvalidateRect(hwnd, nullptr, TRUE);
            }
            return 0;
        }
        if (hwnd == g_ui.hwndCand) {
            if (g_ui.candHover != -1 || g_ui.candHoverRow != -1) {
                g_ui.candHover = -1;
                g_ui.candHoverRow = -1;
                InvalidateRect(hwnd, nullptr, TRUE);
            }
            return 0;
        }
        break;
    case WM_LBUTTONUP: {
        if (!interactive) break;
        const POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        if (isStatus) {
            const bool wasDrag = g_ui.statusDragging && g_ui.dragMoved;
            if (g_ui.statusDragging) {
                g_ui.statusDragging = false;
                ReleaseCapture();
            }
            if (wasDrag) {
                // 拖动结束：锚点取窗口右下角，落盘记忆
                RECT wr;
                GetWindowRect(hwnd, &wr);
                g_ui.statusAnchor    = { wr.right, wr.bottom };
                g_ui.statusAnchorSet = true;
                g_ui.statusHover     = false;
                SaveStatusPrefs();
                UiReposition();
                return 0;
            }
            if (g_ui.statusCollapsed && !g_ui.statusHover) {
                // 点图标：展开并固定
                g_ui.statusCollapsed = false;
                SaveStatusPrefs();
                UiReposition();
                InvalidateRect(hwnd, nullptr, TRUE);
                return 0;
            }
            if (PtInRect(&g_ui.statusCollapse, pt)) {
                // 点收起按钮：收成图标
                g_ui.statusCollapsed = true;
                g_ui.statusHover     = false;
                SaveStatusPrefs();
                UiReposition();
                InvalidateRect(hwnd, nullptr, TRUE);
                return 0;
            }
            for (size_t i = 0; i < g_ui.statusItems.size(); ++i) {
                if (PtInRect(&g_ui.statusItems[i], pt)) {
                    // 分段可被设置隐藏，点击分发按 kinds 换算，不用固定下标
                    const int kind = (i < g_ui.statusKinds.size())
                                         ? g_ui.statusKinds[i] : (int)i;
                    if (g_ui.statusClick) g_ui.statusClick(kind);
                    else if (g_activeTip) g_activeTip->ClickStatusItem(kind);
                    break;
                }
            }
            return 0;
        }
        // 候选窗点选/翻页路由给「候选归属者」candOwner（而非 g_activeTip）。
        // 候选窗显示的是 candOwner 产生的候选；焦点漂移/鼠标切窗可能让 g_activeTip
        // 被 Deactivate 清空或指向另一实例，此时用 g_activeTip 路由会命中空指针或
        // 错实例，导致「鼠标无法选择」。candOwner 在候选被隐藏时已清 null，
        // 故候选隐藏时点击自然 no-op，不会误动作。
        if (PtInRect(&g_ui.candPrev, pt)) {
            if (g_ui.candOwner) g_ui.candOwner->ClickCandPage(-1);
            return 0;
        }
        if (PtInRect(&g_ui.candNext, pt)) {
            if (g_ui.candOwner) g_ui.candOwner->ClickCandPage(1);
            return 0;
        }
        for (size_t i = 0; i < g_ui.candItems.size(); ++i) {
            if (PtInRect(&g_ui.candItems[i], pt)) {
                if (g_ui.candOwner) g_ui.candOwner->ClickCandidate((int)i);
                break;
            }
        }
        return 0;
    }
    default:              break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool UiCreateWindows(HINSTANCE hinst)
{
    if (g_ui.hwndStatus != nullptr) return true;
    if (!g_ui.classRegistered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = UiWndProc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
        // 图标资源：abclogo（Alt+Tab / 任务栏预览等使用窗口类图标）
        wc.hIcon   = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_ABC_LOGO), IMAGE_ICON,
                                       0, 0, LR_DEFAULTSIZE | LR_SHARED);
        wc.hIconSm = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_ABC_LOGO), IMAGE_ICON,
                                       16, 16, LR_DEFAULTCOLOR | LR_SHARED);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = kWindowClass;
        if (RegisterClassExW(&wc) == 0) return false;
        g_ui.classRegistered = true;
        // 皮肤决定字体族；缺省微软雅黑，候选字略大、序号/页码小字
        const wchar_t* face = g_skin.font.empty() ? L"Microsoft YaHei UI" : g_skin.font.c_str();
        auto mk = [face](int px, int weight) {
            return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, face);
        };
        // AbcApplyToUi 可能已按设置/皮肤建过：只在缺失时创建，避免重复建对象
        if (!g_ui.font)      g_ui.font      = mk(14, FW_NORMAL);
        if (!g_ui.fontSmall) g_ui.fontSmall = mk(11, FW_NORMAL);
        if (!g_ui.fontCand) {           // AbcApplyToUi 已按设置建过就沿用
            static const int kPx[3] = { 15, 17, 20 };
            g_ui.fontCand = mk(kPx[g_set.candFont >= 0 && g_set.candFont <= 2
                                      ? g_set.candFont : 1], FW_NORMAL);
        }
        if (!g_ui.font || !g_ui.fontCand || !g_ui.fontSmall) return false;
    }
    const DWORD ex = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    const DWORD st = WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    g_ui.hwndStatus = CreateWindowExW(ex, kWindowClass, L"AbcStatus", st,
                                      0, 0, 10, 10, nullptr, nullptr, hinst, nullptr);
    g_ui.hwndCode   = CreateWindowExW(ex, kWindowClass, L"AbcCode", st,
                                      0, 0, 10, 10, nullptr, nullptr, hinst, nullptr);
    g_ui.hwndCand   = CreateWindowExW(ex, kWindowClass, L"AbcCand", st,
                                      0, 0, 10, 10, nullptr, nullptr, hinst, nullptr);
    if (!g_ui.hwndStatus || !g_ui.hwndCode || !g_ui.hwndCand) {
        // 任一窗口创建失败：回滚已建窗口，避免留下半套句柄导致后续状态错乱
        if (g_ui.hwndStatus) { DestroyWindow(g_ui.hwndStatus); g_ui.hwndStatus = nullptr; }
        if (g_ui.hwndCode)   { DestroyWindow(g_ui.hwndCode);   g_ui.hwndCode   = nullptr; }
        if (g_ui.hwndCand)   { DestroyWindow(g_ui.hwndCand);   g_ui.hwndCand   = nullptr; }
        return false;
    }
    LoadStatusPrefs();      // 位置 / 收起形态延续上次
    UiSetStatus();
    return true;
}

void UiDestroyWindows()
{
    if (g_ui.hwndStatus) { DestroyWindow(g_ui.hwndStatus); g_ui.hwndStatus = nullptr; }
    if (g_ui.hwndCode)   { DestroyWindow(g_ui.hwndCode);   g_ui.hwndCode   = nullptr; }
    if (g_ui.hwndCand)   { DestroyWindow(g_ui.hwndCand);   g_ui.hwndCand   = nullptr; }
    // P5：释放缓存的离屏 DC/位图（先删 DC 解除位图选中，再删位图）
    if (g_memDc)  { DeleteDC(g_memDc);   g_memDc  = nullptr; }
    if (g_memBmp) { DeleteObject(g_memBmp); g_memBmp = nullptr; }
    g_memW = g_memH = 0;
    ClearMeasureCache();
    // P4：释放画刷缓存
    for (auto& kv : g_brushCache) if (kv.second) DeleteObject(kv.second);
    g_brushCache.clear();
    g_ui.candOwner = nullptr;   // 候选归属随窗口一起失效（W8）
    if (g_ui.font)      { DeleteObject(g_ui.font);      g_ui.font      = nullptr; }
    if (g_ui.fontCand)  { DeleteObject(g_ui.fontCand);  g_ui.fontCand  = nullptr; }
    if (g_ui.fontSmall) { DeleteObject(g_ui.fontSmall); g_ui.fontSmall = nullptr; }
    if (g_ui.classRegistered && g.module) {
        UnregisterClassW(kWindowClass, (HINSTANCE)g.module);
        g_ui.classRegistered = false;
    }
}

void UiSetStatus()
{
    // 用 | 分段，绘制时跳过第 1 段（已画成蓝底徽标）。
    // statusKinds 与分段一一对应，供点击分发（0中英 1全半角 2标点 3双打），
    // 段被设置隐藏后序号会变，不能再用固定下标判断。
    std::vector<std::wstring> segs;
    std::vector<int> kinds;
    segs.push_back(g_ui.chinese ? L"中" : L"英");
    kinds.push_back(0);
    if (g_set.showFullSeg)  { segs.push_back(g_ui.fullWidth ? L"全角" : L"半角");        kinds.push_back(1); }
    if (g_set.showPunctSeg) { segs.push_back(g_ui.chinesePunct ? L"中文标点" : L"英文标点"); kinds.push_back(2); }
    if (g_set.showSpSeg)    { segs.push_back(g_ui.shuangpin ? L"双打" : L"标准");        kinds.push_back(3); }
    std::wstring s;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (i) s += L"|";
        s += segs[i];
    }
    // 清风 status 单一真相源：文案与分段映射都没变就不重绘、不重排，
    // 避免同一状态被反复设置时指示条抖动/多余绘制。
    if (s == g_ui.statusText && kinds == g_ui.statusKinds) return;
    g_ui.statusText   = s;
    g_ui.statusKinds  = kinds;
    if (g_ui.hwndStatus) {
        InvalidateRect(g_ui.hwndStatus, nullptr, TRUE);
        // 分段文字宽度变化会改变展开态宽度：重新摆放，保持右下角锚点不动
        if (IsWindowVisible(g_ui.hwndStatus)) UiReposition();
    }
}

// W3：选项口径单一来源。编码窗 activeSegLen 与候选生成（BuildOptions）必须用
// 同一套「双拼 / 纯笔形」开关，否则分段高亮长度与候选消费长度会不一致。
// take_first/take_last 只影响候选生成，编码窗传 false 即可。
abc::Options AbcBuildOptions(bool takeFirst, bool takeLast)
{
    abc::Options o;
    o.shuangpin   = g_ui.shuangpin;
    o.take_first  = takeFirst;
    o.take_last   = takeLast;
    o.pure_stroke = g_set.pureStroke;
    return o;
}

void UiSetCode(const std::string& codeUtf8)
{
    UiSetCodeEx("", codeUtf8);
}

void UiSetCode3(const std::string& convUtf8, const std::string& pendWordUtf8,
                const std::string& pendingUtf8)
{
    g_ui.codeConv     = Utf8ToWide(convUtf8);       // 已锁定段（黑）
    g_ui.codePendWord = Utf8ToWide(pendWordUtf8);   // 待选段首选词（蓝）
    g_ui.codePending  = Utf8ToWide(pendingUtf8);    // 剩余编码（黑）
    g_ui.codeText     = g_ui.codeConv + g_ui.codePendWord + g_ui.codePending;
    if (g_ui.hwndCode) InvalidateRect(g_ui.hwndCode, nullptr, TRUE);
}

void UiSetCodeEx(const std::string& convUtf8, const std::string& pendingUtf8)
{
    UiSetCode3(convUtf8, "", pendingUtf8);
}

void UiSetCandidates(const std::vector<std::wstring>& texts, int sel,
                     int pageNo, int pages)
{
    g_ui.candTexts  = texts;
    g_ui.candSel    = sel;
    g_ui.candPageNo = pageNo;
    g_ui.candPages  = pages;
    if (g_ui.hwndCand) InvalidateRect(g_ui.hwndCand, nullptr, TRUE);
}

void UiShow(bool status, bool code, bool cand)
{
    if (!g_ui.hwndStatus) return;
    ShowWindow(g_ui.hwndStatus, status ? SW_SHOWNOACTIVATE : SW_HIDE);
    ShowWindow(g_ui.hwndCode,   code   ? SW_SHOWNOACTIVATE : SW_HIDE);
    ShowWindow(g_ui.hwndCand,   cand   ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (!cand) {
        // 隐藏时清命中区，避免凭空点击
        g_ui.candItems.clear();
        g_ui.candOwner = nullptr;
        g_ui.candPrev = g_ui.candNext = g_ui.candPageBox = RECT{ 0, 0, 0, 0 };
        g_ui.candHover = -1;
        g_ui.candHoverRow = -1;
        // 清风定位基准：候选关闭即丢弃滞回锚点与宽度记忆，下次显示重新量。
        g_ui.hasPlacedCaret = false;
        g_ui.lastCandW = 0;
        g_ui.candFullRows = 0;   // 与 lastCandW 对称：候选隐藏即丢弃满页行高记忆
    }
    if (!status && !code && !cand) ImeLogFlush();   // P6：窗口全隐藏时落盘内存日志
    UiReposition();
}

void UiReposition()
{
    if (!g_ui.hwndStatus) return;
    HDC hdc = GetDC(nullptr);

    // ---------- 状态条：固定在锚点（默认屏幕右下角），完全不跟随光标 ----------
    const bool expanded = !g_ui.statusCollapsed || g_ui.statusHover;
    int statusW = kStatusIconW;
    if (expanded) {
        statusW = LayoutStatus(hdc, kStatusH, false, nullptr, nullptr);
        if (statusW < 120) statusW = 120;
    }
    const int statusH = kStatusH;

    if (!g_ui.statusAnchorSet) {
        // 默认右下角：主显示器工作区（已排除任务栏）右下角内缩 14px
        RECT wa = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        HMONITOR hm = MonitorFromPoint(POINT{ wa.right / 2, wa.bottom / 2 },
                                       MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        if (hm && GetMonitorInfoW(hm, &mi)) wa = mi.rcWork;
        g_ui.statusAnchor    = { wa.right - 14, wa.bottom - 14 };
        g_ui.statusAnchorSet = true;
    }
    POINT anchor = g_ui.statusAnchor;
    RECT swa = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    HMONITOR shm = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO smi = {};
    smi.cbSize = sizeof(smi);
    if (shm && GetMonitorInfoW(shm, &smi)) swa = smi.rcWork;
    int sx = anchor.x - statusW;                 // 右下角为锚点：变大时向左上长
    int sy = anchor.y - statusH;
    if (sx + statusW > swa.right) sx = swa.right - statusW;
    if (sx < swa.left) sx = swa.left;
    if (sy + statusH > swa.bottom) sy = swa.bottom - statusH;
    if (sy < swa.top) sy = swa.top;
    SetWindowPos(g_ui.hwndStatus, HWND_TOPMOST, sx, sy, statusW, statusH, SWP_NOACTIVATE);
    ApplyRoundRegion(g_ui.hwndStatus, expanded ? 15 : 10);

    // ---------- 编码窗 / 候选窗：跟随光标（可关：固定显示在状态条下方） ----------
    int codeW = MeasureW(hdc, g_ui.font, g_ui.codeText) + 36;
    if (codeW < 120) codeW = 120;
    if (codeW > 460) codeW = 460;
    const int codeH = 28;
    int candW = CandWindowWidth(hdc);
    int candH = CandWindowHeight(hdc);
    // 清风 candidate 宽预算借鉴：本次候选显示期间宽度只增不减，
    // 候选字长短变化不再让窗口横向跳动；关闭候选时 UiShow 重置记忆。
    if (IsWindowVisible(g_ui.hwndCand)) {
        if (candW > g_ui.lastCandW) g_ui.lastCandW = candW;
        else if (g_ui.lastCandW > candW) candW = g_ui.lastCandW;
    }
    ReleaseDC(nullptr, hdc);

    RECT sr = {};
    GetWindowRect(g_ui.hwndStatus, &sr);   // 上面刚 SetWindowPos 过，是最新位置
    int x, y;
    if (g_set.candFollow) {
        POINT cp = g_ui.hasCaret ? POINT{ g_ui.caret.left, g_ui.caret.bottom }
                                 : POINT{ 120, 116 };
        // 清风 4px 滞回：组合串变化引起的 <4px 光标微抖沿用上次认可锚点，
        // 避免候选窗随每次重绘跳动；真移动光标才更新基准。
        if (g_ui.hasCaret && g_ui.hasPlacedCaret) {
            const int dx = cp.x - g_ui.placedCaret.x;
            const int dy = cp.y - g_ui.placedCaret.y;
            if (dx > -4 && dx < 4 && dy > -4 && dy < 4) cp = g_ui.placedCaret;
        }
        if (g_ui.hasCaret) {
            g_ui.placedCaret = cp;
            g_ui.hasPlacedCaret = true;
        }
        x = cp.x;
        y = cp.y + 4;
    } else {
        x = sr.left;
        y = sr.bottom + 4;
    }

    // 用光标所在显示器的工作区（排除任务栏）：多显示器 / 高 DPI 下不再算错边界
    RECT wa = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    POINT caretPt = { x, y };
    HMONITOR hm = MonitorFromPoint(caretPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (hm && GetMonitorInfoW(hm, &mi)) wa = mi.rcWork;
    const int availW = wa.right - wa.left;
    if (candW > availW - 16) candW = availW - 16;      // 候选窗不得超过屏幕工作区
    if (candW < 120) candW = 120;
    // 竖排 9 行在高分屏也不矮：屏幕真放不下时按可用高度收缩，避免窗口溢出到屏幕外
    const int availH = wa.bottom - wa.top;
    if (candH > availH - codeH - 40) candH = availH - codeH - 40;
    if (candH < codeH) candH = codeH;

    // 编码窗与候选窗共用左边界，按其中最大宽度收敛，避免右侧溢出屏幕
    int maxW = codeW;
    if (candW > maxW) maxW = candW;
    if (x + maxW > wa.right - 8) x = wa.right - maxW - 8;
    if (x < wa.left + 4) x = wa.left + 4;

    // 默认向下排布；下方放不下就翻到上方，仍放不下则贴顶
    const int totalH = codeH + 6 + candH;
    if (y + totalH > wa.bottom - 4) {
        const int flipBase = g_set.candFollow ? (g_ui.hasCaret ? g_ui.caret.top : y)
                                              : sr.top;
        y = flipBase - totalH - 4;
        if (y < wa.top + 4) y = wa.top + 4;
    }
    if (y < wa.top + 4) y = wa.top + 4;

    SetWindowPos(g_ui.hwndCode, HWND_TOPMOST, x, y, codeW, codeH, SWP_NOACTIVATE);
    SetWindowPos(g_ui.hwndCand, HWND_TOPMOST, x, y + codeH + 6, candW, candH, SWP_NOACTIVATE);
    ApplyRoundRegion(g_ui.hwndCode, 10);
    ApplyRoundRegion(g_ui.hwndCand, 8);
}

void UiUpdateCaretFromContext(ITfContext* pic, TfEditCookie ec)
{
    if (pic == nullptr) return;
    ITfContextView* pView = nullptr;
    if (FAILED(pic->GetActiveView(&pView)) || pView == nullptr) return;
    TF_SELECTION sel = {};
    ULONG fetched = 0;
    if (SUCCEEDED(pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) && sel.range) {
        RECT rc = {};
        BOOL clipped = FALSE;
        if (SUCCEEDED(pView->GetTextExt(ec, sel.range, &rc, &clipped))) {
            if (rc.right > rc.left || rc.bottom > rc.top) {
                g_ui.caret = rc;
                g_ui.hasCaret = true;
            }
        }
        sel.range->Release();
    }
    pView->Release();
}

// ---------------------------------------------------------------------------
// CTextService — IUnknown / 生命周期
// ---------------------------------------------------------------------------
// 进程内活跃 TIP 实例数：只有最后一个实例析构时才销毁共享的自绘窗口（W5）
static LONG s_tipLive = 0;

CTextService::CTextService() : m_ref(1)
{
    std::memset(m_eaten, 0, sizeof(m_eaten));
    InterlockedIncrement(&s_tipLive);
    DllAddRef();
}
CTextService::~CTextService()
{
    UninitTsf();
    // W5：最后一个 TIP 实例退出时才销毁自绘窗口（TSF 线程上下文，非 loader lock），
    // 避免 DllMain(DLL_PROCESS_DETACH) 里调用 DestroyWindow/UnregisterClass。
    if (InterlockedDecrement(&s_tipLive) == 0) UiDestroyWindows();
    DllRelease();
}

STDMETHODIMP CTextService::QueryInterface(REFIID riid, void** ppv)
{
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfTextInputProcessor)) {
        *ppv = static_cast<ITfTextInputProcessor*>(this);
    } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
        *ppv = static_cast<ITfKeyEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfCompositionSink)) {
        *ppv = static_cast<ITfCompositionSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
        *ppv = static_cast<ITfThreadMgrEventSink*>(this);
    } else {
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}
STDMETHODIMP_(ULONG) CTextService::AddRef()  { return (ULONG)InterlockedIncrement(&m_ref); }
STDMETHODIMP_(ULONG) CTextService::Release()
{
    ULONG r = (ULONG)InterlockedDecrement(&m_ref);
    if (r == 0) delete this;
    return r;
}

STDMETHODIMP CTextService::Activate(ITfThreadMgr* ptim, TfClientId tid)
{
    if (m_threadMgr != nullptr) return S_OK;   // 已激活
    if (ptim == nullptr) return E_INVALIDARG;
    m_threadMgr = ptim;
    m_threadMgr->AddRef();
    m_clientId = tid;
    g_activeTip = this;          // 候选窗点选用它上屏
    AbcLoadSettings();           // 每次激活重读设置（含其它进程改过的）
    AbcApplyToUi();
    InitTsf();
    return S_OK;
}

STDMETHODIMP CTextService::Deactivate()
{
    UninitTsf();
    if (g_activeTip == this) g_activeTip = nullptr;
    // 退出前把词频 / 自造词落盘（有改动才写）
    if (g.engineLoaded) g.engine.flushUser();
    ImeLogFlush();   // P6：卸载前把内存中的诊断日志落盘
    return S_OK;
}

// 候选窗点选上屏：鼠标点在第 index 项上（当前页索引）
void CTextService::ClickCandidate(int index)
{
    // W8：候选窗是进程级共享的，必须确认「点的是本实例产生的候选」。
    // 点击由 UiWndProc 按 g_ui.candOwner 路由到归属实例，故此处只校验
    // 归属（candOwner==this）即可——不再要求 g_activeTip==this。旧版同时要求
    // g_activeTip==this：焦点漂移/多实例时 g_activeTip 被 Deactivate 清空或指向
    // 另一实例，点选被拦截，表现为「鼠标无法选择」。candOwner 在候选隐藏时已清
    // null，多实例串文档的风险由归属校验单独兜住，不靠 g_activeTip。
    if (g_ui.candOwner != this) {
        ImeLog("ClickCandidate ignored: owner=%p this=%p",
               (void*)g_ui.candOwner, (void*)this);
        UiShow(true, !g_ui.codeText.empty(), false);
        return;
    }
    if (index < 0 || index >= (int)m_cands.size()) return;
    if (!m_candShown) return;
    // 页内序号 → 全局候选序号（第 2 页起必须换算，否则点第 2 项会错取第 2 个候选）
    // （gcc -Wshadow 清理 2026-11-15：局部变量不得与全局 GlobalState g 同名）
    const int idx = m_page * g_set.pageSize + index;
    if (idx < 0 || idx >= (int)m_cands.size()) return;
    // D-20261214-01：鼠标点选不经过 TSF 按键回调，没有回调 pic 可用。
    // 必须复用「产生这批候选时」记录的 context（m_candPic），否则下游
    // RequestEdit 退回 CurrentContext() 现取焦点——候选窗 WS_EX_NOACTIVATE，
    // 点击瞬间焦点可能漂移/切窗/多实例，取空或错 context 即上屏失败，
    // 表现为「点选不上屏、需再按一次空格」。m_candPic 为空时 CommitByIndex
    // 仍会走既有 CurrentContext 兜底，行为不劣于修复前。
    CommitByIndex(idx, m_candPic);
}

// 候选窗鼠标翻页：delta = -1 上一页 / +1 下一页。到头即停，不环绕。
void CTextService::ClickCandPage(int delta)
{
    // W8：与点选同源校验，非本实例候选不接受翻页（点击按 candOwner 路由，
    // 只校验归属，不强求 g_activeTip==this，见 ClickCandidate 说明）。
    if (g_ui.candOwner != this) return;
    if (!m_candShown || delta == 0) return;
    const int kPageSize = (g_set.pageSize >= 4 && g_set.pageSize <= 9) ? g_set.pageSize : 9;
    const int pages = (int)((m_cands.size() + kPageSize - 1) / kPageSize);
    if (pages <= 1) return;
    int np = m_page + (delta > 0 ? 1 : -1);
    if (np < 0) np = 0;
    if (np > pages - 1) np = pages - 1;
    if (np == m_page) return;
    m_page = np;
    RefreshCandidatePage();      // 重建当前页候选文本 + 页码
    UiShow(true, !g_ui.codeText.empty(), true);
    UiReposition();
}

// 用户数据（词频 + 自造词）存放路径：%APPDATA%\AbcIme\user.tsv
static std::wstring UserStorePathWide()
{
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0 || n >= sizeof(buf) / sizeof(buf[0])) return std::wstring();
    std::wstring dir(buf, n);
    dir += L"\\AbcIme";
    CreateDirectoryW(dir.c_str(), nullptr);   // 已存在时返回 FALSE，忽略
    return dir + L"\\user.tsv";
}

static bool EnsureEngineStatic();   // 引擎加载（无实例依赖，实现在下方）

bool CTextService::EnsureEngine()
{
    return EnsureEngineStatic();
}

// 后台冷词补全线程（照老方案 Tier0，2026-12-10）：
// 同步 load() 已建好 Tier0 热档小 index_（首键 ~67ms 即用），冷词下标在 coldPending_。
// 本线程分块（每块 kChunk 条）调用 loadColdChunk() 补全冷词索引，直至 coldDone()；
// 全程复用 Engine 内部 recursive_mutex，与前台 convert()/按键 安全串行，不引入新锁。
// 单线程即可（48 万条级不需要线程池）。异常/失败路径必须写 ImeLogAlways（不吞异常红线），
// 线程跑完即自然 return（不常驻、不增 refCount、不阻止 DLLCanUnloadNow）。
// 锁饥饿修复（2026-12-10）：块大小 2000 -> 256。旧值单块持锁 ~36ms，235 块紧挨着
// 重抢非公平 recursive_mutex，前台 convert 全程饿死 ~8s。256 条单块持锁 <10ms，
// 配合块间 yield，前台随时能插队拿锁 -> 候选框即时出。
static const size_t kColdChunk = 256;
// 原子守卫：TIP 线程与设置窗口线程可能并发首次进入 EnsureEngineStatic（g.engineLoaded
// 本身是非原子 check-then-act，属既有模式、不在本轮修）。用 CAS 保证后台补全线程
// 全进程只 spawn 一次——即使两个线程同时通过首行检查、都走到 spawn 点，也只有一个
// 真正创建线程，贴合计划 ②D「单线程即可」。
static std::atomic_bool g_coldBgStarted{false};
static void LoadColdBackground()
{
    try {
        std::string err;
        size_t total = 0;
        while (!g.engine.coldDone()) {
            // coldPending()==0 时 loadColdChunk 立即置 coldDone_ 并 return（空队列），
            // 循环自然收敛；非空则补一块 kColdChunk。
            g.engine.loadColdChunk(kColdChunk, &err);
            if (!err.empty()) {
                ImeLogAlways("cold load chunk failed: %s", err.c_str());
                // 失败不无限重试：置日志后跳出，避免后台线程在坏数据上死转。
                break;
            }
            ++total;
            // 块间显式短睡：recursive_mutex 非公平，单纯 yield 只让给同优先级就绪线程，
            // 前台按键线程刚被唤醒时未就绪，会被后台连续重抢饿死（实测慢调用 44 次）。
            // sleep 1ms 给前台确定的抢锁窗口，实测慢调用降到 3 次。1830 块 ×1ms ≈1.8s
            // 后台补全总时长可接受（补全本就在后台，不阻塞首键/候选）。
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (g.engine.coldDone()) {
            ImeLogAlways("cold load done: %zu chunks, all lexeme index built (Tier0 + cold)",
                         total);
            // 锁饥饿可观测：报告整个补全期前台 convert 等锁的最坏时长（修复目标 <50ms）。
            const double maxWait = abc::Engine::maxConvertLockWaitMs();
            if (maxWait > 50.0)
                ImeLogAlways("WARN convert lock wait peaked %.1f ms during cold fill (>50ms target)",
                             maxWait);
            else
                ImeLogAlways("convert lock wait peak %.1f ms during cold fill (OK <50ms)", maxWait);
        }
    } catch (const std::exception& e) {
        // 不吞异常：后台线程崩溃前留下可查证据（code.md 红线：异常不吞）
        ImeLogAlways("cold load EXCEPTION: %s", e.what());
    } catch (...) {
        ImeLogAlways("cold load UNKNOWN exception (non std::exception)");
    }
}

// 引擎加载（无实例依赖，设置窗口与 TIP 实例共用）
static bool EnsureEngineStatic()
{
    if (g.engineLoaded) return true;
    std::string err;
    const std::wstring dir = DllDirWide() + L"\\data";
    // Tier0 热频词加载（照老方案，2026-12-10）：load() 内部走 finishFromTsv() 分档——
    // words/sentences 第 2 列词频 w>=阈值 的热词同步建小 index_（~115K key，首键 ~67ms），
    // 冷词下标入 coldPending_ 队列；不再默认读 154MB abc.idx 映射（旧 idx 快路已在
    // abc_core::load 里降为 setPreferIndex(true) 的可选回退分支，v1 死代码保留）。
    // 审查 🔴3：加载失败/数据不全必须留下可查证据，不能「能用但只有 20 个词」
    // 却日志一片干净。引擎仍以内置兜底数据保持可用，AbcEngineEnsure() 返回 false。
    // 审查 5.6-2：以下致命诊断走 ImeLogAlways，默认（debugLog=false）也写日志。
    // ②B（照老方案，2026-12-10）：把 settings.ini 的 Tier0 阈值接到引擎（不硬编码进业务逻辑）。
    // g_set.hotWordMin/hotSentMin 默认 5000/5000 = A 档推荐，可在 %APPDATA%\AbcIme\settings.ini
    // 的 [settings] 节覆盖（紧档 5000/8000、宽档 3000/8000）；改后需重启进程才重新加载引擎生效。
    // 防御性 AbcLoadSettings()：EnsureEngineStatic 首调可能来自设置窗口线程而非 Activate()，
    // 此处确保 g_set 已被 ini 填充（幂等读同一文件），再取当前值设阈值；缺 ini 时默认兜底。
    AbcLoadSettings();
    g.engine.setHotThresholds(g_set.hotWordMin, g_set.hotSentMin);
    g.engineLoaded = g.engine.load(WideToUtf8(dir), &err);
    if (!g.engineLoaded || !err.empty())
        ImeLogAlways("engine load: %s (dir=%ls)",
                     err.empty() ? "FAILED" : err.c_str(), dir.c_str());
    // 审查 🔴4：APPDATA 取不到时原来会静默地把用户数据丢在内存里，永不落盘
    const std::wstring store = UserStorePathWide();
    if (store.empty())
        ImeLogAlways("user store path unavailable (APPDATA missing): user data will NOT persist");
    g.engine.setUserStore(WideToUtf8(store));
    if (!store.empty() && !g.engine.importUser(WideToUtf8(store)))
        ImeLogAlways("importUser failed or bad format: %ls", store.c_str());
    g.engine.decayFreq(0.9, 200);   // 读回的词频做一次衰减，避免老词长期霸榜
    // W23：统计缺读音降级收录的词条数（生僻字），便于补 pinyin.tsv
    const size_t missPy = g.engine.lexMissingPy();
    if (missPy > 0)
        ImeLogAlways("lex: %zu 条词因缺读音降级为首字索引（建议补 pinyin.tsv）", missPy);
    // Tier0：加载成功且仍有冷词待补 -> 起单个后台线程分块补全（detach，跑完即止）。
    // 只在此处 spawn：g.engineLoaded 幂等首行保证后续 EnsureEngineStatic 直接 return，
    // 天然只起一个后台线程。补完前 ~3s 窗口低频词暂缺（热频/单字/常用联想即时全齐、
    // 排序正确），coldDone_ 后词频排序自然补齐（见实施计划 ②D / 2.4 项 1）。
    if (g.engineLoaded && g.engine.coldPending() > 0) {
        // CAS 原子守卫：只有一个线程能成功把 false->true 并 spawn，其余直接跳过。
        bool expected = false;
        if (g_coldBgStarted.compare_exchange_strong(expected, true)) {
            ImeLogAlways("Tier0 ready: %zu cold lexeme queued for background fill",
                         g.engine.coldPending());
            std::thread(LoadColdBackground).detach();
        }
    }
    return g.engineLoaded;
}

// ---------------------------------------------------------------------------
// 设置窗口用的引擎服务（声明于 abc_settings.h）
// ---------------------------------------------------------------------------
bool AbcEngineEnsure()      { return EnsureEngineStatic(); }
int  AbcLexCount()          { return g.engineLoaded ? (int)g.engine.lexSize() : 0; }
int  AbcCustomCount()
{
    if (!g.engineLoaded) return 0;
    int n = 0;
    for (const auto& kv : g.engine.custom()) n += (int)kv.second.size();
    return n;
}
int  AbcFreqCount()         { return g.engineLoaded ? (int)g.engine.freq().size() : 0; }
bool AbcImportUserFile(const std::string& pathUtf8)
{
    if (!EnsureEngineStatic() || !g.engine.importUser(pathUtf8)) return false;
    g.engine.touchUser();
    g.engine.flushUser();
    return true;
}
bool AbcExportUserFile(const std::string& pathUtf8)
{
    if (!EnsureEngineStatic()) return false;
    return g.engine.exportUser(pathUtf8);
}
bool AbcClearUserData()
{
    if (!EnsureEngineStatic()) return false;
    g.engine.clearCustom();
    g.engine.resetFreq();
    g.engine.touchUser();
    g.engine.flushUser();
    return true;
}
bool AbcResetFreq()
{
    if (!EnsureEngineStatic()) return false;
    g.engine.resetFreq();
    g.engine.touchUser();
    g.engine.flushUser();
    return true;
}

// 设置 -> 运行中的 UI：初始状态、候选字体、状态栏分段
void AbcApplyToUi()
{
    g_ui.chinese      = g_set.startChinese;
    g_ui.fullWidth    = g_set.startFull;
    g_ui.chinesePunct = g_set.startCnPunct;
    g_ui.shuangpin    = g_set.shuangpin;

    // 皮肤：先重载配色，再按皮肤指定的字体重建三个字体（候选小 15 / 中 17 / 大 20px）
    AbcReloadSkin();
    const wchar_t* face = g_skin.font.empty() ? L"Microsoft YaHei UI" : g_skin.font.c_str();
    static const int kCandPx[3] = { 15, 17, 20 };
    const int px = kCandPx[g_set.candFont < 0 || g_set.candFont > 2 ? 1 : g_set.candFont];
    auto mk = [face](int size, int weight) {
        return CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
    };
    auto swapFont = [](HFONT& slot, HFONT nf) {
        if (nf == nullptr) return;
        if (slot != nullptr) DeleteObject(slot);
        slot = nf;
    };
    swapFont(g_ui.font,      mk(14, FW_NORMAL));
    swapFont(g_ui.fontSmall, mk(11, FW_NORMAL));
    swapFont(g_ui.fontCand,  mk(px, FW_NORMAL));
    ClearMeasureCache();   // P5：字体句柄已重建，旧宽度缓存作废

    // 配色和字体都换了：三窗全量重绘
    if (g_ui.hwndStatus) InvalidateRect(g_ui.hwndStatus, nullptr, TRUE);
    if (g_ui.hwndCode)   InvalidateRect(g_ui.hwndCode,   nullptr, TRUE);
    if (g_ui.hwndCand)   InvalidateRect(g_ui.hwndCand,   nullptr, TRUE);

    UiSetStatus();
    UiReposition();
}

void AbcRequestApplyToUi()
{
    // 优先投递到拥有自绘窗口的 UI 线程；三个窗口都不存在（TIP 尚未激活）时
    // 没有可竞争的绘制，直接同步应用内存状态即可。
    HWND h = g_ui.hwndStatus ? g_ui.hwndStatus
           : (g_ui.hwndCode ? g_ui.hwndCode : g_ui.hwndCand);
    if (h != nullptr) {
        PostMessageW(h, WM_ABC_APPLY_UI, 0, 0);
        return;
    }
    AbcApplyToUi();
}

bool CTextService::InitTsf()
{
    if (m_threadMgr == nullptr) return false;
    if (FAILED(m_threadMgr->QueryInterface(IID_ITfKeystrokeMgr,
                                           reinterpret_cast<void**>(&m_keystrokeMgr))) || !m_keystrokeMgr)
        return false;
    // fForeground = TRUE：仅在前台（本 TIP 激活）时接收按键
    m_keystrokeMgr->AdviseKeyEventSink(m_clientId, static_cast<ITfKeyEventSink*>(this), TRUE);

    m_threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&m_srcThreadMgr));
    if (m_srcThreadMgr) {
    m_srcThreadMgr->AdviseSink(IID_ITfThreadMgrEventSink,
                               static_cast<ITfThreadMgrEventSink*>(this),
                               &m_threadMgrCookie);
    }
    // 改动2（2026-12-09）：删除 InitTsf() 内的 EnsureEngine()，改为首次按键
    // 在 AppendCode() 里加载。TSF 会在每个加载本 TIP 的进程里 InitTsf，
    // explorer 地址栏获焦点即同步 load 词库会阻塞主线程；懒加载消除该卡顿。
    UiCreateWindows(reinterpret_cast<HINSTANCE>(g.module));
    UiSetStatus();
    // 不在这里无条件显示状态条：TSF 会在每个加载了本 TIP 的进程里各建一份，
    // 全显示就会在屏幕上留下多条指示条。显示由 OnSetFocus(TRUE) 控制。
    UiShow(false, false, false);
    return true;
}

void CTextService::UninitTsf()
{
    // W5：卸载/失焦时不能直接 Release 组合区（应用侧组合会残留）。
    // 先在 TSF 线程排一个异步取消会话（会话自持上下文与组合引用），
    // 再按原顺序摘 sink、释放引用。
    // m_ref > 0：析构路径（Release 已把引用减到 0）不得再排会话——
    // CEditSession 会对 owner AddRef，把正在析构的对象「复活」导致二次 delete。
    if (m_composition != nullptr && m_threadMgr != nullptr && m_ref > 0) {
        if (!RequestEdit(EditOp::CancelComposition, L"", nullptr, true))
            ImeLogAlways("UninitTsf: cancel composition request FAILED - may linger");
    }
    if (m_keystrokeMgr) {
        m_keystrokeMgr->UnadviseKeyEventSink(m_clientId);
        m_keystrokeMgr->Release();
        m_keystrokeMgr = nullptr;
    }
    if (m_srcThreadMgr) {
        if (m_threadMgrCookie) m_srcThreadMgr->UnadviseSink(m_threadMgrCookie);
        m_threadMgrCookie = 0;
        m_srcThreadMgr->Release();
        m_srcThreadMgr = nullptr;
    }
    if (m_composition) { m_composition->Release(); m_composition = nullptr; }
    m_compState = CompState::None;                 // 组合引用已释放，逻辑状态必须同步归零
    // D-20261214-01：释放候选产生时记录的 context（Deactivate/析构都会走到）。
    if (m_candPic) { m_candPic->Release(); m_candPic = nullptr; }
    m_keepOnTerminate = false;
    if (m_threadMgr) { m_threadMgr->Release(); m_threadMgr = nullptr; }
    // 只隐藏不销毁：同一进程内可能同时存在多个 TIP 实例，
    // 某个实例 Deactivate 就销毁窗口会让其它实例的窗口句柄失效（表现为指示条残缺/残留）。
    // 窗口在最后一个实例析构时统一销毁（W5，见 ~CTextService）。
    UiShow(false, false, false);
}

ITfContext* CTextService::CurrentContext()
{
    if (m_threadMgr == nullptr) return nullptr;
    ITfDocumentMgr* pdim = nullptr;
    if (FAILED(m_threadMgr->GetFocus(&pdim)) || pdim == nullptr) return nullptr;
    ITfContext* pic = nullptr;
    if (FAILED(pdim->GetTop(&pic)) || pic == nullptr) {
        pdim->GetBase(&pic);
    }
    pdim->Release();
    return pic;   // 由 GetTop/GetBase AddRef
}

// D-20261214-01：记录产生本批候选时的 TSF context（自己持一份引用）。
// 键盘路径的 pic 来自按键回调、最可靠；鼠标点选候选窗没有回调 pic，
// 复用这份记录才能把汉字写回产生候选的那个文档，而不是 CurrentContext()
// 在点击瞬间现取的焦点（候选窗 WS_EX_NOACTIVATE，焦点可能已漂移）。
void CTextService::RememberCandContext(ITfContext* pic)
{
    if (pic == m_candPic) return;                 // 同一 context 不反复换引用
    if (m_candPic) { m_candPic->Release(); m_candPic = nullptr; }
    if (pic) { pic->AddRef(); m_candPic = pic; }
}

void CTextService::SetCaretRect(const RECT& rc)
{
    g_ui.caret = rc;
    g_ui.hasCaret = true;
}

bool CTextService::RequestEdit(EditOp op, const std::wstring& text, ITfContext* picCtx,
                               bool forceAsync)
{
    // 优先用调用方给的 context（按键回调里 TSF 传进来的那个才保证可写）
    ITfContext* pic = picCtx;
    if (pic == nullptr) pic = CurrentContext();
    else                pic->AddRef();      // 统一成「自己持有一份引用」的约定
    if (pic == nullptr) return false;
    // 需要 composition 的操作：把当前 composition 一并交给会话。
    // 会话自己 AddRef —— 即使调用方随后立刻清空成员，异步执行时依然有效。
    ITfComposition* comp = nullptr;
    if (op == EditOp::SetCompositionText || op == EditOp::CommitComposition ||
        op == EditOp::CancelComposition)
        comp = m_composition;

    CEditSession* ses = new (std::nothrow) CEditSession(this, op, text, pic, comp);
    if (ses == nullptr) { pic->Release(); return false; }

    HRESULT hrSession = E_FAIL;
    HRESULT hr = E_FAIL;
    // 选字上屏（Commit/CancelComposition）必须异步排队：同步 EndComposition 发生在
    // 按键回调内部，当前按键的 WM_CHAR 会在 composition 结束后穿透到应用——虚拟屏
    // 实测 4/4 用例都多写一个选字键（数字 1 / 空格）。清风经 IPC 提交天然异步，
    // 这里对齐同一时序：先返回 eaten=TRUE，会话在按键处理完成后才写文档。
    const bool mustAsync = (op == EditOp::CommitComposition ||
                            op == EditOp::CancelComposition || forceAsync);
    if (!mustAsync) {
        hr = pic->RequestEditSession(m_clientId, ses, TF_ES_READWRITE | TF_ES_SYNC, &hrSession);
        if (SUCCEEDED(hr)) {
            // 清风 tsf-commit-edit-session-notes 判据：会话「跑没跑过」与「写没写成」
            // 分开看。Word/WPS 文档锁下宿主可能把 hrSession 报成失败，但会话实际
            // 已执行并写入；此时若按失败处理会重投同一操作，造成双写。
            const bool executed = ses->WasExecuted();
            const bool success  = ses->WasSuccessful();
            if (FAILED(hrSession))
                ImeLog("RequestEdit op=%d sync hr=0x%08lX executed=%d success=%d",
                       (int)op, (unsigned long)hrSession, (int)executed, (int)success);
            ses->Release();
            pic->Release();
            return success || SUCCEEDED(hrSession);
        }
        // 同步请求被拒（Word / WPS 文档被占用时常见 TS_E_SYNCHRONOUS）。
        // 改走异步排队：会话对象必须活到 DoEditSession 执行完，由它自己减引用，
        // 否则对象已销毁 —— 表现就是「Word/WPS 里敲字什么都不出来」。
        ImeLog("RequestEdit op=%d SYNC refused hr=0x%08lX -> async", (int)op,
               (unsigned long)hr);
    }
    ses->SetSelfRelease(true);
    hr = pic->RequestEditSession(m_clientId, ses, TF_ES_READWRITE | TF_ES_ASYNC, &hrSession);
    if (FAILED(hr)) {
        ImeLog("RequestEdit op=%d ASYNC refused hr=0x%08lX", (int)op, (unsigned long)hr);
        ses->SetSelfRelease(false);
        ses->Release();
        pic->Release();
        return false;
    }
    pic->Release();
    return true;   // 已排队，结果在 DoEditSession 里才知道
}

// ---------------------------------------------------------------------------
// 上屏 / composition
// ---------------------------------------------------------------------------
HRESULT CTextService::DoInsertText(TfEditCookie ec, ITfContext* pic, const std::wstring& text)
{
    if (text.empty()) return S_OK;
    // 首选 ITfInsertAtSelection（记事本、浏览器等走这条）
    ITfInsertAtSelection* pias = nullptr;
    if (SUCCEEDED(pic->QueryInterface(IID_ITfInsertAtSelection,
                                      reinterpret_cast<void**>(&pias))) && pias) {
        // 有些应用（WPS 文档控件）对 dwFlags=0 的「要求返回 range」不实现，
        // 再试一次 TF_IAS_NOQUERY（只要插入、不查范围）。
        const DWORD flags[2] = { 0u, (DWORD)TF_IAS_NOQUERY };
        for (int i = 0; i < 2; ++i) {
            ITfRange* pRange = nullptr;
            HRESULT hr = pias->InsertTextAtSelection(ec, flags[i], text.c_str(),
                                                     (LONG)text.size(), &pRange);
            if (SUCCEEDED(hr)) {
                // 关键修复（全角数字/标点/字母光标不前移）：InsertTextAtSelection 只
                // 把文本写进选区，不保证把文档光标推进到文本末尾。若不手动 SetSelection，
                // 后续输入的字会插到刚写入字符的前面（症状：全角数字后光标不动、
                // 后输入的文字排在前面）。与下方 fallback 路径保持一致的收尾方式。
                if (pRange) {
                    // flags=0 时 pRange 指向刚插入的文本段，折叠到末尾即插入终点。
                    pRange->Collapse(ec, TF_ANCHOR_END);
                    TF_SELECTION sel = {};
                    sel.range = pRange;
                    sel.style.ase = TF_AE_NONE;
                    sel.style.fInterimChar = FALSE;
                    pic->SetSelection(ec, 1, &sel);
                    pRange->Release();
                } else {
                    // NOQUERY 或宿主不返回 range：重取当前选区并折叠到末尾，
                    // 至少把光标钉在插入点，避免停在更前面。
                    TF_SELECTION sel = {};
                    ULONG fetched = 0;
                    if (SUCCEEDED(pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched))
                        && sel.range) {
                        sel.range->Collapse(ec, TF_ANCHOR_END);
                        sel.style.ase = TF_AE_NONE;
                        sel.style.fInterimChar = FALSE;
                        pic->SetSelection(ec, 1, &sel);
                        sel.range->Release();
                    }
                }
                pias->Release();
                return S_OK;
            }
            if (pRange) pRange->Release();
        }
        pias->Release();
    }
    // 兜底：Word / WPS 对 InsertTextAtSelection 支持不完整时，直接改写选区并收起光标
    TF_SELECTION sel = {};
    ULONG fetched = 0;
    if (FAILED(pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) || sel.range == nullptr) {
        ImeLog("DoInsertText: GetSelection failed -> text lost");
        return E_FAIL;
    }
    HRESULT hr = sel.range->SetText(ec, 0, text.c_str(), (LONG)text.size());
    if (SUCCEEDED(hr)) {
        sel.range->Collapse(ec, TF_ANCHOR_END);
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        pic->SetSelection(ec, 1, &sel);
    }
    sel.range->Release();
    return hr;
}

HRESULT CTextService::DoStartComposition(TfEditCookie ec, ITfContext* pic, const std::wstring& text)
{
    ITfContextComposition* pcc = nullptr;
    if (FAILED(pic->QueryInterface(IID_ITfContextComposition,
                                   reinterpret_cast<void**>(&pcc))) || !pcc) {
        m_compState = CompState::None;
        m_compFallback = true;    // 该上下文不支持 composition：编码只显示在候选窗
        ImeLog("DoStartComposition: no ITfContextComposition -> fallback to UI-only");
        return E_FAIL;
    }
    ITfRange* pRange = nullptr;
    TF_SELECTION sel = {};
    ULONG fetched = 0;
    if (SUCCEEDED(pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)))
        pRange = sel.range;   // 借用引用，稍后释放

    ITfComposition* pComp = nullptr;
    HRESULT hr = pcc->StartComposition(ec, pRange,
                                       static_cast<ITfCompositionSink*>(this), &pComp);
    if (SUCCEEDED(hr) && pComp) {
        ITfRange* pcr = nullptr;
        if (SUCCEEDED(pComp->GetRange(&pcr)) && pcr) {
            pcr->SetText(ec, 0, text.c_str(), (LONG)text.size());
            // Word / WPS 要求 composition 范围收起，否则后续定位异常、上屏丢字
            pcr->Collapse(ec, TF_ANCHOR_END);
            TF_SELECTION s2 = sel;
            s2.range = pcr;
            s2.style.ase = TF_AE_NONE;
            s2.style.fInterimChar = FALSE;
            pic->SetSelection(ec, 1, &s2);
            pcr->Release();
        } else {
            hr = E_FAIL;
        }
    }
    if (pRange) pRange->Release();
    pcc->Release();

    if (SUCCEEDED(hr) && pComp) {
        if (m_composition) { m_composition->Release(); m_composition = nullptr; }
        m_composition = pComp;       // 保留引用
        m_compState = CompState::Active;
        m_compFallback = false;
    } else {
        // StartComposition 成功但后续 GetRange/SetText 失败：必须先结束组合区，
        // 否则文档里留下永久组合，后续输入全落进组合区（表现为“打不出字”）。
        if (pComp) { pComp->EndComposition(ec); pComp->Release(); pComp = nullptr; }
        m_compState = CompState::None;
        m_compFallback = true;       // 建不起来就当纯 UI 输入，绝不把编码字母写进文档
        ImeLog("DoStartComposition FAILED hr=0x%08lX -> fallback to UI-only",
               (unsigned long)hr);
    }
    return hr;
}

HRESULT CTextService::DoSetCompositionText(TfEditCookie ec, ITfContext* pic,
                                           const std::wstring& text, ITfComposition* comp)
{
    (void)pic;
    // 发起请求时 composition 可能还在异步队列里（还没建起来），执行时再取一次成员。
    // TSF 对同一上下文的编辑会话是串行执行的，所以此刻的成员一定是最新已建立的那个。
    ITfComposition* c = (comp != nullptr) ? comp : m_composition;
    if (c == nullptr) return S_OK;       // 编码已由编码窗显示，无需写文档
    ITfRange* pcr = nullptr;
    HRESULT hr = S_OK;
    if (SUCCEEDED(c->GetRange(&pcr)) && pcr) {
        hr = pcr->SetText(ec, 0, text.c_str(), (LONG)text.size());
        // 写入失败时不要折叠，避免把光标移到错误位置
        if (SUCCEEDED(hr)) pcr->Collapse(ec, TF_ANCHOR_END);
        pcr->Release();
    }
    return hr;
}

HRESULT CTextService::DoCommitComposition(TfEditCookie ec, ITfContext* pic,
                                          const std::wstring& text, ITfComposition* comp)
{
    ITfComposition* c = (comp != nullptr) ? comp : m_composition;
    bool ok = false;
    HRESULT hrRet = S_OK;
    if (c != nullptr) {
        ITfRange* pcr = nullptr;
        if (SUCCEEDED(c->GetRange(&pcr)) && pcr) {
            if (SUCCEEDED(pcr->SetText(ec, 0, text.c_str(), (LONG)text.size()))) {
                pcr->Collapse(ec, TF_ANCHOR_END);
                // 清风 commit 顺序：SetText → Collapse → SetSelection → EndComposition。
                // 真机 2026-12-06：只折叠临时 range 不设文档选区，光标会停在上屏文字
                // 起始处（爸爸反馈「光标位置在字词前面」）。折叠后必须显式把选区
                // 写回上下文，光标才会落到上屏文字末尾。
                TF_SELECTION sel = {};
                sel.range = pcr;
                sel.style.ase = TF_AE_NONE;
                sel.style.fInterimChar = FALSE;
                pic->SetSelection(ec, 1, &sel);
                ok = true;
            }
            pcr->Release();
        }
        // 注：清风用 ITfProperty::Clear 双清组合属性防下划线残留；本项目从未
        // 通过 ITfProperty 设置显示属性，MinGW ITfRange 也无 Clear 方法，故不引入
        // 未经真机验证的属性操作（避免破坏现有可输入性）。此项列为待真机验证项。
        c->EndComposition(ec);           // 无论 SetText 是否成功都要结束，否则文案卡住
    }
    // 终极兜底：composition 不存在或写不进去时，直接把文字插到选区。
    // 保证「选了词一定能上屏」，不会出现点了候选却什么都没发生。
    if (!ok) hrRet = DoInsertText(ec, pic, text);
    if (c != nullptr && m_composition == c) {
        m_composition->Release();
        m_composition = nullptr;
    }
    m_compState = CompState::None;
    return hrRet;    // 真实结果：上屏失败不能谎报 S_OK
}

HRESULT CTextService::DoCancelComposition(TfEditCookie ec, ITfContext* pic, ITfComposition* comp)
{
    (void)pic;
    ITfComposition* c = (comp != nullptr) ? comp : m_composition;
    if (c == nullptr) { m_compState = CompState::None; return S_OK; }
    ITfRange* pcr = nullptr;
    if (SUCCEEDED(c->GetRange(&pcr)) && pcr) {
        pcr->SetText(ec, 0, L"", 0);
        pcr->Release();
    }
    c->EndComposition(ec);
    if (m_composition == c) {
        m_composition->Release();
        m_composition = nullptr;
    }
    m_compState = CompState::None;
    return S_OK;
}

void CTextService::StartOrUpdateComposition(const std::string& codeUtf8, ITfContext* pic)
{
    if (m_compFallback) return;          // 该应用不支持 composition：编码只进候选窗
    std::wstring w = Utf8ToWide(codeUtf8);
    if (m_compState == CompState::None) {
        m_compState = CompState::Pending;                 // 先占位：异步落地前不要重复 Start
        if (!RequestEdit(EditOp::StartComposition, w, pic)) m_compState = CompState::None;
    } else {
        RequestEdit(EditOp::SetCompositionText, w, pic);
    }
}

bool CTextService::EndCompositionWith(const std::string& utf8, bool cancel, ITfContext* pic)
{
    const bool hadComp = (m_compState != CompState::None) && !m_compFallback;
    // 先发会话（此时 m_composition 仍有效，会话会自己 AddRef 一份），
    // 再清空成员：异步执行时会话用它自己那份引用，不依赖成员。
    bool delivered = true;
    if (hadComp) {
        delivered = cancel
            ? RequestEdit(EditOp::CancelComposition, L"", pic)
            : RequestEdit(EditOp::CommitComposition, Utf8ToWide(utf8), pic);
        // 会话投递失败而本地已清状态 = 应用侧 composition 残留（真机 2026-11-15：
        // WPS 里已上屏汉字删不掉的疑凶之一）。必须留痕，真机日志按此定位。
        if (!delivered)
            ImeLogAlways("EndComposition: request FAILED (op=%s len=%zu) - composition may linger",
                         cancel ? "cancel" : "commit", utf8.size());
    } else if (!cancel) {
        // 没有 composition（应用不支持）：直接插入最终文本
        delivered = RequestEdit(EditOp::InsertText, Utf8ToWide(utf8), pic);
    }
    // S7 剩余：请求根本没被宿主接受时，composition 仍有效、正文一个字没写。
    // 此时**不得**清 m_compState、不得释放 m_composition，否则调用方重试只能
    // 退成「再走 InsertText」（重复上屏）或组合区永久残留。返回 false 让上层
    // 保留编码与候选，用户可重按选字键，或 Esc / 退格退出。
    if (!delivered) {
        ImeLog("EndComposition: keep compState=%d for retry", static_cast<int>(m_compState));
        return false;
    }
    m_compState = CompState::None;
    if (m_composition) { m_composition->Release(); m_composition = nullptr; }
    return true;
}

bool CTextService::CommitText(const std::string& utf8, ITfContext* pic)
{
    if (m_compState != CompState::None) return EndCompositionWith(utf8, false, pic);
    return RequestEdit(EditOp::InsertText, Utf8ToWide(utf8), pic);
}

// ---------------------------------------------------------------------------
// 输入状态机（S3' 逐段选字 + 余码续输，2026-12-07 重新复刻）
//   编码态：敲字母进 m_code；空格/回车 -> 出候选；
//   候选态：数字 1-9 选第 N 个候选上屏；由引擎 matchCharCodes 算出这条候选实际
//           消费的编码长度，余码留作新的 m_code 继续出候选（原版智能ABC语义），
//           配不上（自造词/符号）时保守整串消费回空态。
// 与 12-05 的 S3 整串简化版差别：恢复「选字后余码不丢」——S3 无条件 m_code.clear()
//   导致 womenzai 选「我们」后 zai 消失，爸爸 12-07 判为重大缺陷。
// 与 v1.8.3 差别：不引入逐段锁定/前缀锁/完成态/逐段重选多态状态机——消费长度
//   由 matchCharCodes 单一数据流决定，避免状态交织导致选字错乱。
// ---------------------------------------------------------------------------
abc::Options CTextService::BuildOptions() const
{
    return AbcBuildOptions(m_takeFirst, m_takeLast);
}

void CTextService::RefreshCandidatePage()
{
    const int kPageSize = (g_set.pageSize >= 4 && g_set.pageSize <= 9) ? g_set.pageSize : 9;
    size_t totalPages = (m_cands.size() + kPageSize - 1) / kPageSize;
    if (totalPages == 0) totalPages = 1;
    if ((size_t)m_page >= totalPages) m_page = (int)totalPages - 1;

    std::vector<std::wstring> texts;
    for (int i = 0; i < kPageSize; ++i) {
        const size_t idx = (size_t)m_page * kPageSize + i;
        if (idx >= m_cands.size()) break;
        texts.push_back(Utf8ToWide(m_cands[idx].text));
    }
    // D-20261213-02：满页行数 = pageSize。候选窗高度按满页基准固定，
    // 末页/短页（条目不足 pageSize）下方留白、窗口不变矮、不上下跳动。
    g_ui.candFullRows = kPageSize;
    UiSetCandidates(texts, 0, m_page + 1, (int)totalPages);
    g_ui.candOwner = this;      // W8：记录候选归属，点选/翻页前校验
}

// 编码是否处于 i / I 中文数字模式：i 后跟数字/小数点/负号/量词，0-9 全属编码。
bool CTextService::IsNumModeCode() const
{
    return !m_code.empty() && (m_code[0] == 'i' || m_code[0] == 'I');
}

// 转换：对 m_code 做最长前缀匹配。全拼族进入「段待选」状态：算出待选段窗口
// m_pendLen 与首选词 m_pendText，候选只保留完整消费该窗口的段候选；
// 双拼/纯笔形/v/i/u/以词定字仍按整串语义（LegacyCommitMode）不走段链。
void CTextService::DoConvert(ITfContext* pic)
{
    if (!EnsureEngine()) {
        m_cands.clear();
        m_candShown = false;
        m_page = 0;
        m_pendLen = 0;
        m_pendText.clear();
        m_matchLen = 0;
        SyncDeferredUi(pic, false);
        return;
    }
    // 段待选只用于全拼/混拼/简拼；以词定字（[ / ]）保持整串单候选语义
    if (!LegacyCommitMode() && !m_takeFirst && !m_takeLast) {
        SyncPendingSegment(pic);
        return;
    }
    // Legacy：整串候选（原行为）
    m_cands = g.engine.convertLongest(m_code, BuildOptions(), &m_matchLen);
    m_pendLen = 0;
    m_pendText.clear();
    {
        std::string dump;
        for (size_t i = 0; i < m_cands.size() && i < 20; ++i) {
            if (!dump.empty()) dump += "|";
            dump += m_cands[i].text;
        }
        ImeLog("conv code=%s match=%zu n=%zu -> %s", m_code.c_str(), m_matchLen,
               m_cands.size(), dump.c_str());
    }
    m_page = 0;
    if (m_cands.empty()) {
        m_candShown = false;
        SyncDeferredUi(pic, false);
        return;
    }
    m_candShown = true;
    RememberCandContext(pic);      // D-20261214-01：记下产生本批候选的 context
    RefreshCandidatePage();
    SyncDeferredUi(pic, true);
}

// 段待选：m_code 最长匹配 → 待选段窗口/首选词/段候选，并刷新编码窗与候选窗。
// 选词锁定后余码 = m_code.substr(consumed)，再次走本函数续匹配下一段。
void CTextService::SyncPendingSegment(ITfContext* pic)
{
    m_page = 0;
    m_cands.clear();
    m_candShown = false;
    m_pendLen = 0;
    m_pendText.clear();
    m_matchLen = 0;
    if (!g.engineLoaded || m_code.empty()) {
        SyncDeferredUi(pic, false);
        return;
    }
    const auto all = g.engine.convertLongest(m_code, BuildOptions(), &m_matchLen);
    if (m_matchLen == 0 || all.empty()) {
        ImeLog("pend: no match code=[%s]", m_code.c_str());
        SyncDeferredUi(pic, false);
        return;
    }
    m_pendLen = m_matchLen;
    m_cands = g.engine.convertSegment(m_code, m_pendLen, BuildOptions());
    if (m_cands.empty()) m_cands = all;   // 兜底：段候选为空时沿用最长匹配全集
    m_pendText = Utf8ToWide(m_cands.front().text);
    m_candShown = true;
    RememberCandContext(pic);      // D-20261214-01：记下产生本批候选的 context
    ImeLog("pend code=[%s] len=%zu n=%zu first=%s", m_code.c_str(), m_pendLen,
           m_cands.size(), m_cands.front().text.c_str());
    RefreshCandidatePage();
    SyncDeferredUi(pic, true);
}

// 首选（空格再次 / 数字 1 共用）：候选已出=上屏首选；未出但还在编码=出候选。
// 修正（2026-12-07 真机测试发现）：原实现 CommitByIndex(0) 无视当前页，翻页后按
// 空格/1/0 会误提交「全局第 0 个候选」而非「当前页第一个」，与 2-9 的页感知逻辑
// 不一致（实测 zhib 值班@108：翻到第12页按1 却出「准备」）。改为页感知：提交
// m_page*pageSize 处的候选，与 2-9 同源。
void CTextService::ConfirmFirst(ITfContext* pic)
{
    if (m_candShown) {
        const int ps = (g_set.pageSize >= 4 && g_set.pageSize <= 9) ? g_set.pageSize : 9;
        const int idx = m_page * ps;
        ImeLog("ConfirmFirst cand=%d idx=%d ps=%d cands=%zu code=[%s]",
               (int)m_candShown, idx, ps, m_cands.size(), m_code.c_str());
        if (idx < (int)m_cands.size()) CommitByIndex(idx, pic);
        return;
    }
    if (!m_code.empty()) {
        // 首次空格/回车：进入段候选等待——编码框展示「段0词 + 余码」并弹候选，
        // 不自动选词；再按空格/数字才锁定候选（需求 2026-12-08）。
        DoConvert(pic);
        if (m_candShown) return;             // 已进入候选等待
        if (LegacyCommitMode()) return;      // 旧语义：只出候选，不整体上屏
        FlushConverted(pic);                 // 无候选：余码原样上屏，保证不丢输入
        return;
    }
    if (LegacyCommitMode()) return;          // 双拼/笔形/特殊输入：空码空格不做整体上屏
    // 全部编码已处理完（或尾码确实无解）：空格整体上屏（尾码原样保留）
    FlushConverted(pic);
}

// 以词定字（智能ABC 的 [ / ]）：取当前候选词的首字或尾字单独上屏，整条编码作废。
// W10：不再自写上屏/清态，统一映射为「候选索引 + 取首/尾字」交给 CommitByIndex，
// 余码、词频、自造词与 UI 复位全部走同一条路径。
void CTextService::TakeCharFromCandidate(bool first, ITfContext* pic)
{
    if (m_cands.empty()) return;
    const int ps = (g_set.pageSize >= 4 && g_set.pageSize <= 9) ? g_set.pageSize : 9;
    int idx = (g_ui.candSel >= 0) ? g_ui.candSel : 0;
    idx += m_page * ps;
    if (idx < 0 || idx >= (int)m_cands.size()) idx = 0;
    const std::wstring w = Utf8ToWide(m_cands[idx].text);
    if (w.size() < 2) {              // 单字候选没有首尾之分：整串上屏
        CommitByIndex(idx, pic);
        return;
    }
    CommitByIndex(idx, pic, false, first ? 1 : -1);
}

// 词频记忆 + 防抖落盘：只在确实上屏之后发生一次（审查 🔴2）。
void CTextService::NoteCommit(const std::string& text)
{
    if (g_set.smartFreq) g.engine.record(text);
    if (++m_commitCount >= 5) {
        m_commitCount = 0;
        if (g.engine.userDirty() && !g.engine.flushUser())
            ImeLogAlways("flushUser failed: user store may be unwritable");
    }
}

// 自造词记忆（审查 5.6-1）：只在成功上屏点调用；addCustom + flushUser 收敛于此。
void CTextService::RememberCustom(const std::string& code, const std::string& text)
{
    if (code.empty() || text.empty()) return;
    std::string err;
    if (!g.engine.addCustom(code, text, &err)) {
        ImeLogAlways("addCustom failed: %s", err.c_str());
        return;
    }
    if (!g.engine.flushUser())
        ImeLogAlways("flushUser failed after addCustom: user store may be unwritable");
}

// 逐段选字上屏（原版智能ABC语义）：候选上屏后，用 matchCharCodes 逐字对照候选文本
// 与编码前缀，算出这条候选实际消费的编码长度；余码留作新的 m_code 继续出候选。
// 例：womenzai 选「我们」-> 消费 women，余码 zai 继续出「在」的候选。
// 配不上时（自造词/符号，matchCharCodes 返回空）保守按整串消费回空态，避免
// consumed=0 造成同一候选反复上屏。
bool CTextService::LegacyCommitMode() const
{
    if (g_ui.shuangpin || g_set.pureStroke) return true;
    if (!m_code.empty()) {
        const char c = m_code[0];
        if (c == 'v' || c == 'i' || c == 'I' || c == 'u') return true;   // v/i/u 特殊输入
    }
    return false;
}

void CTextService::CommitByIndex(int index, ITfContext* pic, bool rememberCustom, int pick)
{
    if (index < 0 || index >= (int)m_cands.size()) {
        ImeLog("CommitByIndex idx=%d OOR cands=%zu", index, m_cands.size());
        return;
    }
    const std::string fullCode = m_code;
    const std::string candText = m_cands[index].text;
    // pick != 0 时只取候选首/尾一个字，其余流程一致
    std::string text = candText;
    if (pick != 0) {
        const std::wstring w = Utf8ToWide(candText);
        if (w.size() >= 2)
            text = WideToUtf8(pick > 0 ? w.substr(0, 1) : w.substr(w.size() - 1));
    }
    ImeLog("Accept idx=%d pick=%d text=[%s] code=[%s] cands=%zu",
           index, pick, text.c_str(), fullCode.c_str(), m_cands.size());

    // 消费长度按当前模式统一口径（普通/音形=逐字对照，双拼=解码折算，纯笔形=整串）
    size_t consumed = fullCode.size();
    if (pick == 0 && g.engineLoaded) {
        const size_t n = g.engine.codeConsume(fullCode, text, BuildOptions());
        if (n > 0 && n <= fullCode.size()) consumed = n;
    }
    const std::string usedCode = fullCode.substr(0, consumed);
    const std::string remain   = fullCode.substr(consumed);

    // 双拼/纯笔形/特殊输入/以词定字：保持原「选字即上屏」语义，不进延迟区
    if (LegacyCommitMode() || pick != 0) {
        if (!CommitText(text, pic)) {
            ImeLogAlways("legacy commit rejected code=[%s] cands=%zu",
                         fullCode.c_str(), m_cands.size());
            return;
        }
        if (rememberCustom && pick == 0) RememberCustom(usedCode, candText);
        NoteCommit(text);
        m_page = 0;
        m_takeFirst = m_takeLast = false;
        if (remain.empty()) {
            ClearInputBuffers();
            UiSetCode("");
            UiShow(true, false, false);
            UiReposition();
            return;
        }
        m_code = remain;
        m_cands = g.engine.convert(m_code, BuildOptions());
        m_candShown = !m_cands.empty();
        if (m_candShown) { RememberCandContext(pic); RefreshCandidatePage(); }
        UiSetCodeEx(text, remain);
        UiShow(true, true, m_candShown);
        UiReposition();
        return;
    }

    // 延迟整体上屏：把该候选锁定为一段，尾码继续最长匹配，不写正文
    CommitPendingSegment(index, pic, rememberCustom);
}

// 锁定待选段：候选文本 + 消费编码进段链（此后不再随匹配变化），
// 余码按最长匹配继续下一段；余码为空即完成态（无候选窗，等待回车/空格上屏）。
void CTextService::CommitPendingSegment(int index, ITfContext* pic, bool rememberCustom)
{
    if (index < 0 || index >= (int)m_cands.size()) {
        ImeLog("CommitPendingSegment idx=%d OOR cands=%zu", index, m_cands.size());
        return;
    }
    const std::string fullCode = m_code;
    const std::string candText = m_cands[index].text;
    size_t consumed = fullCode.size();
    if (g.engineLoaded) {
        const size_t n = g.engine.codeConsume(fullCode, candText, BuildOptions());
        if (n > 0 && n <= fullCode.size()) consumed = n;
    }
    const std::string usedCode = fullCode.substr(0, consumed);
    m_segs.push_back(ConvertedSeg{Utf8ToWide(candText), usedCode});   // 锁定该段
    m_code = fullCode.substr(consumed);
    if (rememberCustom) RememberCustom(usedCode, candText);
    NoteCommit(candText);
    m_page = 0;
    m_takeFirst = m_takeLast = false;
    m_pendLen = 0;
    m_pendText.clear();
    if (m_code.empty()) {
        // 余码已被该候选完整消费：编码框此时全是汉字（没有裸露拼音）。
        // 一次空格/数字选字即把段链整体上屏，不再要求再按一次空格（2026-12-08）。
        // 宿主拒绝写入时 FlushConverted 返回 false 并保留段链，下次空格可重试。
        m_cands.clear();
        m_candShown = false;
        m_matchLen = 0;
        FlushConverted(pic);
        return;
    }
    SyncPendingSegment(pic);           // 余码按最长匹配继续下一段
}

// 延迟模式 UI 同步（唯一出口）：编码窗三段 = 已锁定段（黑）+ 待选词（蓝）+ 余码（黑）；
// 组合区文本 = 已锁定段 + 剩余原码（预览词不进 preedit），正文不动。
void CTextService::SyncDeferredUi(ITfContext* pic, bool showCand)
{
    const std::wstring conv = SegsText();
    std::wstring pending;
    if (!m_code.empty()) {
        const size_t skip = (m_pendLen <= m_code.size()) ? m_pendLen : 0;
        pending = Utf8ToWide(m_code.substr(skip));
    }
    UiSetCode3(WideToUtf8(conv), WideToUtf8(m_pendText), WideToUtf8(pending));
    if (g_set.spaceConvert && (!conv.empty() || !m_code.empty()))
        StartOrUpdateComposition(WideToUtf8(conv) + m_code, pic);
    UiShow(true, !conv.empty() || !m_code.empty() || !m_pendText.empty(), showCand);
    UiReposition();
}

bool CTextService::FlushConverted(ITfContext* pic)
{
    const std::wstring conv = SegsText();
    if (conv.empty() && m_code.empty()) return false;
    std::wstring all = conv;
    all += Utf8ToWide(m_code);            // 无法匹配的尾码原样上屏，保证不丢输入
    const std::string text = WideToUtf8(all);
    if (!CommitText(text, pic)) {         // 宿主拒绝：保留全部状态可重试
        ImeLogAlways("FlushConverted rejected: text len=%zu code=[%s]",
                     text.size(), m_code.c_str());
        return false;
    }
    ClearInputBuffers();
    UiSetCode("");
    UiShow(true, false, false);
    UiReposition();
    return true;
}

// A2/M4：直接写入字面量的统一入口
bool CTextService::CommitLiteral(const std::string& utf8, ITfContext* pic)
{
    if (!m_segs.empty() || !m_code.empty()) {
        if (!FlushConverted(pic)) return false;   // 结算失败：保留状态，字面量也不写
    }
    return CommitText(utf8, pic);
}

// M4：输入缓冲区的唯一清理点（不改变组合能力标志）
void CTextService::ClearInputBuffers()
{
    m_segs.clear();
    m_pendLen = 0;
    m_pendText.clear();
    m_matchLen = 0;
    m_code.clear();
    m_cands.clear();
    m_candShown = false;
    m_page = 0;
    m_takeFirst = m_takeLast = false;
    ResetConvertState();
}

// 已锁定段文本拼接（段链是「已上屏前」的唯一真相源）。
std::wstring CTextService::SegsText() const
{
    std::wstring s;
    for (const ConvertedSeg& seg : m_segs) s += seg.text;
    return s;
}

void CTextService::CancelInput(ITfContext* pic)
{
    if (m_compState != CompState::None) EndCompositionWith("", true, pic);
    ClearInputBuffers();
    UiSetCode("");
    UiShow(true, false, false);
}

// W4/W5：统一的输入态清理（切文档 / 失焦 / 卸载共用）。
// 组合区引用直接释放——旧上下文已不可写，真正的取消由 UninitTsf 的异步会话负责；
// 编码、候选、页码、以词定字标记一并复位，并隐藏编码窗与候选窗。
void CTextService::ResetInputState()
{
    if (m_composition) { m_composition->Release(); m_composition = nullptr; }
    m_compState = CompState::None;
    m_keepOnTerminate = false;
    m_compFallback = false;
    ClearInputBuffers();
    UiSetCode("");
    UiShow(true, false, false);
}

// 追加编码字母：已锁定段保持不变，新字母进入待匹配余码；候选态输入字母
// 表示放弃当前段候选、继续补码（待选窗口清零重算）。
void CTextService::AppendCode(char c, ITfContext* pic)
{
    // 改动2（2026-12-09）：首次按键才触发词库加载（同步版，2c 后台线程默认不启用）。
    // EnsureEngine() 幂等，已加载时仅一次 bool 判断；加载失败保持内置 seed 兜底。
    if (!EnsureEngine()) return;
    ImeLog("AppendCode c=%c before code=[%s] cand=%d pend=%d",
           c, m_code.c_str(), (int)m_candShown, (int)m_keepOnTerminate);
    if (m_candShown) {
        m_candShown = false;
        m_cands.clear();
        m_page = 0;
        m_pendLen = 0;
        m_pendText.clear();
        m_takeFirst = m_takeLast = false;
    }
    m_code.push_back(c);
    ImeLog("AppendCode c=%c after  code=[%s]", c, m_code.c_str());
    const std::string conv = WideToUtf8(SegsText());
    UiSetCode3(conv, "", m_code);
    if (!g_set.spaceConvert) { DoConvert(pic); return; }   // 快速模式随敲出候选
    StartOrUpdateComposition(conv + m_code, pic);
    UiShow(true, true, false);
    UiReposition();
}

// 退格（编码阶段的统一入口）：
//   候选等待态 -> 待选段按音节回退一格（段0词尾码移入余码，余码天然合并）；
//   完成态     -> 解锁最后一段继续调；
//   纯编码态   -> 删编码末字母。
// 只要编码框内还有未上屏内容，退格只作用于编码框；空态时才放行给应用。
void CTextService::DeleteLastCode(ITfContext* pic)
{
    ImeLog("backspace: code=%zu cand=%d pendLen=%zu segs=%zu",
           m_code.size(), (int)m_candShown, m_pendLen, m_segs.size());
    if (m_candShown && m_pendLen > 0) { BacktrackSegment(pic); return; }
    if (m_code.empty()) {
        if (m_segs.empty()) return;
        UnlockLastSegment(pic);
        return;
    }
    m_code.pop_back();
    if (m_code.empty() && m_segs.empty()) { CancelInput(pic); return; }
    m_candShown = false;
    m_cands.clear();
    m_page = 0;
    m_pendLen = 0;
    m_pendText.clear();
    m_matchLen = 0;
    const std::string conv = WideToUtf8(SegsText());
    UiSetCode3(conv, "", m_code);
    // 快速模式（spaceConvert 关）本就不建组合，编码不能泄漏进正文
    if (g_set.spaceConvert) StartOrUpdateComposition(conv + m_code, pic);
    else                    DoConvert(pic);
    UiShow(true, !conv.empty() || !m_code.empty(), !g_set.spaceConvert && !m_cands.empty());
    UiReposition();
}

// 回退键（候选等待态）：待选段按音节边界退一格。
// m_code 是不动的完整剩余编码，缩短的只是「待选窗口」——移出的字母自动成为
// 余码（无需搬移字符，天然完整合并），再按新窗口重新匹配并出候选。
void CTextService::BacktrackSegment(ITfContext* pic)
{
    if (!g.engineLoaded || m_code.empty()) { SyncPendingSegment(pic); return; }
    const auto bounds = g.engine.segmentBounds(m_code, BuildOptions());
    size_t nextLen = 0;
    std::vector<abc::Candidate> nextCands;
    for (auto it = bounds.rbegin(); it != bounds.rend(); ++it) {
        if (*it >= m_pendLen) continue;          // 只往前退，不退到当前或更长
        auto cands = g.engine.convertSegment(m_code, *it, BuildOptions());
        if (cands.empty()) continue;             // 该窗口无候选：继续前移兜底
        nextLen = *it;
        nextCands.swap(cands);
        break;
    }
    if (nextLen == 0) {
        // 没有更小的有效单元：退回纯编码态，字母原样保留给用户继续编辑
        m_candShown = false;
        m_cands.clear();
        m_page = 0;
        m_pendLen = 0;
        m_pendText.clear();
        SyncDeferredUi(pic, false);
        return;
    }
    m_pendLen = nextLen;
    m_matchLen = nextLen;
    m_cands.swap(nextCands);
    m_pendText = Utf8ToWide(m_cands.front().text);
    m_page = 0;
    m_candShown = true;
    ImeLog("backtrack code=[%s] len=%zu n=%zu first=%s", m_code.c_str(), m_pendLen,
           m_cands.size(), m_cands.front().text.c_str());
    RefreshCandidatePage();
    SyncDeferredUi(pic, true);
}

// 回退键（完成态）：解锁最后一段（文本撤出、编码还回 m_code），
// 再退一格并重新出候选，让用户继续调整最后一个词组。
void CTextService::UnlockLastSegment(ITfContext* pic)
{
    if (m_segs.empty()) return;
    ConvertedSeg last = m_segs.back();
    m_segs.pop_back();
    m_code = last.code;
    m_pendLen = 0;
    m_pendText.clear();
    m_cands.clear();
    m_candShown = false;
    m_page = 0;
    m_matchLen = 0;
    SyncPendingSegment(pic);
    if (m_candShown && m_pendLen > 0) BacktrackSegment(pic);
}

void CTextService::ToggleChinese(ITfContext* pic)
{
    g_ui.chinese = !g_ui.chinese;
    if (!g_ui.chinese) {
        if (g_set.commitOnToggle) {
            if (m_candShown && !m_cands.empty()) CommitByIndex(0, pic);
            FlushConverted(pic);       // 延迟区内容一并结算，避免切英文时丢字
        }
        CancelInput(pic);
    }
    UiSetStatus();
}

// 空壳：历史 OnSetFocus / OnCompositionTerminated 仍调用，清一下以词定字标记即可。
void CTextService::ResetConvertState()
{
    m_takeFirst = m_takeLast = false;
}

// 状态条点击：按分段切换（与绘制时的分段索引一致）
void CTextService::ClickStatusItem(int index)
{
    switch (index) {
    case 0: ToggleChinese(nullptr); break;                       // 中 / 英
    case 1: g_ui.fullWidth = !g_ui.fullWidth; UiSetStatus(); break;  // 全角 / 半角
    case 2: g_ui.chinesePunct = !g_ui.chinesePunct; UiSetStatus(); break; // 中文 / 英文标点
    case 3: g_ui.shuangpin = !g_ui.shuangpin; UiSetStatus(); break;   // 标准 / 双打
    default: break;
    }
}

// 判定该键是否由本 TIP 吞掉（与状态机动作保持一致）
static bool IsPassThroughKey(UINT vk)
{
    return vk == VK_CONTROL || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN ||
           vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL ||
           (vk >= VK_F1 && vk <= VK_F24) ||
           vk == VK_INSERT || vk == VK_DELETE || vk == VK_HOME || vk == VK_END;
}

// 标点键（受中文标点/全半角影响的那批 OEM 键）
static bool IsPunctKey(UINT vk)
{
    switch (vk) {
    case VK_OEM_1:      // ; :
    case VK_OEM_PLUS:   // = +
    case VK_OEM_COMMA:  // , <
    case VK_OEM_MINUS:  // - _
    case VK_OEM_PERIOD: // . >
    case VK_OEM_2:      // / ?
    case VK_OEM_3:      // ` ~
    case VK_OEM_4:      // [ {
    case VK_OEM_5:      // \ |
    case VK_OEM_6:      // ] }
    case VK_OEM_7:      // ' "
        return true;
    default:
        return false;
    }
}

// 取当前键盘状态下该键产生的字符（含 Shift 变体）
static bool PunctBaseChar(UINT vk, wchar_t* out)
{
    BYTE ks[256] = {};
    if (!GetKeyboardState(ks)) return false;
    const UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    WCHAR buf[8] = {};
    const int n = ToUnicode(vk, sc, ks, buf, 8, 0);
    if (n <= 0) return false;
    *out = buf[0];
    return true;
}

// 标点映射：中文标点模式下一律输出中文全角标点（与搜狗、智能 ABC 一致），
// 全/半角开关只影响英文标点和空格宽度。
static std::wstring MapPunct(wchar_t c, bool chinesePunct, bool fullWidth)
{
    if (!chinesePunct) {
        if (!fullWidth) return std::wstring(1, c);
        if (c == L' ') return L"\u3000";
        if (c > 0x20 && c < 0x7F) return std::wstring(1, (wchar_t)(c + 0xFEE0));
        return std::wstring(1, c);
    }
    switch (c) {
    case L',':  return L"，";
    case L'.':  return L"。";
    case L'?':  return L"？";
    case L'!':  return L"！";
    case L';':  return L"；";
    case L':':  return L"：";
    case L'(':  return L"（";
    case L')':  return L"）";
    case L'[':  return L"【";
    case L']':  return L"】";
    case L'{':  return L"｛";
    case L'}':  return L"｝";
    case L'\\': return L"、";
    case L'<':  return L"《";
    case L'>':  return L"》";
    case L'/':  return L"／";
    case L'\'': return L"’";
    case L'"':  return L"“";
    case L'-':  return L"—";
    case L'_':  return L"——";
    case L'`':  return L"·";
    case L'~':  return L"～";
    case L'@':  return L"＠";
    case L'#':  return L"＃";
    case L'$':  return L"￥";
    case L'%':  return L"％";
    case L'^':  return L"……";
    case L'&':  return L"＆";
    case L'*':  return L"×";
    case L'+':  return L"＋";
    case L'=':  return L"＝";
    case L'|':  return L"｜";
    default:    return std::wstring(1, c);
    }
}

BOOL CTextService::HandleKey(ITfContext* pic, WPARAM wParam, LPARAM lParam, bool keyDown,
                             bool testOnly, BOOL* pfEaten)
{
    (void)lParam;
    if (pfEaten == nullptr) return E_POINTER;
    *pfEaten = FALSE;
    const UINT vk = (UINT)wParam;
    const BYTE slot = (BYTE)(vk & 0xFF);
    // 本进程是否拿到了键盘焦点。WPS 里 OnSetFocus(FALSE) 与按键回调的时序可能交错，
    // 这里不再额外拦截，直接按 TSF 调用即处理。

    // ---- 单独按下切换中/英：keydown 标记，keyup 判定（切换键可在设置里改） ----
    if (handleToggleKey(pic, vk, keyDown, testOnly, pfEaten)) return S_OK;

    if (keyDown) {
        bool ctrl = false, alt = false, capsDirect = false;
        readKeyMods(vk, ctrl, alt, capsDirect);
        bool toggleFullWidth = false, togglePunct = false;
        std::wstring punctOut;   // 非空 = 本次要上屏的标点
        computeToggleAndPunct(vk, ctrl, toggleFullWidth, togglePunct, punctOut);

        // 是否吞掉该键
        const bool want = computeWantKey(vk, ctrl, alt, capsDirect,
                                         toggleFullWidth, togglePunct, punctOut);
        *pfEaten = want ? TRUE : FALSE;
        if (testOnly) return S_OK;
        // 只要切换键期间按了别的键（无论是否被吞），都视为组合键，不触发单按切换
        if (m_shiftDown) m_shiftUsed = true;
        if (m_ctrlDown)  m_ctrlUsed  = true;
        if (!want) return S_OK;
        m_eaten[slot] = true;

        handleKeyDownActions(pic, vk, ctrl, capsDirect, toggleFullWidth, togglePunct, punctOut);
        return S_OK;
    }

    // ---- keyUp ----
    BOOL eat = m_eaten[slot] ? TRUE : FALSE;
    *pfEaten = eat;
    if (testOnly) return S_OK;
    m_eaten[slot] = false;
    return S_OK;
}

// ===========================================================================
// HandleKey 的纯提取式拆分（2026-12-08）：以下函数体均为原 HandleKey 内的原地
// 代码块，仅搬移位置，逻辑、常量、判断顺序与副作用完全不变。
// ===========================================================================

// 功能：处理「单按切换中/英」的修饰键（Shift 或 Ctrl，由 g_set.cnToggleKey 指定）。
//       英文空态下不独占按键（避免宿主收不到修饰状态），仅记录按下/抬起；
//       抬手且未与其它键组合时执行中英切换。
// 参数：pic TSF 上下文；vk 虚拟键码；keyDown true=按下；testOnly true=只判定不改状态；
//       pfEaten 输出：本次按键是否被吞噬。
// 返回：true=该键属于切换键并已处理（调用方 return S_OK）；false=不匹配。
bool CTextService::handleToggleKey(ITfContext* pic, UINT vk, bool keyDown, bool testOnly, BOOL* pfEaten)
{
    if (g_set.cnToggleKey == 0 &&
        (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT)) {
        // 英文空态下 Shift 只作修饰键：不吞，避免宿主收不到修饰状态；
        // 中文态或编码/候选态才需要独占按键做中英切换。
        *pfEaten = (g_ui.chinese || !m_code.empty() || m_candShown) ? TRUE : FALSE;
        if (testOnly) return true;
        if (keyDown) { m_shiftDown = true; m_shiftUsed = false; }
        else {
            if (m_shiftDown && !m_shiftUsed) ToggleChinese(pic);
            m_shiftDown = false; m_shiftUsed = false;
        }
        return true;
    }
    if (g_set.cnToggleKey == 1 &&
        (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL)) {
        // 与 Shift 同理：英文空态不独占 Ctrl（避免 Ctrl+C/V 等组合被提前吞掉）
        *pfEaten = (g_ui.chinese || !m_code.empty() || m_candShown) ? TRUE : FALSE;
        if (testOnly) return true;
        if (keyDown) { m_ctrlDown = true; m_ctrlUsed = false; }
        else {
            if (m_ctrlDown && !m_ctrlUsed) ToggleChinese(pic);
            m_ctrlDown = false; m_ctrlUsed = false;
        }
        return true;
    }
    return false;
}

// 功能：读取当前按键的修饰键状态，并计算 Caps 直输判定。
// 参数：vk 虚拟键码；ctrl/alt 输出 Ctrl/Alt 是否按下；capsDirect 输出是否走 Caps 直输。
// 返回：无。
void CTextService::readKeyMods(UINT vk, bool& ctrl, bool& alt, bool& capsDirect)
{
    ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    alt  = (GetKeyState(VK_MENU)   & 0x8000) != 0;
    // Caps Lock 直输：中文态下 Caps 开启时字母直接上屏（Caps XOR Shift）。
    // 只读系统键盘状态，不改 g_ui.chinese 等任何输入法状态，退出 Caps 无残留。
    const bool winKey = (GetKeyState(VK_LWIN) & 0x8000) != 0 ||
                        (GetKeyState(VK_RWIN) & 0x8000) != 0;
    const bool caps = (GetKeyState(VK_CAPITAL) & 1) != 0;
    capsDirect = abc::IsCapsDirect(vk, g_ui.chinese, caps, ctrl, alt, winKey);
}

// 功能：判断本次按键是否触发全/半角、中英标点切换，并生成需要上屏的标点。
// 参数：vk 虚拟键码；ctrl Ctrl 是否按下；
//       toggleFullWidth/togglePunct 输出切换标志；punctOut 输出非空=本次要上屏的标点。
// 返回：无。
void CTextService::computeToggleAndPunct(UINT vk, bool ctrl, bool& toggleFullWidth,
                                         bool& togglePunct, std::wstring& punctOut)
{
    toggleFullWidth = false;
    togglePunct = false;
    if (g_ui.chinese) {
        // Shift+空格：切全/半角；Ctrl+.：切中/英标点（与搜狗一致）
        if (m_shiftDown && vk == VK_SPACE) toggleFullWidth = true;
        else if (ctrl && vk == VK_OEM_PERIOD) togglePunct = true;
    }
    // 标点转换：中文模式、无编码、无候选时才接管（含 Shift 组合变体）。
    // 2026-12-07 修复：原条件含 !m_shiftDown，导致中文态 Shift+. 想输入"》"、
    // Shift+/ 想输入"？"时被跳过、放行给应用输出英文"."，用户反馈"Shift 组合没反应"。
    // 中文标点模式下 Shift 组合应输出全角变体（》？等）；Shift 单按切中英仍由
    // 前面分支处理，m_shiftUsed 会阻止组合键误触发切换。
    if (g_ui.chinese && !toggleFullWidth && !togglePunct &&
        m_code.empty() && !m_candShown && IsPunctKey(vk)) {
        wchar_t base = 0;
        if (PunctBaseChar(vk, &base)) {
            std::wstring mapped = MapPunct(base, g_ui.chinesePunct, g_ui.fullWidth);
            if (mapped != std::wstring(1, base)) punctOut = mapped;
        }
    }
}

// 功能：判定中文态下本次按键是否应被本 TIP 吞掉（want）。
// 参数：vk 虚拟键码；ctrl/alt 修饰键状态；capsDirect 是否 Caps 直输；
//       toggleFullWidth/togglePunct 切换标志；punctOut 待上屏标点。
// 返回：true=吞掉（由 TIP 处理）；false=放行给应用。
bool CTextService::computeWantKey(UINT vk, bool ctrl, bool alt, bool capsDirect,
                                  bool toggleFullWidth, bool togglePunct,
                                  const std::wstring& punctOut)
{
    bool want = false;
    if (g_ui.chinese) {
        const bool digit  = (vk >= '0' && vk <= '9');
        const bool numpad = (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9);
        // 字母吞/放行（纯函数）：Ctrl/Alt 组合放行；v/i 模式关闭的起始 V/Shift+I 放行。
        const bool letterEat = abc::EatLetter(vk, ctrl, alt, m_shiftDown,
                                              m_code.empty(), m_candShown,
                                              g_set.vMode, g_set.iMode);
        // 数字键归属（规则①②③，整串选字判定）：
        //   没有编码也没有候选 -> 全数字输入，一律放行给应用（全角才由本 TIP 出数字）
        //   正在编码           -> 数字是笔形码 / 选字键，由本 TIP 处理
        bool digitEat;
        if (m_code.empty() && !m_candShown) {
            // 爸爸 2026-12-07：不带字母的编码不允许存在——编码空时纯数字
            // 直接当数字输入，不做笔形码进编码（纯笔画联想须 u 前缀辅助，
            // 见引擎 u 分支）。全角仍由本 TIP 出全角数字。
            // 2026-12-07 修复：全角只应吞「数字键」输出全角数字（与下方
            // CommitText(全角数字) 分支一致），不能无条件让所有键 digitEat=true——
            // 原 `g_ui.fullWidth ||` 在全角默认开时把退格/空格/方向键/Alt/Ctrl 全吞掉，
            // 应用收不到键（真机：控制键全无效、退格删不掉字）。
            digitEat = (g_ui.fullWidth && (digit || numpad));
            // W28 纯笔形模式（2026-12-08 接入）：空态 1-8 即笔形码，由本 TIP
            // 接管进编码（与 u + 数字同通路）；0/9 不是笔形码，仍按数字输入，
            // 全角时照旧由本 TIP 出全角数字。
            if (g_set.pureStroke) {
                const int dv = digit ? (vk - '0') : (vk - VK_NUMPAD0);
                // 小键盘「仅选字」(numpadMode==1) 时不套用：那些键照旧当数字用，
                // 与音形模式下小键盘的归属保持一致。
                const bool numpadSelect = numpad && (g_set.numpadMode == 1);
                digitEat = (dv >= 1 && dv <= 8 && !numpadSelect) || digitEat;
            }
        } else if (!g_set.yinXing && !g_set.pureStroke && !m_candShown) {
            digitEat = false;            // 设置：音形关闭时，未出候选的数字不参与笔形码
                                        // （纯笔形模式不受音形开关约束，见上分支）
        } else if (numpad && !digit) {
            digitEat = (g_set.numpadMode == 0) || m_candShown;   // 小键盘「仅选字」
        } else {
            digitEat = true;             // 正在编码：笔形码（未转换）/ 选字键（已转换）
        }
        if (capsDirect) want = true;   // Caps 直输优先：字母不再进编码
        else if (toggleFullWidth || togglePunct) want = true;
        else if (!punctOut.empty()) want = true;
        else if (letterEat || digitEat) want = true;
        else if (vk == VK_SPACE)
            // 空格：空态放行；编码态出段候选、候选态选首选、完成态（段链非空）整体上屏。
            want = !m_code.empty() || !m_segs.empty();
        else if (vk == VK_RETURN)
            // 回车：空态放行；编码/候选/完成态由本 TIP 处理（完成态上屏）。
            want = (!m_code.empty() || !m_segs.empty() || m_candShown);
        else if (vk == VK_BACK)
            // 退格与 DeleteLastCode 的实际能力严格一致：编码可删 / 段可解锁时才吞，
            // 消除「候选残留但无可操作内容」吞键无动作；空态一律放行给应用
            // （失焦时 TSF 不回调，自然执行系统默认行为）。
            want = !m_code.empty() || !m_segs.empty();
        else if (vk == VK_ESCAPE)
            // ESC：有未上屏内容（编码/段链/候选）时由本 TIP 取消输入，其余放行。
            want = !m_code.empty() || !m_segs.empty() || m_candShown;
        else if (vk == VK_OEM_PLUS || vk == VK_OEM_MINUS ||
                 vk == VK_PRIOR || vk == VK_NEXT ||
                 vk == VK_UP || vk == VK_DOWN)
            want = m_candShown;
        else if (vk == VK_OEM_4 || vk == VK_OEM_6)
            want = !m_code.empty();
        else if (IsNumModeCode() && !m_candShown &&
                 (vk == VK_OEM_PERIOD || vk == VK_OEM_MINUS || vk == VK_OEM_PLUS))
            want = true;                  // i 模式的小数点/负号/加号进编码
        else if ((vk == VK_OEM_COMMA || vk == VK_OEM_PERIOD) && m_candShown)
            want = true;
        else if (IsPassThroughKey(vk))
            want = false;
    }
    return want;
}

// 功能：keyDown 且确需吞噬后的动作分派（开关/标点/Caps/字母/数字/导航选字）。
// 参数：pic TSF 上下文；vk 虚拟键码；ctrl 修饰键状态；capsDirect 是否 Caps 直输；
//       toggleFullWidth/togglePunct 切换标志；punctOut 待上屏标点。
// 返回：无（原逻辑所有分支均以 return S_OK 结束，调用方直接返回 S_OK）。
void CTextService::handleKeyDownActions(ITfContext* pic, UINT vk, bool ctrl, bool capsDirect,
                                        bool toggleFullWidth, bool togglePunct,
                                        const std::wstring& punctOut)
{
    // ---------- 开关与标点 ----------
    if (handleSwitchAndPunct(pic, toggleFullWidth, togglePunct, punctOut)) return;

    // ---------- Caps Lock 直输（中文态） ----------
    if (handleCapsDirect(pic, vk, capsDirect)) return;

    // ---------- 状态机动作（整串选字） ----------
    const bool letter = (vk >= 'A' && vk <= 'Z');
    const bool digit  = (vk >= '0' && vk <= '9');
    const bool numpad = (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9);

    if (letter) {
        handleLetterInput(pic, vk);
        return;
    }
    // i / I 数字模式里的小数点、负号、加号也是这条编码的一部分（i1.5 / i-1 / i1+2）
    if (IsNumModeCode() && !m_candShown &&
        (vk == VK_OEM_PERIOD || vk == VK_OEM_MINUS || vk == VK_OEM_PLUS)) {
        handleNumModeDecimalInput(pic, vk);
        return;
    }
    if (digit || numpad) {
        handleDigitInput(pic, vk, ctrl, digit, numpad);
        return;
    }
    handleNavOrEditKey(pic, vk);
}

// 功能：执行全/半角、中英标点切换与标点上屏。
// 参数：pic TSF 上下文；toggleFullWidth/togglePunct 切换标志；punctOut 待上屏标点。
// 返回：true=已处理；false=无开关动作。
bool CTextService::handleSwitchAndPunct(ITfContext* pic, bool toggleFullWidth,
                                        bool togglePunct, const std::wstring& punctOut)
{
    if (toggleFullWidth) {
        g_ui.fullWidth = !g_ui.fullWidth;
        UiSetStatus();
        return true;
    }
    if (togglePunct) {
        g_ui.chinesePunct = !g_ui.chinesePunct;
        UiSetStatus();
        return true;
    }
    if (!punctOut.empty()) {
        // A2：统一走 CommitLiteral（先结算延迟区，再写标点）
        if (!CommitLiteral(WideToUtf8(punctOut), pic))
            ImeLogAlways("punct commit rejected code=[%s]", m_code.c_str());
        return true;
    }
    return false;
}

// 功能：Caps Lock 直输（中文态）：先结算未完成输入，再按 Caps XOR Shift 直出字符。
// 参数：pic TSF 上下文；vk 虚拟键码；capsDirect 是否走此路径。
// 返回：true=已处理；false=不适用。
bool CTextService::handleCapsDirect(ITfContext* pic, UINT vk, bool capsDirect)
{
    if (!capsDirect) return false;
    // 先落地未完成输入：无候选先做一次最长匹配，取首选累积后整体结算，
    // 再按 Caps XOR Shift 直出字符；全程不触碰中/英与全角等状态。
    if (!m_candShown && !m_code.empty()) DoConvert(pic);
    if (m_candShown && !m_cands.empty()) CommitByIndex(0, pic);
    if (LegacyCommitMode()) CancelInput(pic);   // 旧语义：余码不保留
    else FlushConverted(pic);                   // 全拼族：延迟区整体结算
    const char ch = abc::CapsLetterChar(vk, m_shiftDown);
    if (!CommitLiteral(WideToUtf8(std::wstring(1, (wchar_t)ch)), pic))
        ImeLogAlways("caps direct commit rejected vk=%u", (unsigned)vk);
    return true;
}

// 功能：字母输入路径（含 i/I 数字模式下的量词字母）。
// 参数：pic TSF 上下文；vk 虚拟键码（调用方保证为 A-Z）。
// 返回：true=已处理。
bool CTextService::handleLetterInput(ITfContext* pic, UINT vk)
{
    char c = (char)('a' + (vk - 'A'));
    if (m_shiftDown && vk == 'I') c = 'I';   // 大写 I：中文大写数字
    if (m_code.empty()) ImeLog("key '%c' reached TIP (chinese=%d)", c, (int)g_ui.chinese);
    if (IsNumModeCode() && !m_candShown) {
        // i/I 数字模式下的量词字母（g 个 / w 万 / n 年 …）直接接在编码后面
        m_code.push_back(c);
        const std::string conv = WideToUtf8(SegsText());
        UiSetCodeEx(conv, m_code);
        if (g_set.spaceConvert) StartOrUpdateComposition(conv + m_code, pic);
        UiShow(true, false, false);
        return true;
    }
    AppendCode(c, pic);
    return true;
}

// 功能：i/I 数字模式的小数点/负号/加号进编码。
// 参数：pic TSF 上下文；vk 虚拟键码（调用方保证为 . - +）。
// 返回：true=已处理。
bool CTextService::handleNumModeDecimalInput(ITfContext* pic, UINT vk)
{
    const char c = (vk == VK_OEM_PERIOD) ? '.' : (vk == VK_OEM_MINUS) ? '-' : '+';
    if (c == '.' && m_code.find('.') != std::string::npos) return true;   // 只允许一个小数点
    m_code.push_back(c);
    const std::string conv = WideToUtf8(SegsText());
    UiSetCodeEx(conv, m_code);
    if (g_set.spaceConvert) StartOrUpdateComposition(conv + m_code, pic);
    UiShow(true, false, false);
    return true;
}

// 功能：数字/小键盘路径（纯笔形码、全角数字、候选翻页选字）。
// 参数：pic TSF 上下文；vk 虚拟键码；ctrl Ctrl 是否按下；
//       digit 是否主行数字；numpad 是否小键盘数字。
// 返回：true=已处理。
bool CTextService::handleDigitInput(ITfContext* pic, UINT vk, bool ctrl, bool digit, bool numpad)
{
    char c = digit ? (char)('0' + (vk - '0'))
                  : (char)('0' + (vk - VK_NUMPAD0));
    // W28 退出自洽：纯笔形模式关闭后，若缓冲里只剩纯数字编码，它在 v2 语义下
    // 没有意义（规则③：全数字＝原样数字输入）。在开关切换的那一次按键
    // 直接清掉，避免残留编码把后续字母带成乱码候选。
    if (!g_set.pureStroke && !m_code.empty()) {
        bool allDig = true;
        for (const char ch : m_code) if (ch < '0' || ch > '9') { allDig = false; break; }
        if (allDig) CancelInput(pic);
    }
    // 规则③：没有编码也没有候选时按数字 = 直接输入数字。
    // 爸爸 2026-12-07：不带字母的编码不允许存在——纯数字不做笔形码进编码
    // （纯笔画联想须 u 前缀辅助）；全角时由本 TIP 出全角数字，半角放行给应用。
    if (m_code.empty() && !m_candShown) {
        // W28 纯笔形模式：1-8 进编码作笔形码（引擎 o.pure_stroke 分支接管，
        // 与 u + 数字同通路）；0/9 仍按数字输入。
        if (g_set.pureStroke && c >= '1' && c <= '8') {
            AppendCode(c, pic);
            return true;
        }
        if (g_ui.fullWidth) {
            const wchar_t fw = (wchar_t)(0xFF10 + (c - '0'));
            // A2：统一入口，先结算延迟区再写全角数字
            if (!CommitLiteral(WideToUtf8(std::wstring(1, fw)), pic))
                ImeLogAlways("fullwidth digit commit rejected digit=%d", (int)(c - '0'));
        }
        return true;
    }
    // i / I 数字模式：0-9 全部进编码（中文数字要用 0 和 9），不走选字。
    if (IsNumModeCode() && !m_candShown) {
        m_code.push_back(c);
        const std::string conv = WideToUtf8(SegsText());
        UiSetCodeEx(conv, m_code);
        if (g_set.spaceConvert) StartOrUpdateComposition(conv + m_code, pic);
        UiShow(true, false, false);
        return true;
    }
    if (m_candShown) {
        // W28 纯笔形模式：候选已出时，主行 1-8 仍是笔形码（继续收窄查询），
        // 不作选字键——选字改由空格/回车/鼠标/方向键承担；0 = 首选上屏。
        // 不加这段，用户敲 5153 时 1 会被当成「选第 1 个候选」，无法继续补码。
        // 小键盘「仅选字」(numpadMode==1) 时不套用：那些键照常走选字逻辑。
        const bool psNumpadSelect = numpad && (g_set.numpadMode == 1);
        if (g_set.pureStroke && !psNumpadSelect) {
            if (c >= '1' && c <= '8') { AppendCode(c, pic); return true; }
            if (c == '0') { ConfirmFirst(pic); return true; }
            return true;                       // 9：非笔形码，忽略
        }
        // 整串选字：候选已出，数字键 = 选第 N 个候选并整串上屏。
        // 0 与 1/空格等价 = 首选；2..pageSize = 第 N 个；Ctrl+数字 = 上屏并记自造词。
        if (c == '0') { ConfirmFirst(pic); return true; }
        if (c == '1') {
            if (ctrl && g_set.ctrlNumCustom && !m_cands.empty()) {
                const int ps1 = (g_set.pageSize >= 4 && g_set.pageSize <= 9) ? g_set.pageSize : 9;
                CommitByIndex(m_page * ps1, pic, true);   // Ctrl+1：当前页首选并记忆（页感知）
            } else {
                ConfirmFirst(pic);               // 数字 1 = 当前页首选上屏（页感知）
            }
            return true;
        }
        const int ps = (g_set.pageSize >= 4 && g_set.pageSize <= 9) ? g_set.pageSize : 9;
        if (c >= '2' && c <= (char)('0' + ps)) {
            const int idx = m_page * ps + (c - '1');
            if (idx >= (int)m_cands.size()) {
                // 2026-12-07 诊断：越界选字静默忽略是 CASE4 空输出的疑点。
                // 记录真实状态，确认候选数/页码/页宽是否与引擎 91 一致。
                ImeLog("select idx=%d OOR: cands=%zu page=%d ps=%d code=[%s]",
                       idx, m_cands.size(), m_page, ps, m_code.c_str());
                return true;   // 越界忽略
            }
            const bool remember = ctrl && g_set.ctrlNumCustom;
            CommitByIndex(idx, pic, remember);             // 整串上屏
            return true;
        }
        return true;   // 候选态下越界数字忽略
    }
    // 编码态（未出候选）：数字 = 笔形码（音形输入，1-8 进编码）。
    // 小键盘设成「仅选字」时不做笔形码。
    const bool forceSelect = numpad && (g_set.numpadMode == 1);
    // W28：编码态笔形码条件在「音形」之外再加「纯笔形模式」——纯笔形下
    // 数字 1-8 始终是笔形码，即使音形开关未开。
    if (!forceSelect && (g_set.yinXing || g_set.pureStroke) && !m_code.empty() &&
        c >= '1' && c <= '8') {
        AppendCode(c, pic);
    }
    return true;
}

// 功能：空格/回车/退格/ESC、候选翻页与以词定字的按键处理。
// 参数：pic TSF 上下文；vk 虚拟键码。
// 返回：无（所有分支均为最终处理）。
void CTextService::handleNavOrEditKey(ITfContext* pic, UINT vk)
{
    if (vk == VK_SPACE) {
        ConfirmFirst(pic);
        return;
    }
    if (vk == VK_RETURN) {
        // 整串选字：回车 = 空格同义（确认/出候选），不做逐组跳。
        ConfirmFirst(pic);
        return;
    }
    if (vk == VK_BACK) {
        ImeLog("backspace: code=%zu cand=%d", m_code.size(), (int)m_candShown);
        DeleteLastCode(pic);
        return;
    }
    if (vk == VK_ESCAPE) {
        CancelInput(pic);
        return;
    }
    // 翻页：+ - PgUp PgDn 始终可用；, . [ ] 由设置开关控制。
    // [ / ] 在关掉「以词定字」时才当翻页键（智能ABC 里它们是取首/尾字）。
    if (m_candShown) {
        if (g_set.pageBracket && vk == VK_OEM_4) { TakeCharFromCandidate(true, pic); return; }
        if (g_set.pageBracket && vk == VK_OEM_6) { TakeCharFromCandidate(false, pic); return; }
        const bool next = (vk == VK_OEM_PLUS || vk == VK_NEXT || vk == VK_DOWN ||
                           (!g_set.pageBracket && vk == VK_OEM_6) ||
                           (g_set.pageComma   && vk == VK_OEM_PERIOD));
        const bool prev = (vk == VK_OEM_MINUS || vk == VK_PRIOR || vk == VK_UP ||
                           (!g_set.pageBracket && vk == VK_OEM_4) ||
                           (g_set.pageComma   && vk == VK_OEM_COMMA));
        if (next || prev) {
            const int ps = (g_set.pageSize >= 4 && g_set.pageSize <= 9) ? g_set.pageSize : 9;
            size_t pages = (m_cands.size() + ps - 1) / ps;
            if (pages == 0) pages = 1;
            m_page = (m_page + (next ? 1 : -1) + (int)pages) % (int)pages;
            ImeLog("page: next=%d page=%d pages=%zu ps=%d cands=%zu",
                   (int)next, m_page, pages, ps, m_cands.size());
            RefreshCandidatePage();
            UiReposition();
        }
        return;
    }
    if (vk == VK_OEM_4) { m_takeFirst = true; m_takeLast = false; DoConvert(pic); return; }
    if (vk == VK_OEM_6) { m_takeLast = true; m_takeFirst = false; DoConvert(pic); return; }
}

// ---------------------------------------------------------------------------
// ITfKeyEventSink
// ---------------------------------------------------------------------------
STDMETHODIMP CTextService::OnSetFocus(BOOL fForeground)
{
    // 只有拿到键盘焦点的那个进程显示状态条/编码窗/候选窗。
    // 否则系统中每个加载过本 TIP 的应用进程都会各显示一条，屏幕上出现多条残留指示条。
    if (fForeground) {
        AbcCheckSettingsChanged();   // 其它进程的设置窗口改过 ini 就地重载
        if (g_ui.hwndStatus == nullptr && g.module)
            UiCreateWindows(reinterpret_cast<HINSTANCE>(g.module));
        // 换到新文档：丢掉上一处未上屏的编码，并重置 composition 能力探测（W4）
        if (!m_code.empty() || !m_segs.empty() || m_candShown || m_composition != nullptr)
            ResetInputState();
        m_compFallback = false;
        UiSetStatus();
        UiShow(true, false, false);
    } else {
        UiShow(false, false, false);
    }
    return S_OK;
}
STDMETHODIMP CTextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten)
{ return HandleKey(pic, wParam, lParam, true,  true, pfEaten); }
STDMETHODIMP CTextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten)
{ return HandleKey(pic, wParam, lParam, true,  false, pfEaten); }
STDMETHODIMP CTextService::OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten)
{ return HandleKey(pic, wParam, lParam, false, true, pfEaten); }
STDMETHODIMP CTextService::OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten)
{ return HandleKey(pic, wParam, lParam, false, false, pfEaten); }
STDMETHODIMP CTextService::OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten)
{ (void)pic; (void)rguid; if (pfEaten) *pfEaten = FALSE; return S_OK; }

// ---------------------------------------------------------------------------
// ITfCompositionSink —— 应用/系统外部终止 composition
// ---------------------------------------------------------------------------
STDMETHODIMP CTextService::OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition)
{
    (void)ecWrite; (void)pComposition;
    // 余码保护（2026-12-07）：CommitByIndex 余码分支会置 m_keepOnTerminate。我们自己
    // 排队的「CommitComposition（上屏已选汉字）」执行 EndComposition 时同步触发本回调，
    // 此时 m_code=余码、m_cands/m_candShown 已由该分支重算好，且队列里还排着一个
    // StartComposition(余码)。若照旧全清余码态，下一次选字键会落到「纯数字直输」（实测
    // womenzai：第一次选「我们」余 zai，第二次按 1 出全角 １ 而非「在」）。置位期间只清
    // composition 引用位、保留余码内存态并复位标志；真·外部终止（宿主切走 / 系统回收）
    // 才走下方全清路径。
    if (m_keepOnTerminate) {
        m_keepOnTerminate = false;
        m_compState = CompState::None;
        if (m_composition) { m_composition->Release(); m_composition = nullptr; }
        ImeLog("OnCompositionTerminated: internal commit -> preserve remain code=[%s] cands=%d",
               m_code.c_str(), (int)m_candShown);
        return S_OK;
    }
    m_compState = CompState::None;
    if (m_composition) { m_composition->Release(); m_composition = nullptr; }
    m_segs.clear();
    m_pendLen = 0;
    m_pendText.clear();
    m_matchLen = 0;
    m_code.clear(); m_cands.clear(); m_candShown = false; m_page = 0;
    m_takeFirst = m_takeLast = false;
    ResetConvertState();
    UiSetCode("");
    UiShow(true, false, false);
    return S_OK;
}

// ---------------------------------------------------------------------------
// ITfThreadMgrEventSink
// ---------------------------------------------------------------------------
STDMETHODIMP CTextService::OnInitDocumentMgr(ITfDocumentMgr* pdim) { (void)pdim; return S_OK; }
STDMETHODIMP CTextService::OnUninitDocumentMgr(ITfDocumentMgr* pdim) { (void)pdim; return S_OK; }
STDMETHODIMP CTextService::OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* pdimPrevFocus)
{
    // W4：切换文档（排除首次获得焦点 pdimPrevFocus==nullptr）时重置输入态，
    // 避免文档 A 的编码/候选串到文档 B。状态下沉到统一函数，供 W5/W10 复用。
    if (pdimFocus != pdimPrevFocus && pdimPrevFocus != nullptr &&
        (!m_code.empty() || !m_segs.empty() || m_candShown || m_composition != nullptr))
        ResetInputState();
    return S_OK;
}
STDMETHODIMP CTextService::OnPushContext(ITfContext* pic) { (void)pic; return S_OK; }
STDMETHODIMP CTextService::OnPopContext(ITfContext* pic) { (void)pic; return S_OK; }
