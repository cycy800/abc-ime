#pragma once
// abc_settings.h — 输入法设置：QQ 输入法风格设置窗口 + settings.ini 持久化。
// 状态条右键 -> 「设置属性...」打开；改动即时生效并落盘，其他进程在拿到
// 键盘焦点时通过 ini 修改时间检测自动重载。
#include <string>
#include <vector>

struct AbcSettings {
    // ---- 常用 ----
    bool spaceConvert   = true;    // 空格转换；关 = 快速模式（随敲随出候选）
    bool shuangpin      = false;   // 全拼 / 双打（初始状态，状态条仍可临时切换）
    int  pageSize       = 9;       // 每页候选词数：4 / 6 / 9
    bool startChinese   = true;    // 初始 中 / 英
    bool startFull      = false;   // 初始 全 / 半角（默认半角）
    bool startCnPunct   = true;    // 初始 中文 / 英文标点
    // ---- 按键 ----
    int  cnToggleKey    = 0;       // 中英切换键：0=Shift 1=Ctrl
    bool commitOnToggle = true;    // 切换中英时把已输入内容上屏
    bool pageMinus      = true;    // - / = 翻页
    bool pageComma      = true;    // , / . 翻页
    bool pageBracket    = true;    // [ / ] 翻页
    int  numpadMode     = 0;       // 小键盘：0=数字输入（可作笔形码） 1=仅选字
    bool ctrlNumCustom  = true;    // Ctrl+数字：上屏并记忆为自定义词
    bool letterSelect   = false;   // 字母选字：候选出现后 a-i 选 1-9（QQ 拼音 ABC 功能）
    // ---- 外观 ----
    int  candFont       = 1;       // 候选字号：0=小 1=中 2=大
    std::wstring skin   = L"QQ拼音"; // 皮肤：skins 目录下的 ini 文件名（不含扩展名）；空 = 内置默认
    bool candFollow     = true;    // 候选窗跟随光标（关 = 显示在状态条下方）
    bool showFullSeg    = true;    // 状态栏显示：全/半角段
    bool showPunctSeg   = true;    // 状态栏显示：标点段
    bool showSpSeg      = true;    // 状态栏显示：标准/双打段
    // ---- 词库 ----
    bool smartFreq      = true;    // 智能调频（按使用频率自动调整候选顺序）
    // Tier0 热频词加载档位（照老方案，2026-12-10）：words/sentences 第 2 列词频 w>=阈值
    // 的词条在 load 内同步建小 index_（热档），冷词由后台线程分块补全。默认 5000/5000
    // = A 档推荐（12,676 条 → ~115K key，首键 ~67ms）。settings.ini 可覆盖（紧档 5000/8000、
    // 宽档 3000/8000），不硬编码进业务逻辑；改动需重启生效（加载档位是启动期决定）。
    int  hotWordMin    = 5000;     // 词（words.tsv）词频下限，w>=此值进热档
    int  hotSentMin    = 5000;     // 句（sentences.tsv）词频下限，w>=此值进热档
    // ---- 高级 ----
    bool vMode          = true;    // v 模式（v 开头快速输入符号）
    bool iMode          = true;    // i 模式（中文数字）
    bool yinXing        = true;    // 音形输入（拼音后可加 1-8 笔形码）
    bool pureStroke     = false;   // 纯笔形模式（默认关）：打开后主行数字 1-8 直接作笔形码检索；
                                   // 关闭时规则③不变——全数字＝原样数字输入，不进编码
    // 改动1（2026-12-09）：默认 false。DllMain 内已无文件 I/O，只有致命诊断
    // （ImeLogAlways）在 debugLog=false 时仍落盘。设置窗口「输出诊断日志」开关保留，
    // 爸爸排查问题时可手动打开；install.bat 部署时把 settings.ini 的 debugLog 归 0。
    bool debugLog       = false;   // 诊断日志 %TEMP%\AbcIme\ime.log
};

