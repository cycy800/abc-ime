#pragma once
// abc_tip.h — x64 智能 ABC 风格输入法：TSF 文字服务 COM 层 + 三个自绘窗口
// 依赖 Win32 / TSF / abc_core.h / abc_settings.h。引擎层保持纯 ISO C++17，
// 但 abc_core.{h,cpp} 已按审查结论多轮修改（排序收敛、热路径 DP、最长匹配等），
// 不再是"只读不改"的基线。
//
// 仅实现标准 ITfTextInputProcessor 键盘 TIP；自绘 GDI 状态条/编码窗/候选窗，
// 不实现 UIElement 契约，也不注册任何 TIPCAP_UIELEMENT* 类别。

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WINVER
#define WINVER 0x0601
#endif

#include <windows.h>
#include <objbase.h>
#include <msctf.h>

#include <string>
#include <vector>
#include <functional>

#include "abc_core.h"

// 设置线程 -> UI 线程：把「应用设置」投递到拥有自绘窗口的线程执行
#define WM_ABC_APPLY_UI (WM_APP + 0x2A)

// ---------------------------------------------------------------------------
// 本 DLL 自身的 GUID（头文件只声明，定义集中在 abc_tip.cpp 唯一一个编译单元）
// 所有 TSF 接口 IID / 类别 GUID 均直接取自 MinGW msctf.h 与 libuuid.a，
// 不自编、不补齐：IID 由系统 QueryInterface 使用，类别只声明键盘 TIP。
// ---------------------------------------------------------------------------
EXTERN_C const CLSID CLSID_AbcIme;
EXTERN_C const GUID  GUID_AbcProfile;

class CTextService;   // 候选窗归属校验（W8）：记录当前候选由哪个 TIP 实例产生

// ---------------------------------------------------------------------------
// 全局状态
// ---------------------------------------------------------------------------
struct GlobalState {
    HMODULE             module          = nullptr;   // 本 DLL 模块句柄
    std::wstring        dllPath;                     // 本 DLL 完整路径（Wide）
    LONG                refCount        = 0;         // 活跃 COM 对象数
    LONG                serverLocks     = 0;         // IClassFactory::LockServer
    abc::Engine         engine;
    bool                engineLoaded    = false;
    CRITICAL_SECTION    cs;                          // 保护 UI 状态 / 引擎
    bool                csInit          = false;
};
extern GlobalState g;

// ---------------------------------------------------------------------------
// UI 状态（三个无焦点窗口共用）
// ---------------------------------------------------------------------------
struct UiState {
    HWND    hwndStatus   = nullptr;
    HWND    hwndCode     = nullptr;
    HWND    hwndCand     = nullptr;
    HFONT   font         = nullptr;         // 状态条字体
    HFONT   fontCand     = nullptr;         // 候选字体（微软雅黑）
    HFONT   fontSmall    = nullptr;         // 序号 / 页码小字
    bool    classRegistered = false;

    std::wstring statusText;                  // 中|全角|中文标点|标准（用 | 分隔）
    std::wstring codeText;                    // 当前编码行（三段拼接，供宽度测量）
    std::wstring codeConv;                    // 已锁定段文本（黑色）
    std::wstring codePendWord;                // 待选段首选词（蓝色高亮）
    std::wstring codePending;                 // 剩余编码字母（黑色）
    std::vector<std::wstring> candTexts;      // 当前页候选文本（不含序号）
    int     candSel      = 0;                 // 当前页选中项
    int     candPageNo   = 1;
    int     candPages    = 1;
    RECT    caret        = { 0, 0, 0, 0 };   // 光标矩形（屏幕坐标）
    bool    hasCaret     = false;

    bool    chinese      = true;              // 中 / 英
    bool    fullWidth    = true;              // 全 / 半角（中文默认全角，符合智能 ABC 习惯）
    bool    chinesePunct = true;              // 中文 / 英文标点
    bool    shuangpin    = false;             // 标准 / 双打

    // 候选窗点击命中区（与绘制时的 item 矩形一致，索引对应当前页候选）
    std::vector<RECT> candItems;
    CTextService* candOwner = nullptr;        // 当前候选由哪个 TIP 实例产生（W8）

