// abc_settings.cpp — 设置存储（settings.ini）+ QQ 输入法风格设置窗口。
// 五个页签：常用 / 按键 / 外观 / 词库 / 高级。改动即时保存并生效；
// 底部另有「确定 / 取消」：确定 = 关闭（改动已生效），取消 = 回滚到本次打开时的设置。
// 所有控件在运行时创建，不依赖资源脚本；纯 Win32，无 CRT 之外的依赖。
#include "abc_settings.h"
#include "abc_tip.h"

#include <windows.h>
#include <commdlg.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>
#include <vector>

AbcSettings g_set;

// ---------------------------------------------------------------------------
// ini 持久化：%APPDATA%\AbcIme\settings.ini
// W13（编码约定）：沿用 Windows 经典 ini（profile API）。新建文件为系统 ANSI
// 编码（简体中文系统即 GBK），因此「值」只保证键名与 ASCII 值（皮肤文件名）
// 跨语言环境可靠；若把皮肤文件名写成非 ASCII，在非中文 ACP 系统上可能读不回。
// 未改为 UTF-16LE 是有意为之：全项目 26 处读写都走 profile API，改编码要
// 同步改读写与迁移逻辑，收益仅限皮肤名，本轮不动（文档注明限制）。
// ---------------------------------------------------------------------------
static std::wstring IniPathW()
{
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0 || n >= sizeof(buf) / sizeof(buf[0])) return std::wstring();
    std::wstring dir(buf, n);
    dir += L"\\AbcIme";
    // W14：目录建不出来（只读/权限）时直接判失败，不再带着空路径继续写
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return std::wstring();
    return dir + L"\\settings.ini";
}

// W15：ini 读写的串行保护（设置线程写、TIP 线程检测/重载）。
static std::recursive_mutex g_iniMu;
// 上次加载/保存时的 ini 修改时间（全 0 = 从未加载）
static FILETIME g_iniCached = {};

static void CacheIniTime(const std::wstring& ini)
{
    HANDLE h = CreateFileW(ini.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    GetFileTime(h, nullptr, nullptr, &g_iniCached);
    CloseHandle(h);
}

// ---------------------------------------------------------------------------
// 皮肤：程序目录 skins\*.ini（自动扫描，改一个 ini 就是一套新皮肤）
// ---------------------------------------------------------------------------
AbcSkin g_skin;

std::wstring AbcSkinsDir()
{
    static std::wstring cached;
    if (!cached.empty()) return cached;
    HMODULE hm = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&AbcSkinsDir), &hm) || hm == nullptr)
        return std::wstring();
    wchar_t path[MAX_PATH * 2] = {};
    if (GetModuleFileNameW(hm, path, MAX_PATH * 2) == 0) return std::wstring();
    std::wstring dir(path);
    const size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos) dir = dir.substr(0, pos);
    dir += L"\\skins";
    CreateDirectoryW(dir.c_str(), nullptr);
    cached = dir;
    return cached;
}

namespace {
// "#RRGGBB" / "RRGGBB" -> COLORREF(0x00BBGGRR)；解析失败用 def
// 严格校验：只接受恰好 6 位十六进制，避免 "#FFF"/"0x112233" 被 %2x 误解成错误颜色
unsigned long ParseColor(const wchar_t* s, unsigned long def)
{
    if (s == nullptr) return def;
    while (*s == L' ' || *s == L'\t') ++s;
    if (*s == L'#') ++s;
    auto isHex = [](wchar_t c) {
        return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
    };
    for (int i = 0; i < 6; ++i)
        if (!isHex(s[i])) return def;
    if (s[6] != L'\0') return def;      // 多余字符（含手写空格）一律回退默认
    unsigned int r = 0, g = 0, b = 0;
    if (swscanf(s, L"%2x%2x%2x", &r, &g, &b) != 3) return def;
    return RGB(r, g, b);
}

std::wstring SkinStr(const wchar_t* key, const wchar_t* def, const std::wstring& ini)
{
    wchar_t buf[512] = {};
    GetPrivateProfileStringW(L"skin", key, def, buf, 511, ini.c_str());
    std::wstring s(buf);
    // 去掉首尾空白（手写 ini 常见）
    const size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return std::wstring();
    const size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

int SkinInt(const wchar_t* key, int def, const std::wstring& ini)
{
    return (int)GetPrivateProfileIntW(L"skin", key, def, ini.c_str());
}
}  // namespace

bool AbcLoadSkinFile(const std::wstring& file, AbcSkin& out)
{
    const std::wstring dir = AbcSkinsDir();
    if (dir.empty() || file.empty()) return false;
    const std::wstring ini = dir + L"\\" + file + L".ini";
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) return false;

    AbcSkin s;                       // 结构默认值即内置白，缺项逐项回落
    s.file = file;
    s.name = SkinStr(L"name", file.c_str(), ini);
    if (s.name.empty()) s.name = file;
    s.font = SkinStr(L"font", L"Microsoft YaHei UI", ini);
    if (s.font.empty()) s.font = L"Microsoft YaHei UI";
    s.bg        = ParseColor(SkinStr(L"bg",        L"#FFFFFF", ini).c_str(), s.bg);
    s.bg2       = ParseColor(SkinStr(L"bg2",       L"",        ini).c_str(), s.bg);
    s.border    = ParseColor(SkinStr(L"border",    L"#D2D2D2", ini).c_str(), s.border);
    s.text      = ParseColor(SkinStr(L"text",      L"#222222", ini).c_str(), s.text);
    s.index     = ParseColor(SkinStr(L"index",     L"#9C9C9C", ini).c_str(), s.index);
    s.selbg     = ParseColor(SkinStr(L"selbg",     L"#DDEBFF", ini).c_str(), s.selbg);
    s.seltext   = ParseColor(SkinStr(L"seltext",   L"#0F59D0", ini).c_str(), s.seltext);
    s.accent    = ParseColor(SkinStr(L"accent",    L"#2D78F0", ini).c_str(), s.accent);
    s.muted     = ParseColor(SkinStr(L"muted",     L"#777777", ini).c_str(), s.muted);
    s.off       = ParseColor(SkinStr(L"off",       L"#D8D8D8", ini).c_str(), s.off);
    s.sep       = ParseColor(SkinStr(L"sep",       L"#E2E2E2", ini).c_str(), s.sep);
    s.badgeText = ParseColor(SkinStr(L"badgetext", L"#FFFFFF", ini).c_str(), s.badgeText);
    s.acttext   = ParseColor(SkinStr(L"acttext",   L"",        ini).c_str(), 0);
    int r = SkinInt(L"radius", s.radius, ini);
    if (r < 0) r = 0;
    if (r > 24) r = 24;
    s.radius = r;
    out = s;
    return true;
}

