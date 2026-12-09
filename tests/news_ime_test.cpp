// news_ime_test.cpp — 新闻段落「简拼/全拼/混拼」真机操作测试宿主（2026-12-07）
// 爸爸指示：不检查词库（缺词以后补充）；没有词的继续拆到单字；需真机操作测试。
// 宿主显式激活智能ABC，对段落逐段注入：数字直输 / 中文标点 / 词（编码+按预判位置选候选）
// 缺词则拆单字逐字输入。三种方法各跑一遍，读回 EDIT 文本与期望对比。
// 关键：宿主预判候选位置必须用与真机 IME 相同的词库（deploy8/data，DLL 旁边 data）。
// 编译：g++ -std=c++17 -O2 -mwindows -static -I.. news_ime_test.cpp ../abc_core.cpp -o news_ime_test.exe -luuid -lole32
#include <windows.h>
#include <msctf.h>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include "abc_core.h"

static const CLSID CLSID_AbcIme   = {0x6C1F3A20,0x9E4B,0x4D71,{0x8A,0x55,0x2B,0x7D,0x0E,0x1C,0x4F,0x90}};
static const GUID  GUID_AbcProfile = {0xa2e75c10,0x3b6f,0x4a28,{0x9d,0x41,0x7c,0x0e,0x5b,0x8f,0x1d,0x62}};
static const LANGID LANG_ZH_CN = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);

static HWND g_main = NULL, g_edit = NULL;
// 与真机 IME 相同词库（IME 用 DLL 旁 data；部署在 deploy8）
static const char* g_dataDir =
    "../data";

static bool ActivateSmartAbc(std::string& log)
{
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

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_CREATE:
        g_edit = CreateWindowExW(0, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL,
                                 12, 12, 620, 260, h, (HMENU)1,
                                 (HINSTANCE)GetWindowLongPtrW(h, GWLP_HINSTANCE), NULL);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: return DefWindowProcW(h, msg, w, l);
    }
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    while (GetTickCount() < end) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(4);
    }
}
static void tap(WORD vk)
{
    INPUT in = {};
    in.type = INPUT_KEYBOARD; in.ki.wVk = vk;
    SendInput(1, &in, sizeof(in)); pump(28);
    in.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &in, sizeof(in)); pump(36);
}
static void type_ascii(const char* s)
{
    for (const char* p = s; *p; ++p) tap((WORD)std::toupper((unsigned char)*p));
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
    SetFocus(g_edit); pump(150);
}
static int posIn(const std::vector<abc::Candidate>& c, const std::string& t)
{
    for (int i = 0; i < (int)c.size(); ++i) if (c[i].text == t) return i;
    return -1;
}

// 选第 pos 个候选（0基）：翻页到含它页，再按页内序号
static void pickPos(abc::Engine& e, const std::string& code, const std::string& target, int pageSize, std::string& log)
{
    auto cands = e.convert(code);
    int pos = posIn(cands, target);
    if (pos < 0) { log += "[" + target + "?]"; return; }
    int page = pos / pageSize, inpage = pos % pageSize;
    for (int i = 0; i < page; ++i) tap(VK_OEM_PLUS);
    if (inpage == 0) tap((WORD)'1');
    else tap((WORD)('1' + inpage));
    log += target;
}

// 单字拼音表（整词不在候选时拆到单字用，符合爸爸「没有词的继续拆，直到单字」）
static const std::pair<const char*, const char*> kZi[] = {
    {"月","yue"},{"日","ri"},{"教","jiao"},{"育","yu"},{"部","bu"},
    {"召","zhao"},{"开","kai"},{"新","xin"},{"闻","wen"},{"发","fa"},
    {"布","bu"},{"会","hui"},{"宣","xuan"},{"我","wo"},{"国","guo"},
    {"中","zhong"},{"小","xiao"},{"学","xue"},{"幼","you"},{"儿","er"},
    {"园","yuan"},{"设","she"},{"置","zhi"},{"公","gong"},{"安","an"},
    {"机","ji"},{"关","guan"},{"护","hu"},{"岗","gang"},{"意","yi"},
    {"味","wei"},{"着","zhe"},{"生","sheng"},{"上","shang"},{"下","xia"},
    {"要","yao"},{"求","qiu"},{"达","da"},{"到","dao"},{"警","jing"},
    {"察","cha"},{"车","che"},{"灯","deng"},{"未","wei"},{"来","lai"},
    {"家","jia"},{"长","zhang"},{"无","wu"},{"需","xu"},{"担","dan"},
    {"心","xin"},{"值","zhi"},{"班","ban"},{"占","zhan"},{"用","yong"},
    {"工","gong"},{"作","zuo"},{"活","huo"},{"时","shi"},{"间","jian"},
};