    // 候选窗鼠标翻页：左右箭头命中区与页码文本区
    RECT    candPrev    = { 0, 0, 0, 0 };     // ‹ 上一页
    RECT    candNext    = { 0, 0, 0, 0 };     // › 下一页
    RECT    candPageBox = { 0, 0, 0, 0 };     // 1/3 页码
    int     candHover   = -1;                 // 悬停箭头：-1 无 / 0 上页 / 1 下页
    int     candHoverRow = -1;                // 悬停候选行（清风 UI 借鉴：鼠标反馈）

    // 清风 caret-position-host-compat-notes 借鉴：定位滞回。
    // 候选刷新时宿主回报的光标可能微抖（组合串变化/文档重排），<4px 一律沿用
    // 上次认可锚点，避免候选窗随每次重绘跳动；真正移动光标才更新。
    POINT   placedCaret     = { 0, 0 };
    bool    hasPlacedCaret  = false;
    int     lastCandW       = 0;              // 候选窗宽度下限（本次显示期间只增不减）
    int     candFullRows    = 0;              // 满页行数（= pageSize，4/6/9）：候选窗高度按满页固定（D-20261213-02）

    // 状态条各分段命中区：kinds 对应 0=中/英 徽标，1=全角/半角，2=标点，3=方案
    std::vector<RECT> statusItems;
    std::vector<int>  statusKinds;            // 与 statusItems 段位一一对应
    void (*statusClick)(int) = nullptr;       // 状态条点选回调（参数为 kind）

    // ---- 状态条独立定位（不跟随光标）：锚点为右下角，默认屏幕右下角 ----
    POINT   statusAnchor    = { 0, 0 };       // 状态条右下角（屏幕坐标）
    bool    statusAnchorSet = false;          // 是否已初始化/读取持久化位置
    bool    statusCollapsed = false;          // 收起为图标
    bool    statusHover     = false;          // 图标悬停临时展开
    bool    statusDragging  = false;          // 正在拖动
    bool    dragMoved       = false;          // 本次按下是否已判定为拖动
    POINT   dragStart       = { 0, 0 };       // 拖动起点（屏幕坐标）
    POINT   dragOrigin      = { 0, 0 };       // 拖动开始时窗口左上角
    RECT    statusCollapse  = { 0, 0, 0, 0 }; // 收起按钮命中区
};

// 候选窗被点选时回调的索引（-1 表示无效）。由当前活动的 TIP 实例实现。
// W12：已删除 candClick/candPage 死回调字段与注册函数，鼠标点选/翻页只走
// g_activeTip->ClickCandidate / ClickCandPage 单一路径（W8 归属校验也在此）。
extern UiState g_ui;

// ---------------------------------------------------------------------------
// 工具函数
// ---------------------------------------------------------------------------
std::wstring  Utf8ToWide(const std::string& s);
std::string   WideToUtf8(const std::wstring& s);
std::wstring  GuidToWide(REFGUID guid);
std::wstring  DllDirWide();                       // 本 DLL 所在目录（末尾不带 \）
void          DllAddRef();
void          DllRelease();
// W3：选项口径单一来源（双拼 / 纯笔形 / 以词定字），
// 编码窗 activeSegLen 与候选生成共用，避免分段高亮与候选消费长度不一致。
abc::Options  AbcBuildOptions(bool takeFirst = false, bool takeLast = false);

// 窗口
bool   UiCreateWindows(HINSTANCE hinst);
void   UiDestroyWindows();
void   UiSetStatus();                              // 依据 g_ui 开关重组状态条文本
void   UiSetCode(const std::string& codeUtf8);     // 更新编码窗（纯字母态）
// 编码窗三段：已锁定段（黑）+ 待选段首选词（蓝高亮）+ 剩余编码（黑）。
void   UiSetCode3(const std::string& convUtf8, const std::string& pendWordUtf8,
                  const std::string& pendingUtf8);
// 两段版（无待选词预览）：已转换文本 + 剩余字母。
void   UiSetCodeEx(const std::string& convUtf8, const std::string& pendingUtf8);
void   UiSetCandidates(const std::vector<std::wstring>& texts, int sel,
                       int pageNo, int pages);