void AbcScanSkins(std::vector<AbcSkin>& out)
{
    out.clear();
    const std::wstring dir = AbcSkinsDir();
    if (dir.empty()) return;
    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileW((dir + L"\\*.ini").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring fn(fd.cFileName);
        const size_t dot = fn.find_last_of(L'.');
        if (dot == std::wstring::npos) continue;
        AbcSkin s;
        if (AbcLoadSkinFile(fn.substr(0, dot), s)) out.push_back(s);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(),
              [](const AbcSkin& a, const AbcSkin& b) { return a.name < b.name; });
}

void AbcReloadSkin()
{
    if (g_set.skin.empty()) {        // 空 = 内置默认
        g_skin = AbcSkin();
        return;
    }
    AbcSkin s;
    if (AbcLoadSkinFile(g_set.skin, s)) { g_skin = s; return; }
    // 指定皮肤文件被删：退回内置默认（不阻塞输入法本身）
    g_skin = AbcSkin();
}

// ---------------------------------------------------------------------------
// M3：设置项单一来源表。键名、默认值、界面控件、内存字段的映射只在这里维护；
// 加载、保存、界面回填/收集全部遍历本表，新增设置项只需加一行。
// page < 0 表示无复选框（下拉框等由界面代码单独处理）。
// ---------------------------------------------------------------------------
namespace {

// 控件 ID（与设置项表同一编译单元内可见）
enum {
    // 常用
    ID_SP_FULL = 101, ID_SP_SHUANG, ID_SP_SPACE, ID_ST_CHINESE, ID_ST_ENGLISH,
    ID_ST_FULL, ID_ST_HALF, ID_ST_CNP, ID_ST_ENP, ID_PS_COMBO,
    // 按键
    ID_KK_SHIFT = 120, ID_KK_CTRL, ID_KK_COMMIT, ID_KK_MINUS, ID_KK_COMMA,
    ID_KK_BRACKET, ID_KK_NPINPUT, ID_KK_NPSELECT, ID_KK_CTRLCUSTOM,
    ID_KK_LETTERSELECT,
    // 外观
    ID_AP_FONT = 130, ID_AP_FOLLOW, ID_AP_SEGFULL, ID_AP_SEGPUNCT, ID_AP_SEGSP,
    ID_AP_SKIN, ID_AP_SKINSCAN,
    // 词库
    ID_DC_SMART = 140, ID_DC_IMPORT, ID_DC_EXPORT, ID_DC_CLEAR, ID_DC_RESET,
    ID_DC_STATS,
    // 高级
    ID_AD_V = 150, ID_AD_I, ID_AD_YX, ID_AD_PS, ID_AD_LOG
};

struct SettingItem {
    const wchar_t* key;       // ini 键名
    int            def;       // 缺省值
    int            page;      // 所属页（-1 = 无复选框）
    int            idOn;      // 勾选/选中对应控件
    int            idOff;     // 互斥的另一半（0 = 普通复选框）
    int          (*get)(const AbcSettings&);   // 读指定设置实例
    void         (*set)(AbcSettings&, int);    // 写指定设置实例（含取值域约束）
};

const SettingItem kSetItems[] = {
    // 常用
    {L"spaceConvert",   1, 0, ID_SP_SPACE,   0,            [](const AbcSettings& s){ return s.spaceConvert ? 1 : 0; }, [] (AbcSettings& s, int v) { s.spaceConvert = v != 0; }},
    {L"shuangpin",      0, 0, ID_SP_SHUANG,  ID_SP_FULL,   [](const AbcSettings& s){ return s.shuangpin ? 1 : 0; },    [] (AbcSettings& s, int v) { s.shuangpin = v != 0; }},
    {L"pageSize",       9, -1, 0,            0,            [](const AbcSettings& s){ return s.pageSize; },             [] (AbcSettings& s, int v) { s.pageSize = (v == 4 || v == 6 || v == 9) ? v : 9; }},
    {L"startChinese",   1, 0, ID_ST_CHINESE, ID_ST_ENGLISH,[](const AbcSettings& s){ return s.startChinese ? 1 : 0; },  [] (AbcSettings& s, int v) { s.startChinese = v != 0; }},
    {L"startFull",      1, 0, ID_ST_FULL,    ID_ST_HALF,   [](const AbcSettings& s){ return s.startFull ? 1 : 0; },     [] (AbcSettings& s, int v) { s.startFull = v != 0; }},
    {L"startCnPunct",   1, 0, ID_ST_CNP,     ID_ST_ENP,    [](const AbcSettings& s){ return s.startCnPunct ? 1 : 0; }, [] (AbcSettings& s, int v) { s.startCnPunct = v != 0; }},
    // 按键
    {L"cnToggleKey",    0, 1, ID_KK_CTRL,    ID_KK_SHIFT,  [](const AbcSettings& s){ return s.cnToggleKey; },           [] (AbcSettings& s, int v) { s.cnToggleKey = v == 1 ? 1 : 0; }},
    {L"commitOnToggle", 1, 1, ID_KK_COMMIT,  0,            [](const AbcSettings& s){ return s.commitOnToggle ? 1 : 0; },[] (AbcSettings& s, int v) { s.commitOnToggle = v != 0; }},
    {L"pageMinus",      1, 1, ID_KK_MINUS,   0,            [](const AbcSettings& s){ return s.pageMinus ? 1 : 0; },     [] (AbcSettings& s, int v) { s.pageMinus = v != 0; }},
    {L"pageComma",      1, 1, ID_KK_COMMA,   0,            [](const AbcSettings& s){ return s.pageComma ? 1 : 0; },     [] (AbcSettings& s, int v) { s.pageComma = v != 0; }},
    {L"pageBracket",    1, 1, ID_KK_BRACKET, 0,            [](const AbcSettings& s){ return s.pageBracket ? 1 : 0; },   [] (AbcSettings& s, int v) { s.pageBracket = v != 0; }},
    {L"numpadMode",     0, 1, ID_KK_NPSELECT,ID_KK_NPINPUT,[](const AbcSettings& s){ return s.numpadMode; },             [] (AbcSettings& s, int v) { s.numpadMode = v == 1 ? 1 : 0; }},
    {L"ctrlNumCustom",  1, 1, ID_KK_CTRLCUSTOM, 0,         [](const AbcSettings& s){ return s.ctrlNumCustom ? 1 : 0; }, [] (AbcSettings& s, int v) { s.ctrlNumCustom = v != 0; }},
    {L"letterSelect",   0, 1, ID_KK_LETTERSELECT, 0,       [](const AbcSettings& s){ return s.letterSelect ? 1 : 0; },  [] (AbcSettings& s, int v) { s.letterSelect = v != 0; }},
    // 外观
    {L"candFont",       1, -1, 0,            0,            [](const AbcSettings& s){ return s.candFont; },              [] (AbcSettings& s, int v) { s.candFont = (v < 0 || v > 2) ? 1 : v; }},
    {L"candFollow",     1, 2, ID_AP_FOLLOW,  0,            [](const AbcSettings& s){ return s.candFollow ? 1 : 0; },    [] (AbcSettings& s, int v) { s.candFollow = v != 0; }},
    {L"showFullSeg",    1, 2, ID_AP_SEGFULL, 0,            [](const AbcSettings& s){ return s.showFullSeg ? 1 : 0; },   [] (AbcSettings& s, int v) { s.showFullSeg = v != 0; }},
    {L"showPunctSeg",   1, 2, ID_AP_SEGPUNCT,0,            [](const AbcSettings& s){ return s.showPunctSeg ? 1 : 0; },  [] (AbcSettings& s, int v) { s.showPunctSeg = v != 0; }},
    {L"showSpSeg",      1, 2, ID_AP_SEGSP,   0,            [](const AbcSettings& s){ return s.showSpSeg ? 1 : 0; },     [] (AbcSettings& s, int v) { s.showSpSeg = v != 0; }},
    // 词库
    {L"smartFreq",      1, 3, ID_DC_SMART,   0,            [](const AbcSettings& s){ return s.smartFreq ? 1 : 0; },     [] (AbcSettings& s, int v) { s.smartFreq = v != 0; }},
    // Tier0 热频词加载档位（照老方案，2026-12-10）：无 UI 控件（page=-1，同 pageSize 先例），
    // 仅 settings.ini 可覆盖；默认 5000/5000 = A 档推荐。取值域 [0,1000000]，非法回落 5000。
    {L"hotWordMin",   5000, -1, 0,            0,            [](const AbcSettings& s){ return s.hotWordMin; },          [] (AbcSettings& s, int v) { s.hotWordMin = (v < 0 || v > 1000000) ? 5000 : v; }},
    {L"hotSentMin",   5000, -1, 0,            0,            [](const AbcSettings& s){ return s.hotSentMin; },          [] (AbcSettings& s, int v) { s.hotSentMin = (v < 0 || v > 1000000) ? 5000 : v; }},
    // 高级
    {L"vMode",          1, 4, ID_AD_V,       0,            [](const AbcSettings& s){ return s.vMode ? 1 : 0; },         [] (AbcSettings& s, int v) { s.vMode = v != 0; }},
    {L"iMode",          1, 4, ID_AD_I,       0,            [](const AbcSettings& s){ return s.iMode ? 1 : 0; },         [] (AbcSettings& s, int v) { s.iMode = v != 0; }},
    {L"yinXing",        1, 4, ID_AD_YX,      0,            [](const AbcSettings& s){ return s.yinXing ? 1 : 0; },       [] (AbcSettings& s, int v) { s.yinXing = v != 0; }},
    {L"pureStroke",     0, 4, ID_AD_PS,      0,            [](const AbcSettings& s){ return s.pureStroke ? 1 : 0; },    [] (AbcSettings& s, int v) { s.pureStroke = v != 0; }},
    {L"debugLog",       0, 4, ID_AD_LOG,     0,            [](const AbcSettings& s){ return s.debugLog ? 1 : 0; },      [] (AbcSettings& s, int v) { s.debugLog = v != 0; }},
};

}  // namespace