// 逐字拆到单字：每个字用全拼出候选再选单字
static void splitChars(abc::Engine& e, const std::string& text, int pageSize, std::string& log)
{
    for (size_t i = 0; i < text.size(); ) {
        std::string zi = text.substr(i, 3);   // 常用汉字 UTF-8 3字节
        i += 3;
        std::string zp;
        for (const auto& z : kZi) if (zi == z.first) { zp = z.second; break; }
        if (zp.empty()) { log += "?"; continue; }
        type_ascii(zp.c_str());
        tap(VK_SPACE); pump(60);
        pickPos(e, zp, zi, pageSize, log);
    }
}

// 注入一段：数字直输 / 中文标点 / 词（选候选或拆单字）
static void injectWord(abc::Engine& e, const std::string& code, const std::string& text,
                       bool whole, const std::vector<std::pair<std::string,std::string>>& zi,
                       int pageSize, std::string& log)
{
    if (whole) {
        type_ascii(code.c_str());
        // 空格出候选再选？智能ABC：编码后空格=出候选/选首选。这里直接选目标位置。
        // 需先空格让候选出现。编码态按数字=笔形码，所以必须先空格/确认出候选。
        tap(VK_SPACE); pump(60);
        // 整词在候选里 -> 直接选；不在 -> 取消候选态，拆到单字（爸爸规则）
        auto cands = e.convert(code);
        if (posIn(cands, text) >= 0) {
            pickPos(e, code, text, pageSize, log);
        } else {
            tap(VK_ESCAPE); pump(60);
            log += "(";
            splitChars(e, text, pageSize, log);
            log += ")";
        }
    } else {
        // 拆单字
        log += "(";
        for (size_t i = 0; i < zi.size(); ++i) {
            if (i) { /* 空格确认上一字已上屏 */ }
            type_ascii(zi[i].second.c_str());
            tap(VK_SPACE); pump(60);
            pickPos(e, zi[i].second, zi[i].first, pageSize, log);
        }
        log += ")";
    }
}