void   UiShow(bool status, bool code, bool cand);
void   UiReposition();                             // 按 GetTextExt 光标摆放
void   UiUpdateCaretFromContext(ITfContext* pic, TfEditCookie ec);
// 设置线程只投递，不直接改 UI 线程的字体/窗口（避免跨线程 GDI 竞争）
void   AbcRequestApplyToUi();

// ---------------------------------------------------------------------------
// IClassFactory
// ---------------------------------------------------------------------------
class CTextService;   // 前置声明，供 CEditSession 持有指针

class CClassFactory : public IClassFactory
{
public:
    explicit CClassFactory(REFCLSID clsid);
    virtual ~CClassFactory() {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP CreateInstance(IUnknown* punkOuter, REFIID riid, void** ppv) override;
    STDMETHODIMP LockServer(BOOL fLock) override;

private:
    LONG    m_ref;
    CLSID   m_clsid;
};

// ---------------------------------------------------------------------------
// 编辑会话（同步写会话，承载上屏 / composition 文本更新）
// ---------------------------------------------------------------------------
enum class EditOp {
    InsertText,        // ITfInsertAtSelection::InsertTextAtSelection
    StartComposition,  // 建立 composition
    SetCompositionText,// 更新 composition 文本
    CommitComposition, // 写入最终文本并 EndComposition
    CancelComposition  // 清空文本并 EndComposition
};

class CEditSession : public ITfEditSession
{
public:
    // pic / comp 均由会话持有独立引用（AddRef）：异步会话真正执行时，
    // 焦点可能已经漂移、成员指针也可能已被调用方清空，只有自带引用才能保证
    // 「请求时针对的那个上下文 + 那个 composition」一定是同一个。
    CEditSession(CTextService* owner, EditOp op, std::wstring text,
                 ITfContext* pic, ITfComposition* comp);
    virtual ~CEditSession();
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP DoEditSession(TfEditCookie ec) override;
    // 异步会话：同步请求被拒（Word/WPS 文档锁下常见）时，会话对象必须
    // 活到 DoEditSession 执行完，由它自己减引用，否则上屏静默失败。
    void SetSelfRelease(bool v) { m_selfRelease = v; }
    // 清风 TSF 判据借鉴（docs/architecture/tsf-commit-edit-session-notes.md）：
    // 「会话是否真的跑过」与「是否写成功」是两件事——宿主可能返回失败 hr 但
    // 会话实际已执行并写入（Word/WPS 锁下常见）。同步路径据此避免误判重投。
    bool WasExecuted()   const { return m_executed; }
    bool WasSuccessful() const { return m_success; }

private:
    LONG            m_ref;
    CTextService*   m_owner;
    EditOp          m_op;
    std::wstring    m_text;
    ITfContext*     m_pic;      // 发起请求时的上下文（持有引用）
    ITfComposition* m_comp;     // 发起请求时的 composition（持有引用，可为空）
    bool            m_selfRelease = false;
    bool            m_executed = false;
    bool            m_success  = false;
};

// ---------------------------------------------------------------------------
// 文字服务对象
// ---------------------------------------------------------------------------
class CTextService : public ITfTextInputProcessor,
                     public ITfKeyEventSink,
                     public ITfCompositionSink,
                     public ITfThreadMgrEventSink
{
public:
    CTextService();
    virtual ~CTextService();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessor（Activate 内完成全部初始化）
    STDMETHODIMP Activate(ITfThreadMgr* ptim, TfClientId tid) override;
    STDMETHODIMP Deactivate() override;

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL fForeground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) override;

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition) override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* pdimPrevFocus) override;
    STDMETHODIMP OnPushContext(ITfContext* pic) override;
    STDMETHODIMP OnPopContext(ITfContext* pic) override;

    // 编辑会话回调（由 CEditSession::DoEditSession 调用）
    // comp 由会话传入，不读成员变量 —— 异步执行时成员可能已被清空。
    HRESULT DoInsertText(TfEditCookie ec, ITfContext* pic, const std::wstring& text);
    HRESULT DoStartComposition(TfEditCookie ec, ITfContext* pic, const std::wstring& text);
    HRESULT DoSetCompositionText(TfEditCookie ec, ITfContext* pic,
                                 const std::wstring& text, ITfComposition* comp);
    HRESULT DoCommitComposition(TfEditCookie ec, ITfContext* pic,
                                const std::wstring& text, ITfComposition* comp);
    HRESULT DoCancelComposition(TfEditCookie ec, ITfContext* pic, ITfComposition* comp);

    // 供按键状态机使用
    ITfContext* CurrentContext();
    void SetCaretRect(const RECT& rc);
    void ClickCandidate(int index);          // 候选窗鼠标点选上屏
    void ClickCandPage(int delta);           // 候选窗鼠标翻页（-1 上一页 / +1 下一页）
    void ClickStatusItem(int index);         // 状态条点击：中英 / 全半角 / 标点 / 方案