void AbcLoadSettings()
{
    std::lock_guard<std::recursive_mutex> lk(g_iniMu);
    const std::wstring ini = IniPathW();
    auto iget = [&ini](const wchar_t* key, int def) {
        return GetPrivateProfileIntW(L"settings", key, def, ini.c_str());
    };
    // M3：键名/默认值/字段映射统一由 kSetItems 提供
    AbcSettings tmp = g_set;                     // 保留表外字段（skin）现值
    for (const SettingItem& it : kSetItems) it.set(tmp, iget(it.key, it.def));
    {   // 皮肤：默认 QQ 拼音（随安装包部署）；空串表示内置白
        wchar_t buf[128] = {};
        GetPrivateProfileStringW(L"settings", L"skin", L"QQ拼音", buf, 127, ini.c_str());
        tmp.skin = buf;
    }
    g_set = tmp;
    CacheIniTime(ini);   // W15：加载成功后记下 mtime，供其它进程改动检测
}

// W15：整节一次性写出（原实现顺序调用 26 次 WritePrivateProfileStringW，
// 每次都可能整文件重写；并发下还会与检测线程交错）。返回 false = 写盘失败。
bool AbcSaveSettings()
{
    const std::wstring ini = IniPathW();
    if (ini.empty()) return false;
    std::lock_guard<std::recursive_mutex> lk(g_iniMu);
    std::wstring sec;
    auto add = [&sec](const wchar_t* key, int v) {
        wchar_t buf[64] = {};
        _snwprintf(buf, 63, L"%s=%d", key, v);
        sec += buf;
        sec.push_back(L'\0');
    };
    for (const SettingItem& it : kSetItems) add(it.key, it.get(g_set));
    sec.push_back(L'\0');   // 双 NUL 结尾
    bool ok = WritePrivateProfileSectionW(L"settings", sec.c_str(), ini.c_str()) != 0;
    // 皮肤是字符串值，单独写（整节接口只收 key=int）
    if (!WritePrivateProfileStringW(L"settings", L"skin", g_set.skin.c_str(), ini.c_str()))
        ok = false;
    if (ok) CacheIniTime(ini);
    return ok;
}

void AbcCheckSettingsChanged()
{
    std::lock_guard<std::recursive_mutex> lk(g_iniMu);
    FILETIME ft = {};
    const std::wstring ini = IniPathW();
    HANDLE h = CreateFileW(ini.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        GetFileTime(h, nullptr, nullptr, &ft);
        CloseHandle(h);
    }
    if (g_iniCached.dwLowDateTime == ft.dwLowDateTime &&
        g_iniCached.dwHighDateTime == ft.dwHighDateTime)
        return;                       // 没变（含两边都为空文件的情况）
    g_iniCached = ft;
    AbcLoadSettings();
    AbcApplyToUi();
}