extern AbcSettings g_set;

// ---------------------------------------------------------------------------
// 皮肤：程序目录下 skins\*.ini，启动时自动扫描成列表，设置窗口「外观」页可选。
// 一个 ini 描述三窗（状态条 / 编码窗 / 候选窗）的全部配色、圆角与字体，
// 因此换肤不需要改代码，放一个 ini 进去即可。
// ---------------------------------------------------------------------------
struct AbcSkin {
    std::wstring file = L"";                    // ini 文件名（不含目录与扩展名）
    std::wstring name = L"默认";                 // 显示名
    std::wstring font = L"Microsoft YaHei UI";   // 字体
    unsigned long bg       = 0x00FFFFFF;        // COLORREF(0x00BBGGRR)：卡片背景（渐变顶部）
    unsigned long bg2      = 0x00FFFFFF;        // 渐变底部；与 bg 相同 = 纯色
    unsigned long border   = 0x00D2D2D2;        // RGB(D2,D2,D2)
    unsigned long text     = 0x00222222;        // RGB(22,22,22)
    unsigned long index    = 0x009C9C9C;        // 候选序号 / 页码
    unsigned long selbg    = 0x00FFEBDD;        // 选中项底色 RGB(DD,EB,FF)
    unsigned long seltext  = 0x00D0590F;        // 选中项文字 / 已转换汉字 RGB(0F,59,D0)
    unsigned long accent   = 0x00F0782D;        // 强调色（中/英徽标）
    unsigned long muted    = 0x00777777;        // 状态栏次要文字
    unsigned long off      = 0x00D8D8D8;        // 禁用（翻页箭头到底）
    unsigned long sep      = 0x00E2E2E2;        // 状态栏分段竖线
    unsigned long badgeText= 0x00FFFFFF;        // 徽标文字
    unsigned long acttext  = 0;                // 编码窗「当前活动编码段」色（0 = 由 text+accent 派生）
    int radius             = 10;                 // 圆角基准
};

extern AbcSkin g_skin;                           // 当前生效皮肤（供 abc_tip.cpp 绘制）

std::wstring AbcSkinsDir();                      // <程序目录>\skins（必要时创建）
void AbcScanSkins(std::vector<AbcSkin>& out);    // 扫描目录，按显示名排序
bool AbcLoadSkinFile(const std::wstring& file, AbcSkin& out);  // 读单个 ini
void AbcReloadSkin();                            // 按 g_set.skin 刷新 g_skin（缺省回落内置默认）

// ini 读写与生效（AbcApplyToUi 实现于 abc_tip.cpp，操作 g_ui / 字体）
void  AbcLoadSettings();                 // 读 settings.ini（缺省值兜底）
// W14：返回 false = 目录/文件写入失败（只读 APPDATA、磁盘满等），
// 设置窗口据此在标题上标记「未保存」，不再静默丢失用户改动。
bool  AbcSaveSettings();                 // 写 settings.ini（整节合并写）
void  AbcCheckSettingsChanged();         // ini 被其它进程改过则重载并生效
void  AbcApplyToUi();                    // 设置 -> 运行中的 UI 状态（初始态/字体/状态栏）

// 设置窗口
void  AbcOpenSettingsWindow();           // 打开设置窗口（已开则前置）
bool  AbcSettingsWindowOpen();

// 引擎侧服务（实现于 abc_tip.cpp，操作 g.engine；供设置窗口调用）
bool        AbcEngineEnsure();           // 确保词库已加载
int         AbcLexCount();               // 内置词条数
int         AbcCustomCount();            // 自造词条数
int         AbcFreqCount();              // 词频记录条数
bool        AbcImportUserFile(const std::string& pathUtf8);   // 导入用户词库（合并）
bool        AbcExportUserFile(const std::string& pathUtf8);   // 导出用户词库
bool        AbcClearUserData();          // 清空用户词库（词频 + 自造词）
bool        AbcResetFreq();              // 恢复词频默认