private:
    LONG                m_ref;
    ITfThreadMgr*       m_threadMgr     = nullptr;
    TfClientId          m_clientId      = 0;
    ITfKeystrokeMgr*    m_keystrokeMgr  = nullptr;
    ITfSource*          m_srcThreadMgr  = nullptr;
    DWORD               m_threadMgrCookie = 0;
    ITfComposition*     m_composition   = nullptr;
    // composition 生命周期（M2：原 int 魔数改为强类型枚举）。
    // 异步场景下 m_composition 要等会话执行完才有效，不能拿它判断「要不要重新 Start」，
    // 否则每敲一个字母都会重复 StartComposition 而失败。
    enum class CompState { None = 0, Pending = 1, Active = 2 };
    CompState           m_compState   = CompState::None;
    // 应用能力标志：不支持 composition 时退化为纯插入。与生命周期无关，保持独立。
    bool                m_compFallback = false;
    // 余码续转保护（2026-12-07）：CommitByIndex 余码分支先把「CommitComposition（上屏已选
    // 汉字）」与「StartComposition（余码 m_code）」排队进异步会话队列；旧 composition 的
    // EndComposition 会同步触发 OnCompositionTerminated，若无条件清空 m_code/m_cands/
    // m_candShown，刚设好的余码态就被冲掉，下一次选字键落到「纯数字直输」出全角数字。
    // 置位后 OnCompositionTerminated 只清 composition 位、保留余码内存态并复位本标志；
    // 真·外部终止（宿主切走 / 系统回收）才走原全清路径。
    // M2：重命名为 keepOnTerminate，明确它只控制「终止回调是否保留输入态」。
    bool                m_keepOnTerminate = false;

    // 输入状态机（均在 TSF 单线程 apartment 内访问）
    std::string         m_code;             // UTF-8 编码行（转换态下 = 已转换部分对应的编码）
    std::vector<abc::Candidate> m_cands;   // 当前 convert 结果（转换态下 = convert(m_code)）
    // D-20261214-01：产生本批候选时的 TSF context（AddRef 持有）。
    // 键盘选字用回调 pic；鼠标点选候选窗无回调 pic，复用这份记录保证写回
    // 产生候选的文档，而非 CurrentContext() 在点击瞬间现取的焦点。
    ITfContext*         m_candPic   = nullptr;
    int                 m_page      = 0;    // 当前候选页
    bool                m_candShown = false;
    bool                m_takeFirst = false;
    bool                m_takeLast  = false;
    // 段链（延迟整体上屏）：每个已选定段记录文本与其消费的编码，
    // 保证「最左已锁定词组」可回溯选词/按回退调整，且完整编码不丢字符：
    //   m_segs[0].code + m_segs[1].code + ... + m_code == 原始输入编码串。
    struct ConvertedSeg {
        std::wstring text;   // 已锁定文本
        std::string  code;   // 该段消费的编码（原始输入子串）
    };
    std::vector<ConvertedSeg> m_segs;    // 已锁定段（黑色显示，不再随匹配变化）
    std::wstring        m_pendText;      // 待选段首选词（蓝色高亮显示）
    size_t              m_pendLen = 0;   // 待选段窗口长度（m_code 前缀，音节边界）
    size_t              m_matchLen = 0;  // m_code 当前命中的最长前缀长度（0=无解）
    // 输入状态机（S3 整串选字：编码态 -> 空格出整串候选 -> 数字 N 整串上屏回空态）。
    // 不再有 逐段重选 / 残码继续 / 纯字母态 / 4 态表 等中间态。
    bool                m_shiftDown = false;
    bool                m_shiftUsed = false;
    bool                m_ctrlDown  = false;   // Ctrl 单按切换（设置可选）
    bool                m_ctrlUsed  = false;
    int                 m_commitCount = 0;   // 上屏次数，用于词频防抖落盘
    bool                m_eaten[256] = {};   // 记录已吞掉的 keydown，keyup 时一并吞掉

    bool   InitTsf();
    void   UninitTsf();
    bool   EnsureEngine();
    abc::Options BuildOptions() const;
    // 自动成词/延迟整体上屏只用于全拼、混拼、简拼；双拼、纯笔形、v/i/u 等
    // 特殊输入与以词定字维持原有「选字即上屏」语义。
    bool LegacyCommitMode() const;
    bool   IsNumModeCode() const;      // 编码是否处于 i / I 中文数字模式
    void   DoConvert(ITfContext* pic = nullptr);       // 空格：对 m_code 出整串候选
    void   RefreshCandidatePage();
    void   RememberCandContext(ITfContext* pic);       // 记录产生候选时的 context（AddRef）
    void   ResetConvertState();                        // 清以词定字标记（S3 空壳）
    // pic 一律用 TSF 回调传入的那个 context（微软官方示例的做法）：
    // WPS 等应用在按键回调期间 GetFocus() 返回的未必是可写的那个上下文，
    // 用错了就会「按键被吞、文档什么都没写进去」。pic 为空时才回退 GetFocus。
    // 返回 false = 上屏请求未被宿主接受（正文一个字没写）。调用方据此保留
    // 编码与候选态，让用户可重试，而不是清态后丢字（S7 剩余）。
    bool   CommitText(const std::string& utf8, ITfContext* pic = nullptr);
    // 首选（空格键与数字 1 共用）：候选已出 = 上屏首选；未出但还在编码 = 出候选。
    void   ConfirmFirst(ITfContext* pic = nullptr);
    void   TakeCharFromCandidate(bool first, ITfContext* pic = nullptr);   // [ / ] 以词定字
    // rememberCustom（审查 5.6-1）：Ctrl+数字记忆自造词。默认 false，
    // 只在成功上屏点（CommitText 之后）才真正写盘。
    // pick（W10 以词定字统一上屏）：0 = 整条候选；+1 = 取候选首字；-1 = 取候选尾字。
    // 取字时整条编码作废（不走余码续输），余下的词频/自造词/UI 复位全走同一路径。
    // 延迟上屏语义：全拼族把候选锁定为「段」（文本 + 消费编码）追加进段链，
    // 余码继续最长匹配；真正的文档写入由 FlushConverted（空格/回车）完成。
    void   CommitByIndex(int index, ITfContext* pic = nullptr,
                         bool rememberCustom = false, int pick = 0);
    // 段链辅助（全拼族延迟上屏）：已锁定段文本拼接。
    std::wstring SegsText() const;
    // 对 m_code 重新做最长匹配，得到待选段窗口 m_pendLen / 首选词 m_pendText /
    // 段候选 m_cands，并刷新编码窗与候选窗。无解时待选段清空、候选关闭。
    void   SyncPendingSegment(ITfContext* pic);
    // 回退键（候选等待态）：待选段按音节边界回退一格，移出的字母留在 m_code
    // 余码中（天然合并），重新匹配并出候选；退到无候选则回到纯编码态。
    void   BacktrackSegment(ITfContext* pic);
    // 回退键（完成态）：把最后一段解锁回 m_code 并退一格，重新进入候选等待。
    void   UnlockLastSegment(ITfContext* pic);
    // 锁定待选段：把候选文本追加进段链、从 m_code 消费其编码，余码继续匹配。
    void   CommitPendingSegment(int index, ITfContext* pic, bool rememberCustom);
    // 编码窗三段刷新 + 组合区同步（延迟上屏链路唯一 UI 出口）。
    void   SyncDeferredUi(ITfContext* pic, bool showCand);
    // 延迟整体上屏：段链文本 + 剩余原码一次性写入正文并清空输入态。
    // 返回 false = 宿主拒绝写入（此时保留全部状态可重试）。
    bool   FlushConverted(ITfContext* pic = nullptr);
    // A2/M4：唯一「直接写入字面量」入口（标点 / 全角数字 / Caps 直输共用）。
    // 先结算延迟区，再写目标字符，保证顺序且不丢已锁定段。
    bool   CommitLiteral(const std::string& utf8, ITfContext* pic = nullptr);
    // M4：清空输入缓冲区（编码/候选/段链/页码/取字标记），不触碰组合区能力标志。
    void   ClearInputBuffers();
    // 审查 🔴2：词频记忆 + 防抖落盘只在「确实执行了上屏之后」发生一次。
    void   NoteCommit(const std::string& text);
    // 审查 5.6-1：把 addCustom + flushUser 收敛到成功上屏点。
    void   RememberCustom(const std::string& code, const std::string& text);
    void   CancelInput(ITfContext* pic = nullptr);
    void   AppendCode(char c, ITfContext* pic = nullptr);
    void   DeleteLastCode(ITfContext* pic = nullptr);
    // W4/W5：统一的输入态清理（切文档 / 失焦 / 卸载共用），
    // 释放组合区引用并清编码、候选、页码与以词定字标记。
    void   ResetInputState();
    void   StartOrUpdateComposition(const std::string& codeUtf8, ITfContext* pic = nullptr);
    // 返回 false = 请求未被接受；此时保留 m_compState 与 m_composition，
    // 便于调用方重试（清态后重试会退成重复插入或组合区残留）。
    bool   EndCompositionWith(const std::string& utf8, bool cancel, ITfContext* pic = nullptr);
    void   ToggleChinese(ITfContext* pic = nullptr);

    // 按键判定：testOnly=true 时只判断 pfEaten，不改状态
    BOOL   HandleKey(ITfContext* pic, WPARAM wParam, LPARAM lParam, bool keyDown,
                     bool testOnly, BOOL* pfEaten);
    // HandleKey 的纯提取式拆分（仅移动原代码块，行为不变）：
    // handleToggleKey：单按切换中/英的修饰键（Shift/Ctrl）处理。
    bool   handleToggleKey(ITfContext* pic, UINT vk, bool keyDown, bool testOnly, BOOL* pfEaten);
    // readKeyMods：读取 Ctrl/Alt 状态并计算 Caps 直输判定。
    void   readKeyMods(UINT vk, bool& ctrl, bool& alt, bool& capsDirect);
    // computeToggleAndPunct：判定全/半角、中英标点切换并生成待上屏标点。
    void   computeToggleAndPunct(UINT vk, bool ctrl, bool& toggleFullWidth,
                                 bool& togglePunct, std::wstring& punctOut);
    // computeWantKey：判定中文态下本次按键是否应被吞掉。
    bool   computeWantKey(UINT vk, bool ctrl, bool alt, bool capsDirect,
                          bool toggleFullWidth, bool togglePunct, const std::wstring& punctOut);
    // handleKeyDownActions：keyDown 且需要吞噬后的动作分派。
    void   handleKeyDownActions(ITfContext* pic, UINT vk, bool ctrl, bool capsDirect,
                                bool toggleFullWidth, bool togglePunct, const std::wstring& punctOut);
    // handleSwitchAndPunct：执行全/半角、中英标点切换与标点上屏。
    bool   handleSwitchAndPunct(ITfContext* pic, bool toggleFullWidth, bool togglePunct,
                                const std::wstring& punctOut);
    // handleCapsDirect：Caps Lock 直输（中文态）。
    bool   handleCapsDirect(ITfContext* pic, UINT vk, bool capsDirect);
    // handleLetterInput：字母输入路径（含 i/I 数字模式量词字母）。
    bool   handleLetterInput(ITfContext* pic, UINT vk);
    // handleNumModeDecimalInput：i/I 数字模式的小数点/负号/加号进编码。
    bool   handleNumModeDecimalInput(ITfContext* pic, UINT vk);
    // handleDigitInput：数字/小键盘路径（笔形码、全角数字、候选选字）。
    bool   handleDigitInput(ITfContext* pic, UINT vk, bool ctrl, bool digit, bool numpad);
    // handleNavOrEditKey：空格/回车/退格/ESC、翻页与以词定字。
    void   handleNavOrEditKey(ITfContext* pic, UINT vk);
    bool   RequestEdit(EditOp op, const std::wstring& text, ITfContext* pic = nullptr,
                       bool forceAsync = false);
};