// ---------------------------------------------------------------------------
// 设置窗口：自绘页签 + 原生控件
// ---------------------------------------------------------------------------
namespace {

const wchar_t* kSetClass   = L"AbcSettingsWnd";
const wchar_t* kSetTitle   = L"智能 ABC 风格输入法 - 设置";
const wchar_t* kSetUnsaved = L"智能 ABC 风格输入法 - 设置（未保存）";
const int      kSetW       = 640;    // 客户区宽度
const int      kSetH       = 440;    // 页签 + 页面区高度（不含底部按钮栏）
const int      kTabH       = 44;
const int      kBtnH       = 46;     // 底部「确定 / 取消」操作栏高度
const int      kClientH    = kSetH + kBtnH;   // 实际客户区高度
const int      kTabW       = 92;
const COLORREF kAccent     = RGB(0x0F, 0x59, 0xD0);
const COLORREF kTabText    = RGB(0x33, 0x33, 0x33);
const COLORREF kHeaderBg   = RGB(0xF7, 0xF9, 0xFC);
const COLORREF kHeaderLine = RGB(0xE4, 0xEA, 0xF2);

const wchar_t* kTabNames[6] = { L"常用", L"按键", L"外观", L"词库", L"高级", L"关于" };

HWND  s_hwnd  = nullptr;          // 主窗
volatile LONG s_openState = 0;    // 0=未打开/已关闭 1=创建中 2=已打开（单实例）
HWND  s_pages[6] = {};            // 每页容器
int   s_cur   = 0;
HFONT s_font  = nullptr;
HFONT s_fontB = nullptr;
HBRUSH s_brWhite = nullptr;
std::vector<AbcSkin> s_skins;     // 扫描到的皮肤（下拉框索引 - 1）
AbcSettings s_snapshot;           // 打开设置窗口时的设置快照（「取消」回滚用）
AbcSettings s_current;            // 界面当前状态（设置线程只读写此副本）

// 控件 ID 已随 kSetItems 前移到文件前部统一声明。

HWND MkCtrl(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style,
            int id, int x, int y, int w, int h)
{
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    if (c) SendMessageW(c, WM_SETFONT, (WPARAM)s_font, TRUE);
    return c;
}

HWND MkGroup(HWND parent, const wchar_t* text, int x, int y, int w)
{
    HWND c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE,
                             x, y, w, 20, parent, nullptr, nullptr, nullptr);
    if (c) SendMessageW(c, WM_SETFONT, (WPARAM)s_fontB, TRUE);
    return c;
}

HWND MkCombo(HWND parent, int id, int x, int y, int w)
{
    HWND c = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", L"",
                             WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
                             x, y, w, 120, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    if (c) SendMessageW(c, WM_SETFONT, (WPARAM)s_font, TRUE);
    return c;
}

// 控件分散在 5 个页容器上；ApplyAll 一次读取全部页，取值必须跨页查找，
// 不能只查当前页（否则非当前页控件取不到，会被当作 false 清零）。
HWND FindPageControl(int id)
{
    for (int i = 0; i < 6; ++i) {
        if (HWND c = GetDlgItem(s_pages[i], id)) return c;
    }
    return nullptr;
}

bool IsChecked(int id)
{
    HWND c = FindPageControl(id);
    return c && SendMessageW(c, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

// 扫描皮肤目录并重建下拉列表：第 0 项固定为「默认（内置白）」
void FillSkinCombo()
{
    HWND cb = GetDlgItem(s_pages[2], ID_AP_SKIN);
    if (cb == nullptr) return;
    AbcScanSkins(s_skins);
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"默认（内置白）");
    int sel = 0;
    for (size_t i = 0; i < s_skins.size(); ++i) {
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)s_skins[i].name.c_str());
        if (!s_current.skin.empty() && s_skins[i].file == s_current.skin) sel = (int)i + 1;
    }
    // 皮肤文件缺失（例如被删）时落到第一项，避免下拉框空显示
    SendMessageW(cb, CB_SETCURSEL, sel, 0);
}

int ComboIndex(int id)
{
    HWND c = FindPageControl(id);
    return c ? (int)SendMessageW(c, CB_GETCURSEL, 0, 0) : -1;
}

// A1：设置线程不再直接写 g_set / 不直接碰字体窗口。
// 统一把「设置快照」交给拥有自绘窗口的 UI 线程：写 g_set、落盘、重载皮肤/字体。
// 同线程（常见：设置窗口由 UI 线程的消息循环驱动）时直接执行。
static bool IsWindowThread(HWND h)
{
    return h != nullptr && GetWindowThreadProcessId(h, nullptr) == GetCurrentThreadId();
}

static HWND UiOwnerWindow()
{
    return g_ui.hwndStatus ? g_ui.hwndStatus
         : (g_ui.hwndCode ? g_ui.hwndCode : g_ui.hwndCand);
}

// 取当前生效设置（供设置窗口打开时建立自己的副本，避免跨线程读 g_set）
static void FetchSettings(AbcSettings* out)
{
    HWND h = UiOwnerWindow();
    if (h != nullptr && !IsWindowThread(h)) {
        struct Ctx { AbcSettings s; } ctx;
        if (SendMessageW(h, WM_ABC_APPLY_UI, 2, (LPARAM)&ctx)) { *out = ctx.s; return; }
    }
    *out = g_set;
}

// 应用一份设置快照：返回落盘是否成功
static bool ApplySettingsOnUi(const AbcSettings& next)
{
    HWND h = UiOwnerWindow();
    if (h != nullptr && !IsWindowThread(h)) {
        struct Ctx { AbcSettings s; bool ok; } ctx{ next, false };
        SendMessageW(h, WM_ABC_APPLY_UI, 1, (LPARAM)&ctx);
        return ctx.ok;
    }
    g_set = next;
    const bool ok = AbcSaveSettings();
    AbcRequestApplyToUi();          // 同线程/无窗口：立即应用
    return ok;
}