int main()
{
    std::ofstream out("news_ime_test_result.txt", std::ios::binary | std::ios::trunc);
    out << "START\n";

    abc::Engine e;
    std::string err;
    if (!e.load(g_dataDir, &err)) { out << "ENGINE_LOAD_FAIL: " << err << "\n"; return 1; }
    out << "ENGINE_LOADED dir=" << g_dataDir << "\n";
    // 镜像 IME 的引擎状态：同一 user.tsv 导入 + 相同词频衰减，使宿主预判候选顺序与真机 IME 完全一致。
    // （IME 在 EnsureEngineStatic 里 setUserStore+importUser+decayFreq；宿主不镜像则 freq_/recent_ 不同，候选顺序分叉）
    {
        char abuf[MAX_PATH * 2] = {};
        DWORD an = GetEnvironmentVariableA("APPDATA", abuf, (DWORD)sizeof(abuf));
        if (an > 0 && an < sizeof(abuf)) {
            std::string store = std::string(abuf) + "\\AbcIme\\user.tsv";
            e.setUserStore(store);
            bool imp = e.importUser(store);
            e.decayFreq(0.9, 200);
            out << "MIRROR_USER store=" << store << " imported=" << (imp ? "ok" : "empty/fail") << "\n";
        } else {
            out << "MIRROR_USER APPDATA_UNAVAILABLE\n";
        }
    }

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"NewsImeHost";
    RegisterClassW(&wc);
    g_main = CreateWindowExW(0, wc.lpszClassName, L"News IME test", WS_OVERLAPPEDWINDOW,
                             60, 60, 660, 340, NULL, NULL, wc.hInstance, NULL);
    ShowWindow(g_main, SW_SHOWNORMAL); UpdateWindow(g_main);
    SetForegroundWindow(g_main); SetFocus(g_edit); pump(400);
    out << "WINDOW_READY\n";

    std::string actlog;
    bool ok = ActivateSmartAbc(actlog);
    out << "IME_SELECTED=" << (ok ? "SmartABC" : "FAILED") << "\n";
    pump(500); SetFocus(g_edit);

    // 词条表：期望词 + 全拼/简拼/混拼 + 是否整词 + 拆单字拼音
    struct Seg {
        const char* text; const char* full; const char* jian; const char* mix; bool whole;
        std::vector<std::pair<std::string,std::string>> zi;
    };
    std::vector<Seg> segs;
    auto add = [&](const char* t, const char* f, const char* j, const char* m, bool whole,
                   std::vector<std::pair<std::string,std::string>> z = {}) {
        segs.push_back({t,f,j,m,whole,z});
    };
    add("教育部","jiaoyubu","jyb","jiaoyb",true);
    add("召开","zhaokai","zk","zhaok",true);
    add("新闻发布会","xinwenfabuhui","xwfbh","xinwenfbh",false,{{"新","xin"},{"闻","wen"},{"发","fa"},{"布","bu"},{"会","hui"}});
    add("宣布","xuanbu","xb","xuanb",true);
    add("我国","woguo","wg","wog",true);
    add("中小学","zhongxiaoxue","zxx","zhongxx",true);
    add("幼儿园","youeryuan","yey","youry",true);
    add("设置","shezhi","sz","shez",true);
    add("公安机关","gonganjiguan","gajg","gongajg",false,{{"公","gong"},{"安","an"},{"机","ji"},{"关","guan"}});
    add("护学岗","huxuegang","hxg","huxueg",false,{{"护","hu"},{"学","xue"},{"岗","gang"}});
    add("意味着","yiweizhe","ywz","yiwez",true);
    add("学生","xuesheng","xs","xues",true);
    add("上下学","shangxiaxue","sxx","shangxx",false,{{"上","shang"},{"下","xia"},{"学","xue"}});
    add("要求","yaoqiu","yq","yaoq",true);
    add("达到","dadao","dd","dad",true);
    add("警察","jingcha","jc","jingc",true);
    add("警车","jingche","jc","jingc",true);
    add("警灯","jingdeng","jd","jingd",false,{{"警","jing"},{"灯","deng"}});
    add("未来","weilai","wl","weil",true);
    add("家长","jiazhang","jz","jiaz",false,{{"家","jia"},{"长","zhang"}});
    add("无需","wuxu","wx","wux",true);
    add("担心","danxin","dx","danx",true);
    add("值班","zhiban","zb","zhib",true);
    add("护学","huxue","hx","hux",false,{{"护","hu"},{"学","xue"}});
    add("占用","zhanyong","zy","zhany",true);
    add("工作","gongzuo","gz","gongz",true);
    add("生活","shenghuo","sh","shengh",true);
    add("时间","shijian","sj","shij",true);

    struct Method { const char* name; const char* Seg::*field; };
    const Method methods[] = {{"全拼", &Seg::full}, {"简拼", &Seg::jian}, {"混拼", &Seg::mix}};
    const int pageSize = 9;

    for (const auto& m : methods) {
        clear_edit();
        std::string got, seqlog;
        out << "CASE " << m.name << " begin\n";

        // 段首：12月4日，  —— 数字直输 + 单字 + 中文标点
        // 数字 12（中文态纯数字直输）
        type_ascii("12"); tap(VK_SPACE); pump(60); seqlog += "12";
        // 月（单字）
        type_ascii("yue"); tap(VK_SPACE); pump(60);
        pickPos(e,"yue","月",pageSize,seqlog);
        // 数字 4
        type_ascii("4"); tap(VK_SPACE); pump(60); seqlog += "4";
        // 日（单字）
        type_ascii("ri"); tap(VK_SPACE); pump(60);
        pickPos(e,"ri","日",pageSize,seqlog);
        // ，中文标点（中文态无编码时逗号直出全角，）
        tap(VK_OEM_COMMA); pump(60); seqlog += "，";

        // 正文词
        for (const auto& s : segs) {
            injectWord(e, s.*(m.field), s.text, s.whole, s.zi, pageSize, seqlog);
        }
        // 结尾句号
        tap(VK_OEM_PERIOD); pump(60); seqlog += "。";

        std::string g = utf8(read_edit());
        out << "  got=[" << g << "]\n";
        out << "  seq=[" << seqlog << "]\n";
        out << m.name << " => [" << g << "]\n";
    }

    out << "DONE\n";
    out.flush();
    return 0;
}