// 任一设置变化：写内存 -> 落盘 -> 立即生效
void ApplyAll()
{
    // A1：先在设置线程的副本上收集，再整份交给 UI 线程写 g_set/落盘/应用
    AbcSettings next = s_current;
    // M3：普通复选框/单选组统一从表收集，避免与加载/保存清单漂移
    for (const SettingItem& it : kSetItems) {
        if (it.page < 0) continue;                 // 下拉框单独处理
        it.set(next, IsChecked(it.idOn) ? 1 : 0);
    }
    {
        static const int psMap[3] = { 4, 6, 9 };
        const int i = ComboIndex(ID_PS_COMBO);
        if (i >= 0 && i < 3) next.pageSize = psMap[i];
    }
    {
        const int i = ComboIndex(ID_AP_FONT);
        if (i >= 0 && i < 3) next.candFont = i;
    }
    {
        // 皮肤下拉框：0 = 内置默认（空串），其余为 skins 目录里的 ini 文件名
        const int i = ComboIndex(ID_AP_SKIN);
        if (i == 0) next.skin.clear();
        else if (i > 0 && (size_t)(i - 1) < s_skins.size()) next.skin = s_skins[i - 1].file;
    }

    // W14：写盘失败（只读 APPDATA / 磁盘满）必须在界面上可见，不能静默丢改动
    const bool saved = ApplySettingsOnUi(next);
    s_current = next;
    if (s_hwnd) SetWindowTextW(s_hwnd, saved ? kSetTitle : kSetUnsaved);
}

void RefreshStats()
{
    HWND c = GetDlgItem(s_pages[3], ID_DC_STATS);
    if (c == nullptr) return;
    if (AbcEngineEnsure()) {
        wchar_t buf[160] = {};
        _snwprintf(buf, 159,
                   L"内置词条 %d 条；自定义词 %d 条；词频记录 %d 条",
                   AbcLexCount(), AbcCustomCount(), AbcFreqCount());
        SetWindowTextW(c, buf);
    } else {
        SetWindowTextW(c, L"词库尚未加载（切换到本输入法后自动加载）");
    }
}

void BuildPage(HWND parent, int page)
{
    const int X0 = 28, X1 = 320;   // 两列布局的左起点
    switch (page) {
    case 0:  // 常用
        MkGroup(parent, L"拼音模式", X0, 18, 300);
        MkCtrl(parent, L"BUTTON", L"全拼（智能 ABC 标准）", BS_AUTORADIOBUTTON | WS_GROUP,
               ID_SP_FULL, X0, 46, 240, 22);
        MkCtrl(parent, L"BUTTON", L"双打", BS_AUTORADIOBUTTON,
               ID_SP_SHUANG, X0 + 250, 46, 90, 22);
        MkCtrl(parent, L"BUTTON", L"空格转换（关闭后随敲随出候选，回车上屏字母）",
               BS_AUTOCHECKBOX, ID_SP_SPACE, X0, 78, 420, 22);
        MkGroup(parent, L"初始状态", X0, 118, 300);
        MkCtrl(parent, L"BUTTON", L"中文", BS_AUTORADIOBUTTON | WS_GROUP,
               ID_ST_CHINESE, X0, 146, 90, 22);
        MkCtrl(parent, L"BUTTON", L"英文", BS_AUTORADIOBUTTON,
               ID_ST_ENGLISH, X0 + 96, 146, 90, 22);
        MkCtrl(parent, L"BUTTON", L"全角", BS_AUTORADIOBUTTON | WS_GROUP,
               ID_ST_FULL, X1, 146, 90, 22);
        MkCtrl(parent, L"BUTTON", L"半角", BS_AUTORADIOBUTTON,
               ID_ST_HALF, X1 + 96, 146, 90, 22);
        MkCtrl(parent, L"BUTTON", L"中文标点", BS_AUTORADIOBUTTON | WS_GROUP,
               ID_ST_CNP, X0, 176, 110, 22);
        MkCtrl(parent, L"BUTTON", L"英文标点", BS_AUTORADIOBUTTON,
               ID_ST_ENP, X0 + 116, 176, 110, 22);
        MkGroup(parent, L"其他", X0, 216, 300);
        MkCtrl(parent, L"STATIC", L"每页候选词数：", 0, 0, X0, 246, 110, 20);
        {
            HWND cb = MkCombo(parent, ID_PS_COMBO, X0 + 114, 243, 80);
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"4");
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"6");
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"9");
        }
        break;
    case 1:  // 按键
        MkGroup(parent, L"中英文切换", X0, 18, 300);
        MkCtrl(parent, L"BUTTON", L"按 Shift 键切换", BS_AUTORADIOBUTTON | WS_GROUP,
               ID_KK_SHIFT, X0, 46, 170, 22);
        MkCtrl(parent, L"BUTTON", L"按 Ctrl 键切换", BS_AUTORADIOBUTTON,
               ID_KK_CTRL, X0 + 180, 46, 170, 22);
        MkCtrl(parent, L"BUTTON", L"中英文切换时，把已输入的内容上屏",
               BS_AUTOCHECKBOX, ID_KK_COMMIT, X0, 76, 380, 22);
        MkGroup(parent, L"候选翻页（候选窗出现后生效）", X0, 116, 400);
        MkCtrl(parent, L"BUTTON", L"减号 / 等号 ( - = )", BS_AUTOCHECKBOX,
               ID_KK_MINUS, X0, 144, 180, 22);
        MkCtrl(parent, L"BUTTON", L"逗号 / 句号 ( , . )", BS_AUTOCHECKBOX,
               ID_KK_COMMA, X0 + 190, 144, 180, 22);
        MkGroup(parent, L"小键盘", X0, 184, 300);
        MkCtrl(parent, L"BUTTON", L"小键盘数字输入（可作音形笔形码）",
               BS_AUTORADIOBUTTON | WS_GROUP, ID_KK_NPINPUT, X0, 212, 300, 22);
        MkCtrl(parent, L"BUTTON", L"小键盘选字（仅候选态起作用，平时直接输出数字）",
               BS_AUTORADIOBUTTON, ID_KK_NPSELECT, X0, 238, 400, 22);
        MkGroup(parent, L"其他快捷键", X0, 276, 420);
        MkCtrl(parent, L"BUTTON", L"Ctrl + 数字：上屏并记忆为自定义词",
               BS_AUTOCHECKBOX, ID_KK_CTRLCUSTOM, X0, 302, 380, 22);
        MkCtrl(parent, L"BUTTON", L"字母选字：候选出现后按 a~i 选第 1~9 个候选",
               BS_AUTOCHECKBOX, ID_KK_LETTERSELECT, X0, 326, 420, 22);
        MkCtrl(parent, L"BUTTON", L"[ / ] 以词定字：取当前候选的首字 / 尾字（取消勾选则用 [ ] 翻页）",
               BS_AUTOCHECKBOX, ID_KK_BRACKET, X0, 350, 540, 22);
        MkCtrl(parent, L"STATIC",
               L"候选出现时按 0 跳到单字页，再按 0 回到整页（固定功能，无需设置）。",
               0, 0, X0, 374, 520, 18);
        break;
    case 2:  // 外观
        MkGroup(parent, L"皮肤", X0, 14, 300);
        MkCtrl(parent, L"STATIC", L"当前皮肤：", 0, 0, X0, 45, 74, 20);
        MkCombo(parent, ID_AP_SKIN, X0 + 78, 41, 190);
        MkCtrl(parent, L"BUTTON", L"重新扫描", BS_PUSHBUTTON, ID_AP_SKINSCAN,
               X0 + 280, 40, 90, 27);
        MkCtrl(parent, L"STATIC",
               L"皮肤文件放在安装目录的 skins 文件夹（*.ini），放入后点「重新扫描」即可选用。",
               0, 0, X0, 74, 560, 18);
        MkGroup(parent, L"候选窗", X0, 104, 300);
        MkCtrl(parent, L"STATIC", L"候选字号：", 0, 0, X0, 132, 90, 20);
        {
            HWND cb = MkCombo(parent, ID_AP_FONT, X0 + 94, 129, 100);
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"小");
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"中");
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"大");
        }
        MkCtrl(parent, L"BUTTON", L"候选窗跟随光标（关闭后显示在状态条下方）",
               BS_AUTOCHECKBOX, ID_AP_FOLLOW, X0, 164, 420, 22);
        MkGroup(parent, L"状态栏显示", X0, 202, 400);
        MkCtrl(parent, L"BUTTON", L"显示全角 / 半角", BS_AUTOCHECKBOX,
               ID_AP_SEGFULL, X0, 230, 170, 22);
        MkCtrl(parent, L"BUTTON", L"显示中 / 英文标点", BS_AUTOCHECKBOX,
               ID_AP_SEGPUNCT, X0 + 180, 230, 180, 22);
        MkCtrl(parent, L"BUTTON", L"显示标准 / 双打", BS_AUTOCHECKBOX,
               ID_AP_SEGSP, X0 + 370, 230, 180, 22);
        break;
    case 3:  // 词库
        MkCtrl(parent, L"BUTTON", L"智能调频（按使用频率自动调整候选顺序）",
               BS_AUTOCHECKBOX, ID_DC_SMART, X0, 18, 420, 22);
        MkCtrl(parent, L"STATIC", L"", 0, ID_DC_STATS, X0, 48, 560, 20);
        MkGroup(parent, L"中文用户词库（%APPDATA%\\AbcIme\\user.tsv）", X0, 84, 520);
        MkCtrl(parent, L"BUTTON", L"导入...", BS_PUSHBUTTON, ID_DC_IMPORT,
               X0, 112, 110, 30);
        MkCtrl(parent, L"BUTTON", L"导出...", BS_PUSHBUTTON, ID_DC_EXPORT,
               X0 + 122, 112, 110, 30);
        MkCtrl(parent, L"BUTTON", L"清空用户词库", BS_PUSHBUTTON, ID_DC_CLEAR,
               X0 + 244, 112, 130, 30);
        MkCtrl(parent, L"BUTTON", L"恢复词频默认", BS_PUSHBUTTON, ID_DC_RESET,
               X0 + 386, 112, 130, 30);
        MkCtrl(parent, L"STATIC",
               L"导入：把所选 user 格式文件合并进当前词库；\n"
               L"导出：把词频与自定义词另存为文件；\n"
               L"清空：删除全部词频记忆与自定义词；恢复词频默认：只清词频。",
               0, 0, X0, 156, 560, 72);
        break;
    case 4:  // 高级
        MkGroup(parent, L"智能辅助", X0, 18, 300);
        MkCtrl(parent, L"BUTTON", L"v 模式（v 开头快速输入符号）",
               BS_AUTOCHECKBOX, ID_AD_V, X0, 46, 380, 22);
        MkCtrl(parent, L"BUTTON", L"i 模式（i 开头输入中文数字，I 开头输入大写）",
               BS_AUTOCHECKBOX, ID_AD_I, X0, 76, 420, 22);
        MkCtrl(parent, L"BUTTON", L"音形输入（拼音后可加 1-8 笔形码过滤重码）",
               BS_AUTOCHECKBOX, ID_AD_YX, X0, 106, 420, 22);
        MkCtrl(parent, L"BUTTON",
               L"纯笔形模式（数字 1-8 直接作笔形码；关闭时数字原样输入）",
               BS_AUTOCHECKBOX, ID_AD_PS, X0, 136, 420, 22);
        MkGroup(parent, L"其他", X0, 180, 300);
        MkCtrl(parent, L"BUTTON", L"输出诊断日志（%TEMP%\\AbcIme\\ime.log，排查输入问题用）",
               BS_AUTOCHECKBOX, ID_AD_LOG, X0, 208, 520, 22);
        break;
    case 5:  // 关于
        MkGroup(parent, L"关于", X0, 14, 300);
        MkCtrl(parent, L"STATIC",
               L"这个软件致敬原智能 ABC 的作者，北京大学教授朱守涛先生。\n"
               L"\n"
               L"我是为了方便五十岁以上的老同志，仍然需要使用电脑，\n"
               L"他们习惯了智能 ABC 输入法，设计了这个软件。\n"
               L"\n"
               L"软件使用了一些智能 ABC 的界面、输入方式和逻辑，并且扩充了用户词库，\n"
               L"也借鉴了其他输入法的一些优点。\n"
               L"\n"
               L"软件允许私人使用，不得作为商业用途。",
               0, 0, X0, 44, 560, 210);
        MkCtrl(parent, L"STATIC", L"作者：石头", 0, 0, X0, 276, 200, 22);
        MkCtrl(parent, L"STATIC", L"2026年12月9日", 0, 0, X0, 304, 240, 22);
        break;
    default:
        break;   // 0-5 六页全覆盖，default 仅为 -Wswitch-default 兜底
    }
}

void LoadPageValues(int page)
{
    auto setCheck = [&](int id, bool v) {
        if (HWND c = GetDlgItem(s_pages[page], id))
            SendMessageW(c, BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0);
    };
    auto setSel = [&](int id, int i) {
        if (HWND c = GetDlgItem(s_pages[page], id))
            SendMessageW(c, CB_SETCURSEL, i, 0);
    };
    // M3：普通复选框/单选组统一按表回填（读设置窗口自己的副本）
    for (const SettingItem& it : kSetItems) {
        if (it.page != page) continue;
        const int v = it.get(s_current);
        setCheck(it.idOn, v != 0);
        if (it.idOff) setCheck(it.idOff, v == 0);
    }
    switch (page) {
    case 0:
        setSel(ID_PS_COMBO, s_current.pageSize == 4 ? 0 : (s_current.pageSize == 6 ? 1 : 2));
        break;
    case 1:
        break;
    case 2:
        FillSkinCombo();
        setSel(ID_AP_FONT, s_current.candFont);
        break;
    case 3:
    case 4:
        break;
    default:
        break;   // 0-5 六页全覆盖，default 仅为 -Wswitch-default 兜底
    }
}

void SwitchPage(int page)
{
    if (page < 0 || page > 5 || page == s_cur) return;
    s_cur = page;
    for (int i = 0; i < 6; ++i)
        ShowWindow(s_pages[i], i == s_cur ? SW_SHOW : SW_HIDE);
    if (s_cur == 3) RefreshStats();
    InvalidateRect(s_hwnd, nullptr, TRUE);
}

// 词库页按钮
void OnLexiconButton(int id)
{
    wchar_t file[MAX_PATH * 2] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = s_hwnd;
    ofn.lpstrFilter = L"用户词库 (*.tsv;*.txt)\0*.tsv;*.txt\0全部文件 (*.*)\0*.*\0";
    ofn.nMaxFile    = (DWORD)(sizeof(file) / sizeof(file[0]));
    ofn.lpstrFile   = file;
    if (id == ID_DC_IMPORT) {
        ofn.lpstrTitle = L"导入用户词库";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
        if (!GetOpenFileNameW(&ofn)) return;
        if (AbcImportUserFile(WideToUtf8(file)))
            MessageBoxW(s_hwnd, L"导入完成，已合并进当前词库。", L"导入用户词库", MB_OK | MB_ICONINFORMATION);
        else
            MessageBoxW(s_hwnd, L"导入失败：文件无法读取或格式不对。", L"导入用户词库", MB_OK | MB_ICONWARNING);
    } else if (id == ID_DC_EXPORT) {
        ofn.lpstrTitle = L"导出用户词库";
        ofn.lpstrDefExt = L"tsv";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
        if (!GetSaveFileNameW(&ofn)) return;
        if (AbcExportUserFile(WideToUtf8(file)))
            MessageBoxW(s_hwnd, L"导出完成。", L"导出用户词库", MB_OK | MB_ICONINFORMATION);
        else
            MessageBoxW(s_hwnd, L"导出失败：目标文件无法写入。", L"导出用户词库", MB_OK | MB_ICONWARNING);
    } else if (id == ID_DC_CLEAR) {
        if (MessageBoxW(s_hwnd,
                        L"将删除全部词频记忆与自定义词（不可恢复）。\n确定继续吗？",
                        L"清空用户词库", MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
        AbcClearUserData();
        MessageBoxW(s_hwnd, L"已清空。", L"清空用户词库", MB_OK | MB_ICONINFORMATION);
    } else if (id == ID_DC_RESET) {
        AbcResetFreq();
        MessageBoxW(s_hwnd, L"词频已恢复默认（自定义词保留）。", L"恢复词频默认",
                    MB_OK | MB_ICONINFORMATION);
    }
    RefreshStats();
}

LRESULT CALLBACK SetWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        // 顶栏：浅色背景 + 选中页签蓝字 + 底部蓝条
        RECT header = { 0, 0, kSetW, kTabH };
        FillRect(hdc, &header, s_brWhite);
        HPEN pen = CreatePen(PS_SOLID, 1, kHeaderLine);
        HPEN op = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, 0, kTabH - 1, nullptr);
        LineTo(hdc, kSetW, kTabH - 1);
        SelectObject(hdc, op);
        DeleteObject(pen);
        HFONT old = (HFONT)SelectObject(hdc, s_font);
        SetBkMode(hdc, TRANSPARENT);
        for (int i = 0; i < 6; ++i) {
            const int tx = 14 + i * kTabW;
            RECT tr = { tx, 0, tx + kTabW, kTabH };
            if (i == s_cur) {
                RECT bar = { tx + 10, kTabH - 4, tx + kTabW - 10, kTabH - 1 };
                HBRUSH bb = CreateSolidBrush(kAccent);
                FillRect(hdc, &bar, bb);
                DeleteObject(bb);
                SetTextColor(hdc, kAccent);
                SelectObject(hdc, s_fontB);
            } else {
                SetTextColor(hdc, kTabText);
            }
            DrawTextW(hdc, kTabNames[i], -1, &tr,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(hdc, old);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        const POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        if (pt.y < kTabH) {
            const int page = ((pt.x - 14) >= 0) ? (pt.x - 14) / kTabW : -1;
            if (page >= 0 && page <= 5) SwitchPage(page);
        }
        return 0;
    }
    case WM_COMMAND: {
        const int id    = LOWORD(wp);
        const int code  = HIWORD(wp);
        if (code == CBN_SELCHANGE) { ApplyAll(); return 0; }
        if (code == BN_CLICKED) {
            switch (id) {
            case ID_DC_IMPORT: case ID_DC_EXPORT:
            case ID_DC_CLEAR:  case ID_DC_RESET:
                OnLexiconButton(id);
                return 0;
            case ID_AP_SKINSCAN:
                FillSkinCombo();     // 重新扫描 skins 目录，保留当前选中
                ApplyAll();          // 新皮肤要真正保存并生效，而不只是刷新下拉框
                return 0;
            case IDOK:
                // 改动在每次操作时已保存并生效；写盘失败则保持窗口打开并提示
                if (!AbcSaveSettings()) {
                    SetWindowTextW(hwnd, kSetUnsaved);
                    MessageBoxW(hwnd, L"设置无法写入（APPDATA 只读或磁盘已满）。\n请检查后重试。",
                                L"设置未保存", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                DestroyWindow(hwnd);
                return 0;
            case IDCANCEL:
                // A1：回滚到打开时的副本；经 UI 线程统一落盘/生效
                ApplySettingsOnUi(s_snapshot);
                s_current = s_snapshot;
                DestroyWindow(hwnd);
                return 0;
            default:
                ApplyAll();
                return 0;
            }
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);            // 销毁并让线程退出；下次打开重建
        return 0;
    case WM_DESTROY: {
        for (int i = 0; i < 6; ++i) s_pages[i] = nullptr;
        s_hwnd = nullptr;
        // 每开一次窗口创建 2 个字体，不释放会持续泄漏 GDI 句柄
        if (s_font)  { DeleteObject(s_font);  s_font  = nullptr; }
        if (s_fontB) { DeleteObject(s_fontB); s_fontB = nullptr; }
        s_brWhite = nullptr;
        InterlockedExchange(&s_openState, 0);
        PostQuitMessage(0);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// 页面容器：白底，负责把静态文本/按钮的背景刷成白色
// A3：页容器统一事件入口。子控件通知（WM_COMMAND / WM_NOTIFY）只在此集中
// 转发到主窗；后续若新增通知类型，也只改这一处，不再散落到窗口过程。
LRESULT DispatchPageEvent(HWND page, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)s_brWhite;
    case WM_COMMAND:
    case WM_NOTIFY:
        // 控件父窗口是页容器，通知默认止步于此；转发给主窗统一处理。
        // 否则 ApplyAll（保存 + 生效）永远不会被调用，所有设置只改外观。
        if (s_hwnd != nullptr) return SendMessageW(s_hwnd, msg, wp, lp);
        return 0;
    default:
        return DefWindowProcW(page, msg, wp, lp);
    }
}

LRESULT CALLBACK PageWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DispatchPageEvent(hwnd, msg, wp, lp);
}

void BuildPages()
{
    static bool pageClassRegistered = false;
    if (!pageClassRegistered) {
        WNDCLASSW pc = {};
        pc.style         = CS_HREDRAW | CS_VREDRAW;
        pc.lpfnWndProc   = PageWndProc;
        pc.hCursor       = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
        pc.hbrBackground = s_brWhite;
        pc.lpszClassName = L"AbcSettingsPage";
        RegisterClassW(&pc);
        pageClassRegistered = true;
    }
    const int pH = kSetH - kTabH;
    for (int i = 0; i < 6; ++i) {
        if (s_pages[i] != nullptr) continue;
        s_pages[i] = CreateWindowExW(0, L"AbcSettingsPage", L"",
                                     WS_CHILD | WS_CLIPCHILDREN,
                                     0, kTabH, kSetW, pH, s_hwnd, nullptr, nullptr, nullptr);
        BuildPage(s_pages[i], i);
        LoadPageValues(i);
        ShowWindow(s_pages[i], i == 0 ? SW_SHOW : SW_HIDE);
    }
    s_cur = 0;
}

DWORD WINAPI SettingsThreadProc(LPVOID)
{
    // 重新初始化本线程的静态状态（主窗已存在时直接前置即可，不会进到这里）
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = SetWndProc;
    wc.hInstance     = GetModuleHandleW(nullptr);   // HMODULE==HINSTANCE 同源指针，冗余强转已去
    wc.hCursor       = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kSetClass;
    RegisterClassExW(&wc);              // 已注册时返回 0，忽略

    if (s_font == nullptr) {
        auto mk = [](int px, int weight) {
            return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                               L"Microsoft YaHei UI");
        };
        s_font  = mk(13, FW_NORMAL);
        s_fontB = mk(13, FW_SEMIBOLD);
        s_brWhite = (HBRUSH)GetStockObject(WHITE_BRUSH);
    }

    RECT wa = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    // 客户区尺寸与窗口尺寸不是一回事：kSetW×kClientH 是客户区，必须用
    // AdjustWindowRectEx 加上标题栏/边框，否则底部按钮与页面右缘会被裁掉
    // （原实现直接拿客户区尺寸当窗口尺寸，导致窗体显示不全）。
    const DWORD wStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr = { 0, 0, kSetW, kClientH };
    AdjustWindowRectEx(&wr, wStyle, FALSE, WS_EX_DLGMODALFRAME);
    const int ww = wr.right - wr.left;
    const int wh = wr.bottom - wr.top;
    s_hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kSetClass,
                             kSetTitle,
                             wStyle,
                             (wa.right - ww) / 2, (wa.bottom - wh) / 3,
                             ww, wh, nullptr, nullptr,
                             wc.hInstance, nullptr);
    if (s_hwnd == nullptr) { InterlockedExchange(&s_openState, 0); return 0; }

    // 底部操作栏：「确定」关闭（改动已即时生效），「取消」回滚到打开时快照
    {
        const int bw = 88, bh = 30;
        const int by = kSetH + (kBtnH - bh) / 2;
        MkCtrl(s_hwnd, L"BUTTON", L"确定", BS_DEFPUSHBUTTON, IDOK,
               kSetW - 2 * bw - 24, by, bw, bh);
        MkCtrl(s_hwnd, L"BUTTON", L"取消", BS_PUSHBUTTON, IDCANCEL,
               kSetW - bw - 14, by, bw, bh);
    }
    // A1：设置窗口建立自己的副本，之后只读写 s_current，不再跨线程读 g_set
    FetchSettings(&s_snapshot);
    s_current = s_snapshot;
    BuildPages();
    RefreshStats();
    ShowWindow(s_hwnd, SW_SHOW);
    UpdateWindow(s_hwnd);
    InterlockedExchange(&s_openState, 2);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

}  // namespace

void AbcOpenSettingsWindow()
{
    if (s_hwnd != nullptr && IsWindow(s_hwnd)) {
        // 关闭 = 隐藏：重新显示并前置
        ShowWindow(s_hwnd, SW_SHOW);
        SetForegroundWindow(s_hwnd);
        return;
    }
    // 原子占位，避免连点两次并行创建两个设置窗口（共享 s_pages/s_skins/s_cur）
    if (InterlockedCompareExchange(&s_openState, 1, 0) != 0) {
        for (int i = 0; i < 50 && (s_hwnd == nullptr || !IsWindow(s_hwnd)); ++i) Sleep(10);
        if (s_hwnd != nullptr && IsWindow(s_hwnd)) {
            ShowWindow(s_hwnd, SW_SHOW);
            SetForegroundWindow(s_hwnd);
        }
        return;
    }
    s_hwnd = nullptr;
    HANDLE h = CreateThread(nullptr, 0, SettingsThreadProc, nullptr, 0, nullptr);
    if (h) CloseHandle(h);              // 线程自己跑消息循环，句柄不需要等
    else   InterlockedExchange(&s_openState, 0);
}

bool AbcSettingsWindowOpen()
{
    return s_hwnd != nullptr && IsWindow(s_hwnd) && IsWindowVisible(s_hwnd);
}
