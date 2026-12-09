# 智能 ABC 输入法 v2 代码审查报告

- 审查日期：2026-12-07
- 审查对象：`智能ABC输入法-v2\`（根目录唯一源码树）
- 审查方式：四路并行专家审查（引擎层 / TSF 与上屏 / 设置与脚本冗余 / 原版功能对照），关键严重项逐条回读源码复核
- 执行技能：`code-reviewer`、`cpp-pro`、`production-code-audit`、`代码清理`

---

## 0. 审查范围与环境

### 0.1 审查文件

| 文件 | 大小 | 说明 |
|---|---|---|
| `abc_core.cpp` / `abc_core.h` | 99,289 / 13,006 B | 引擎：词库、编码、候选、用户词库 |
| `abc_tip.cpp` / `abc_tip.h` | 118,310 / 18,624 B | TSF 文字服务、按键状态机、三窗口 |
| `abc_settings.cpp` / `abc_settings.h` | 36,599 / 6,247 B | ini 持久化、皮肤、设置窗口 |
| `abc_eat.h` | 1,830 B | 吞噬键定义 |
| `build_*.bat`、`installer.nsi`、`install.bat`、`uninstall*.bat`、`Makefile.ime`、`*.reg` | — | 构建与部署 |
| `tools\*.cpp`（约 25 个） | — | 验证/诊断/真机注入工具 |

### 0.2 环境限制（重要）

审查期间发现**编译工具链已丢失**：

- `%LOCALAPPDATA%\abc-build\mgw` → 指向 `...\智能ABC输入法\mingw64`，目标不存在；
- `mgw32` → `...\mingw32\mingw32`，目标不存在；
- `build_ime.bat` 写死的 `<PORTABLE_ROOT>\...\mingw64` 不存在；
- 全机无 `g++` / `clang++` / `cl`。

**后果**：本轮无法做编译期告警复核，也无法重建 DLL 验证修复。所有结论均为源码级人工审查。恢复建议见第 8 章批次 0。

### 0.3 前置清理（已执行）

按《智能abc需要首先剔除的文件.txt》删除 29 个文件：

| 类别 | 内容 | 结果 |
|---|---|---|
| A 类 | `src\` 旧快照 8 个 | 已删；其中 4 个与根目录不同，已备份 |
| B 类 | `deploy10\` 副本 13 个 | 已删；15 个副本 MD5 与根目录完全一致（已校验） |
| C 类 | 运行日志/残留 8 个 | 已删 |
| D 类 | `evidence\` 3 个 | 保留 |

备份位置：`%TEMP%\abc_v2_backup`（含 `src\` 5 个差异源文件与 `install_deploy10.bat`）。

---

## 1. 结论摘要

| 级别 | 数量 | 主要分布 |
|---|---|---|
| 严重（P0） | 12 | 设置窗口 4、上屏/会话生命周期 5、日志 1、引擎 1、工程 1 |
| 警告（P1） | 33 | TSF 12、设置 8、引擎 8、脚本/工具 5 |
| 建议（P2/P3） | 15 | 性能 6、可维护性 5、架构/工程 4 |

**总体判断**：

1. **引擎算法层质量最高**：全拼/简拼/混拼/音形/双拼/笔形匹配、回溯与边界守卫、候选去重、数值与符号表均未发现越界或除零；问题集中在性能与少量语义细节。
2. **设置窗口事实上不可用**：控件建在页容器上，`WM_COMMAND` 只到页窗口过程即终止，主窗口的 `ApplyAll`/`AbcSaveSettings` 永不触发；即使触发，跨页取值还会把其它页选项清零。这是本轮最严重的问题。
3. **上屏主链正确、失败路径不闭环**：正常路径（文本来源 → SetText → Collapse → EndComposition）判断正确；但异步会话生命周期、组合区创建失败、上屏失败后的状态回滚都存在缺陷。
4. **功能对齐度约 70%**：核心输入能力齐全，缺软键盘、简繁体、朦胧回忆、v 模式日期/函数、字母选字；纯笔形改为 `u` 前缀属产品决策，但设置开关未同步移除。

---

## 2. 严重问题（P0）

> 复核状态：`已复核` = 已回读源码确认；`已定位` = 行号与结构已确认，触发条件需真机验证。

| 编号 | 位置 | 问题 | 影响 | 改法 | 复核 |
|---|---|---|---|---|---|
| S1 | `abc_settings.cpp:748-759`、`777-780`、`712-731` | 所有控件以页窗口 `s_pages[i]` 为父窗口创建，`WM_COMMAND` 发往页窗口；`PageWndProc` 只处理 `WM_CTLCOLOR*`，不转发给 `SetWndProc`，导致 `ApplyAll()`（:715/:726）永不执行 | 设置窗口所有勾选框/下拉框只改外观，不保存、不生效 | `PageWndProc` 增加 `WM_COMMAND` 转发到 `s_hwnd`；或页窗口复用主窗口过程并携带页索引 | 已复核 |
| S2 | `abc_settings.cpp:363-365` | 双拼逻辑取反：`sp` 表示“全拼未选中”，`g_set.shuangpin = !sp` 使勾选“全拼”反而开启双拼；`ID_SP_SHUANG` 从未被读取 | 双拼/全拼设置完全反向 | 改为 `g_set.shuangpin = IsChecked(ID_SP_SHUANG)`，并删除单选框取反写法 | 已复核 |
| S3 | `abc_settings.cpp:330-334`、`353-357`、`367-407` | `IsChecked`/`ComboIndex` 固定查 `s_pages[s_cur]`，`ApplyAll` 却读取全部 5 页的控件；非当前页控件取不到，全部按 false 处理 | 一次保存即把其它页 4~18 个开关清零并写入 ini | 按控件所属页查找（`GetDlgItem(s_pages[pageOf(id)], id)`），或遍历 5 个页容器统一读取 | 已复核 |
| S4 | `abc_settings.cpp:409-410`、`abc_tip.cpp:1551-1558` | 设置线程在 `ApplyAll` 末尾直接调 `AbcApplyToUi`，跨线程 `DeleteObject(g_ui.font*)`/重建字体，与 UI 线程绘制竞争；`g.cs` 已创建但全流程未使用 | 候选窗随机乱码/花屏，甚至句柄复用崩溃 | `PostMessage(s_hwnd, WM_APP_APPLY_UI, 0, 0)` 回 UI 线程应用；字体句柄加临界区 | 已复核（调用点） |
| S5 | `abc_tip.cpp:345-358`、`390` | `CEditSession` 构造只 `AddRef` 了 `pic`/`comp`，`m_owner` 为裸指针；`DoEditSession` 直接 `m_owner->...` | TSF 异步队列未执行前服务被释放（切窗口/失焦/卸载）→ 悬空解引用崩溃 | 构造函数 `owner->AddRef()`，析构 `Release()`；或用 `weak` 存活标志并判空 | 已复核 |
| S6 | `abc_tip.cpp:1765-1785` | `StartComposition` 已成功、后续 `GetRange/SetText` 失败时，`else` 分支只 `pComp->Release()`，不调 `EndComposition` | 文档中留下永久组合区，后续输入全部落在组合区内，表现为“打不出字” | 失败分支先 `pComp->EndComposition(ec)` 再释放 | 已复核 |
| S7 | `abc_tip.cpp:1842`、`1888`、`2113` | `DoCommitComposition` 恒返回 `S_OK`；上屏失败只写日志，调用方仍按成功清空 `m_code/m_cands/m_page` 与 UI | 丢字不可感知，且用户无法重试 | 返回真实 `hr`；失败时保留状态并提示/重试 | 已定位 |
| S8 | `abc_tip.cpp:2097`、`2639` | 余码保护位 `m_pendingRemain` 只在 `OnCompositionTerminated` 复位；走 `InsertText` 快路径（:1903）不触发该回调，标志永久为 true | 之后的真实终止不清 `m_code/m_cands`，下次输入串上一词 | 无组合路径同步复位；或改用 composition 代际号校验 | 已定位 |
| S9 | `abc_tip.cpp:62-98` | 诊断日志绕过 `debugLog` 门控（:94 被注释），并把路径硬编码为 `D:\abc_diag\ime.log`；每次按键执行 `GetFileAttributesExA + fopen + fprintf + fclose` | 正式版每键同步写盘；无 D 盘/无权限机器上静默失败；用户机器留下诊继目录 | 恢复 `if (!g_set.debugLog) return;`；路径改 `%TEMP%\AbcIme`；批量缓冲写入 | 已复核 |
| S10 | `abc_core.cpp:941-945` | `cap = min(totalCap, out.size())` 后调用 `nth_element(begin, begin+cap, end)`；候选数不足时 `cap == size`，`nth == end`，超出标准要求的 `[first,last)` | 标准 UB。libstdc++/MSVC 现实现通常不崩，但换标准库或开调试迭代器即断言/越界 | `if (cap < out.size()) nth_element(...);` 否则直接 `resize(cap)` | 已复核 |
| S11 | `abc_tip.cpp:2169`、`2459`、`2493` | 快速模式（`spaceConvert` 关闭）下 `AppendCode` 在 :2153 提前返回不建组合，但退格/i 模式仍无条件 `StartOrUpdateComposition` | 编码字母泄漏进正文（如 `womenzai` 出现在文档里） | 仅当 `spaceConvert && !m_compFallback` 时才建组合 | 已定位 |
| S12 | 环境 | 工具链目录被删，`build_ime.bat` 与 `Makefile.ime` 均无法执行 | 无法构建、无法验证任何修复、无法出安装包 | 重新解压 MinGW-w64 到项目 `mingw64\`，或改 `TC64` 指向实际路径；补一条“工具链自检”到 `build_all.bat` | 已复核 |

---

## 3. 警告（P1）

### 3.1 TSF 层（12 条）

| 编号 | 位置 | 问题 | 改法 |
|---|---|---|---|
| W1 | `abc_tip.cpp:1797-1801` | `DoSetCompositionText` 不检查 `SetText` 返回值，失败时编码窗与文档内容不一致 | 检查 `hr`，失败时记录并回退到 `InsertText` |
| W2 | `abc_tip.cpp:1952` | `EnsureEngine` 失败直接 return，不清上次 `m_cands`/`m_candShown` | 先清候选态再返回（这正是“编码框两个字、候选区三个字”的残留路径） |
| W3 | `abc_tip.cpp:1170` | `activeSegLen` 用裸 `Options`，缺 `take_first/take_last`，与 `BuildOptions()`（:1917）口径不一 | 统一调用 `BuildOptions()` |
| W4 | `abc_tip.cpp:2596`、`2664` | 同进程内切换文档不重置状态（`KeyEventSink::OnSetFocus` 只看前台窗口，ThreadMgr 版为空） | 在文档切换回调里清态并取消组合 |
| W5 | `abc_tip.cpp:1606`、`232` | `UninitTsf` 直接 Release composition 不 `EndComposition`；`DllMain(DLL_PROCESS_DETACH)` 中 `DestroyWindow`/`UnregisterClass` 处于 loader lock 且可能非创建线程 | Deactivate 先取消组合；窗口销毁移出 DllMain |
| W6 | `abc_tip.cpp:2310-2328` | 单按 Shift / Ctrl 无条件 `eaten = TRUE`，英文态也吞键 | 仅中文态且编码态需要时吞 |
| W7 | `abc_tip.cpp:1420`、`2512` | 选字下标使用未夹取的 `g_set.pageSize`（`:1929`/`:1992` 有夹取） | 统一 pageSize 访问器 |
| W8 | `abc_tip.cpp:1414` | 鼠标点选用 `CurrentContext` 上屏，`g_activeTip`/`g_ui` 为进程级共享，多 TIP 实例可能把 A 文档候选提交到 B 文档 | 点选前校验候选显示归属 |
| W9 | `abc_tip.cpp:1067` | 三窗任一创建失败仍留下 `hwndStatus`，函数提前返回 true，其余句柄为空 | 失败回滚销毁已建窗口 |
| W10 | `abc_tip.cpp:2003` | 以词定字自写清态，绕过 `CommitByIndex`，缺余码/自造词/统一清理；`g_ui.candSel` 恒 0 | 收敛到同一上屏函数 |
| W11 | `abc_tip.cpp:1775` 等 7 处 | `m_hasComposition` 只写不读（与 `m_compState` 重复表达） | 删除，保留单一真相 |
| W12 | `abc_tip.cpp:1188`、`1042`、`1053` | `UiSetCandidateClickHandler/PageHandler` 无调用者，`candClick/candPage` 恒空 | 删除死回调分支 |

### 3.2 设置层（8 条）

| 编号 | 位置 | 问题 | 改法 |
|---|---|---|---|
| W13 | `abc_settings.cpp:196-198`、`235` | ini 按 ANSI 代码页读写；手工另存为 UTF-8 后皮肤名乱码；`skin` 值超 127 字符被静默截断 | 自实现 UTF-8/UTF-16 读写或改用 JSON/二进制配置 |
| W14 | `abc_settings.cpp:28`、`208`、`235` | `CreateDirectoryW`/`WritePrivateProfileStringW` 返回值全忽略 | APPDATA 缺失/只读时提示，并在 UI 标记“未保存” |
| W15 | `abc_settings.cpp:239`、`242-258` | `g_iniCached` 未在 `AbcLoadSettings` 初始化（注释称“全 0=从未加载”）；保存为 26 次顺序写且无锁 | 加载后写时间戳；合并一次写；加临界区 |
| W16 | `abc_settings.cpp:837-850` | 设置窗口无单实例保护，连点两次可建两个窗口，共享 `s_pages/s_skins/s_cur` | 原子占位或前台激活已有窗口 |
| W17 | `abc_settings.cpp:735-740` | `WM_DESTROY` 不 `DeleteObject(s_font/s_fontB)`，每开一次泄漏 2 个 GDI 字体 | 销毁时释放 |
| W18 | `abc_settings.cpp:722-724` | “重新扫描皮肤”只重建下拉框，不 `ApplyAll`，新皮肤不保存不生效 | 扫描后调用 `ApplyAll`（在 S1 修复后） |
| W19 | `abc_settings.cpp:65-72` | `ParseColor` 用 `%2x%2x%2x` 截取，不校验总长度；`#FFF`、`0x112233` 得到错误颜色；`FindFirstFile` 失败静默返回空 | 严格校验 `#RRGGBB` 六位 |
| W20 | `abc_settings.cpp:32-36`、`635` | `UserStorePathW` 返回值被丢弃，`AbcUserStorePath` 唯一调用点即弃值，整链死代码（编译期 `-Wall` 会告警） | 删除死链或真正使用 |

### 3.3 引擎层（8 条）

| 编号 | 位置 | 问题 | 改法 |
|---|---|---|---|
| W21 | `abc_core.h:165`、`abc_core.cpp:460` | `fullIndex_` 只写不读（:460/469/471 写入，全文件无读取），为 141 万词各存一条全拼索引；头注释“分词只走这张表”与实现不符 | 删除成员与构建循环（预计省数十 MB 常驻内存） |
| W22 | `abc_core.cpp:344` | `rebuildHz2Py` 依赖 `unordered_map` 迭代序确定多音字主读音，跨进程不确定 | 按固定顺序（内置表优先/文件序）选主读音 |
| W23 | `abc_core.cpp:453` | `wordFull` 返回空即丢词（:454 `if (full.empty()) return;`），`pinyin.tsv` 未收录的生僻字导致整词消失 | 用首字母/占位读音兜底收录，并统计缺失率 |
| W24 | `abc_core.cpp:295-342`、`488` | `seed()` 不清 `lex_/spIni_/spFin_`，`load` 二次调用时内置词叠加、旧双拼表残留 | `seed()` 开头统一 clear |
| W25 | `abc_core.cpp:1811` | 双拼最终排序用原始 `key` 而非解码后的 `plain`；`splitPinyin(code)` 在双拼下恒空 → 判为 `kAbbr`，单音节也按字数优先 | 用 `plain` 计算音节数 |
| W26 | `abc_core.cpp:792-834` | `contextBoost` 对每个多字候选在 `pushCandidate` 重算：`chars(text)` + 对每条 `recent_` 再 `chars(w)`；每键约 180×(1+≤12) 次 vector 分配 | 预存 recent 字符集，或按文本缓存 |
| W27 | `abc_core.cpp:1147`、`1154` | `words/charsPool` 合并分支未把已入 `out` 的文本写入 `seen`，同文本可能重复入池，靠 `convert` 末尾 merge 兜底 | 两分支统一用同一 `seen` |
| W28 | `abc_core.cpp:1689`、`abc_settings.h:38`、`tools/verify_features.cpp:48` | `Options::pure_stroke` 无消费者：纯数字在 :1689 直接 `return {}`（注释说明是 2026-12-07 的产品决策），但设置项“纯笔形模式”与测试期望仍存在 | 二选一：删除设置项与字段，或在 `onlyDigits` 前接入 `pureStroke(code)`；同步修正测试期望 |

### 3.4 脚本与工具（5 条）

| 编号 | 位置 | 问题 | 改法 |
|---|---|---|---|
| W29 | `tools/*.cpp`（约 20 个） | 词库路径写死 `<PORTABLE_ROOT>/.../deploy8|deploy10/data`，目录已删，全部无法运行 | 改为 exe 同级 `..\data` 或 argv 传入 |
| W30 | `tools/verify_sentence.cpp:19`、`tools/verify_rules.cpp:24-25` | 用例串多一个空格恒不命中；`withRules` 只改打印标题从不改数据，结论不成立 | 修用例；让 rules 用例真正写入再验证 |
| W31 | `install.bat:54`、`uninstall.bat:36`、`installer.nsi:71-72` | 直接调 `SysWOW64\regsvr32` 不判存在（32 位系统静默失败）；VM 专用脚本被打进安装包 | 判断架构与文件存在性；从安装包移除 install/uninstall.bat |
| W32 | `Makefile.ime:30,34`、`build_ime.bat:11` | Makefile 依赖缺 `abc_settings.h`/`abc_eat.h`（改头文件不重编）；bat 工具链路径已失效 | 补依赖；工具链路径参数化 + 自检 |
| W33 | `installer.nsi:82,84` | `ExecWait` 不校验返回码，注册失败仍报安装成功 | 检查退出码并提示 |

---

## 4. 建议（P2/P3）

### 4.1 性能

| 编号 | 位置 | 现状 | 优化 |
|---|---|---|---|
| P1 | `abc_core.cpp:1016`、`1705`、`1728`、`1811` | 同一编码每键 `splitPinyin` 重复 3~4 次（每次 O(n×397)） | 切一次，结果随参数传递 |
| P2 | `abc_core.cpp:1629` | `activeSegLen` 内部再跑整次 `convert`，每键重复整体转换 | 复用已算候选，或接口直接传入 |
| P3 | `abc_core.cpp:953`、`1794`、`1799` | 逐候选 `chars(c.text).size()` 分配临时 vector | 改用已有的 `charCount()` |
| P4 | `abc_tip.cpp:481` | `FillRoundRectV` 每扫描线 `CreateSolidBrush` | 按颜色缓存画刷 |
| P5 | `abc_tip.cpp:619`、`:655` | 每帧遍历全部候选量宽、重建位图 | 缓存候选度量与内存位图，仅在候选/皮肤变化时失效 |
| P6 | `abc_tip.cpp:62-98` | 每键同步 `fopen/fprintf/fclose` | 恢复门控 + 内存环形缓冲，定时落盘 |

### 4.2 可维护性与可读性

| 编号 | 位置 | 建议 |
|---|---|---|
| M1 | `abc_tip.cpp:2298` | `HandleKey` 290 行 if 链，`UiWndProc`(:848)、`UiPaintWindow`(:644) 同样超长：拆函数，按键判定改表驱动 |
| M2 | `abc_core.cpp:486`、`1650`、`992` | `load`/`convert`/`pinyinCandidates` 均 >150 行：按“加载/模式分派/候选合并”拆分 |
| M3 | `abc_core.cpp` 多处、`abc_tip.cpp:120/460/28/14/6` | 魔法数字 `180/900/340/512`、布局常量散落：提为命名常量 |
| M4 | `abc_tip.cpp:536`、`:671` | 徽标绘制两处重复：抽公共绘制函数 |
| M5 | 全项目 | 函数/变量应为 camelCase（`AbcLoadSettings` 等 PascalCase 违反项目规则）；文件头缺“功能/作者/创建日期/版本” |

### 4.3 架构

| 编号 | 建议 |
|---|---|
| A1 | **设置单一来源**：`AbcSettings` 结构 + `load/save` 两份手写键表 + `ApplyAll` 三处重复列键，应改为一张 schema 表（键名/类型/默认/范围/控件 id），由表驱动加载、保存与 UI 绑定 |
| A2 | **UI 只在一个线程改**：窗口、字体、皮肤全部归 UI 线程，设置线程只投消息 |
| A3 | **上屏入口唯一化**：候选点选、数字/字母选字、以词定字、鼠标点选统一进 `CommitByIndex` |
| A4 | **组合状态单一真相**：`m_compState` + `m_hasComposition` + `m_pendingRemain` + `m_compFallback` 四个标志语义重叠，建议收敛为显式状态机（Idle / Composing / Committed / Fallback） |

---

## 5. 上屏选择逻辑专项（需求 7）

### 5.1 主链

`CommitByIndex(:2057)` → `CommitText(:1900)`：
- 有组合：`EndCompositionWith(...)`，异步 `CommitComposition` 会话执行 `DoCommitComposition(:1818)`：`SetText → Collapse → SetSelection → EndComposition`；
- 无组合：`InsertText(:1697)`，异步 `DoInsertText`。

### 5.2 判定

**结论：主链正确，失败路径有缺陷。**

正确项：
1. 文本来源 `m_cands[index].text`（:2064）正确，下标经 :2059 与 :1416 两处校验；
2. 顺序正确：先写文本再折叠选区，`EndComposition` 在兜底插入之前（:1831 早于 :1835）；
3. 空候选（:1964）、候选少于一页（:1937）、跨页与末页越界（:2513/:2518）均有保护。

缺陷项（对应第 2 章）：S5 会话悬空、S6 组合区残留、S7 失败静默清态、S8 余码标志不复位、S11 快速模式退格泄漏。

### 5.3 修复要点

1. `CEditSession` 持有 `owner` 引用；
2. `DoCommitComposition`/`DoInsertText` 返回真实 `hr`，调用方按 `hr` 决定是否清态；
3. 所有“无组合”分支同步复位 `m_pendingRemain`；
4. 编码长度与 composition range 长度统一由“当前 `m_code` 长度”推导，禁止两处各自计算；
5. 上屏成功后统一调用一个 `ResetInputState()`，避免四个入口各写一份。

---

## 6. 与原版智能 ABC 的功能对照（需求 8）

### 6.1 结论

**不完全一样。** 全拼/简拼/混拼、音形笔形、双打、v/i 模式、以词定字、中文标点、状态条、词频与自造词均已实现，设置项覆盖面超过原版；但纯笔形交互、字母选字、软键盘、简繁体、朦胧回忆、v 模式日期/函数存在实质差距。

### 6.2 逐项对照

| 功能 | 原版行为 | 本实现 | 状态 | 证据 |
|---|---|---|---|---|
| 全拼/简拼/混拼 | 三路输入 | 已实现 | ✅ | `abc_core.cpp:1719/378/1019` |
| 笔形 1-8 + 纯笔形 | 数字即笔形，可纯笔形 | 音形已实现；纯笔形需 `u` 前缀，纯数字直出；`pureStroke` 无消费者 | ⚠️ 部分 | `abc_core.cpp:770/1351/1689` |
| 双打 26 键 | 智能 ABC 双打方案 | 已实现，键位来自 `shuangpin.tsv`，可改 | ⚠️ 键位需人工核对 | `abc_core.cpp:757/645` |
| v 模式 | v+数字符号、v+英文、日期/函数 | 符号页与英文已实现，无日期/函数 | ⚠️ 部分 | `abc_core.cpp:1673/1370/213` |
| i 模式 | i1=一 等数量词 | 数值读法、单位、小数、算式、大写 I | ✅ | `abc_core.cpp:1675/1473` |
| 以词定字 | Tab/[ ] 取首尾字 | `[`/`]` 已实现；Tab 无处理 | ⚠️ 部分 | `abc_core.cpp:1814`、`abc_tip.cpp:2556` |
| 中文标点/全半角 | 自动转换、可切换 | `MapPunct` + Shift+Space/状态条 | ✅ | `abc_tip.cpp:2253/2341/2483` |
| 中英切换 | Ctrl+Space / Shift | Shift 或 Ctrl 单键（可配）；Ctrl+Space 无代码 | ⚠️ 需确认 | `abc_tip.cpp:2310-2328` |
| 候选翻页 | `- = , . [ ]` | 全部可配，另加 +/PgUp/PgDn/方向键 | ✅ | `abc_tip.cpp:2553-2574` |
| 数字/字母选字 | 数字选字；可字母选字 | 数字 0/1/2-9 已实现；`letterSelect` 仅设置项 | ⚠️ 部分 | `abc_tip.cpp:2498`、`abc_settings.cpp:483` |
| 词频/自动记忆 | 调频 + 自动记忆新词 | 调频与衰减有；自造词需 Ctrl+数字手动 | ⚠️ 部分 | `abc_tip.cpp:2031/2044` |
| 智能组词/语句 | 长句智能组词 | 只查 `sentences.tsv`，不造词不组句 | ⚠️ 部分 | `abc_core.cpp:517/984` |
| 特殊符号/软键盘 | 符号表 + 软键盘 | 仅 v 模式符号页，无软键盘 | ⚠️ 部分 | `abc_core.cpp:213` |
| 状态条 | 中/英、全/半角、标点 | 分段可点选、可拖动收起 | ✅ | `abc_tip.cpp:1128/2194` |
| 设置界面 | 功能与输入法设置 | 5 页签（常用/按键/外观/词库/高级） | ✅ 界面，❌ 保存（见 S1-S3） | `abc_settings.cpp:431-554` |
| 皮肤外观 | 原版无 | `skins\*.ini` 换肤 | ➕ 超出原版 | `abc_settings.h:45` |
| 候选窗 | 跟随光标、页大小 | 跟随开关 + 4/6/9 | ✅ | `abc_tip.cpp:1275/1429` |
| 简繁体/朦胧回忆 | 原版有 | 无代码（仅头注释提及） | ❌ 未实现 | `abc_core.h:103` |

### 6.3 若要“完全一样”，必须补的项（按影响排序）

1. 纯笔形交互与原版一致（数字直接笔形，或明确删除“纯笔形模式”开关并更新文档）；
2. 字母选字真正生效（`letterSelect` 目前是空开关）；
3. 软键盘与更完整的符号表；
4. v 模式日期/函数；
5. 简繁体切换、朦胧回忆；
6. 明确 `Ctrl+Space` 由系统还是 TIP 处理，并在文档写清；
7. 双打特殊声母键位（`zh=A/ch=E/sh=V`）真机核对。

可接受差异（建议保留并写入说明）：皮肤、页大小 4/6/9、翻页键扩展、i 模式算式、候选跟随开关。

---

## 7. 四维度优化汇总

| 维度 | 结论 | 优先动作 |
|---|---|---|
| 性能 | 引擎热路径有三处重复计算；绘制层每帧重建资源；日志每键落盘 | P1 复用 `splitPinyin`；P2 缓存候选度量/画刷；P3 恢复日志门控 |
| 内存 | `fullIndex_` 为 141 万词建全拼索引却从不读取，是最大浪费 | 删除该成员（W21） |
| 可维护性 | 三个超长函数（`HandleKey` 290 行）、四个状态标志语义重叠、设置键表三处重复 | 拆函数 + 状态机收敛 + schema 表驱动 |
| 架构 | UI 跨线程修改、上屏四入口不统一、设置窗口事件链断裂 | UI 单线程化、上屏唯一入口、页面事件转发 |

---

## 8. 修复路线图

### 批次 0：恢复工程能力（阻塞项）

- 恢复 MinGW-w64 到 `智能ABC输入法\mingw64\`（或改 `TC64`）；
- `build_all.bat` 增加工具链自检；
- 编译 `abc_core.cpp abc_tip.cpp abc_settings.cpp` 三文件，确认零新增告警。

### 批次 1：让设置真正可用（P0，1 天量级）

1. S1 页窗口转发 `WM_COMMAND`；
2. S2 双拼取反；
3. S3 跨页取值；
4. S4 UI 改到 UI 线程；
5. W16 单实例、W17 字体释放、W18 重扫应用。

### 批次 2：上屏与生命周期（P0）

1. S5 `CEditSession` 持有 owner；
2. S6 失败分支 `EndComposition`；
3. S7 返回真实 `hr` + 失败保留态；
4. S8 余码复位；
5. S11 快速模式退格条件；
6. W10 以词定字并入统一上屏。

### 批次 3：性能与内存（P1）

W21 删除 `fullIndex_`；W26 缓存 `contextBoost`；P1–P5。

### 批次 4：清理与工程化（P2/P3）

S9 日志门控；W29–W33 脚本与工具；M1–M5 重构；A1–A4 架构收敛；删除第 9 章清单。

### 每批验证清单

| 项 | 方法 |
|---|---|
| 编译 | 三文件 `-Wall -Wextra -Wshadow` 零告警 |
| 引擎回归 | `tools\verify_features`、`verify_lex`、`verify_abbr`、`verify_ctrlcombo` |
| 上屏 | 真机：`j4` 出家/计、`sss4` 出神射手、`jia4` 出家、三字混拼、快速模式退格不泄漏 |
| 设置 | 每页改一项 → 关闭 → 重开确认已保存；双拼/全拼互斥正确 |
| 安装 | 隔离虚拟机完整安装/卸载，检查 HKCU/HKLM 注册与 `%APPDATA%\AbcIme` 清理 |

---

## 9. 可删除 / 可归档清单

| 路径 | 大小 | 判定 | 依据 |
|---|---|---|---|
| `uninstall_final.bat` | 1.9K | 删除 | 指向已删的 deploy10 与 `install_deploy10.bat` |
| `fix_hklm_reg.reg` | 0.9K | 删除 | 指向已删的 deploy8 |
| `fix_hklm_reg_deploy10.reg` | 0.9K | 删除 | 指向已删目录；`"@"=` 语法写成名为 @ 的值 |
| `tools\diag_features/diag_sp/diag_zb`、`verify_ax`、`verify_final`、`verify_mixed/mixed2/mixed3` | 10.1K | 删除 | 一次性诊断；`ax` 是 `final` 子集；`mixed` 三件同一问题 |
| `tools\verify_combo/verify_sentence/verify_dad_text/verify_news` | 12.5K | 归档 1 份 | 语句命中重复且路径失效 |
| `tools\verify_cand/verify_group/verify_more` | 24.7K | 归档 | 分组统计重复，保留 `verify_lex`+`verify_abbr` |
| `tools\probe_activate/probe_tip` | 6.2K | 归档 1 份 | 一次性 TSF 注册诊断 |
| `tools\gedit_test/news_ime_test/realapp_test/combo_test` | 52K | 归并 1 份 | 注入宿主代码（Activate/pump/tap/chord/utf8）四份重复，抽 `test_host.h` |
| `tools\run_selftest.bat/selftest_gui.py/pack_source.py` | 11.5K | 归档/改路径 | 路径写死旧工作区 |
| `tools\baseline\*.txt` | 2K | 归档 | 旧快照，`group.txt` 数据已过时 |

保留：`verify_features`、`verify_lex`、`verify_abbr`、`verify_ctrlcombo`（纯逻辑可直接跑）。

---

## 10. 待人工确认

1. 双打特殊声母键位（`zh=A/ch=E/sh=V`）与真机智能 ABC 是否一致；
2. `[`/`]` 默认同时承担以词定字与翻页，互斥逻辑是否符合预期；
3. `Ctrl+Space` 是否依赖系统输入法切换，TIP 内是否需要拦截；
4. 纯笔形改为 `u` 前缀后，是否保留“纯笔形模式”设置项；
5. W8 多 TIP 实例串文档是否在真实多窗口场景出现。

---

*本报告基于源码级人工审查；编译期告警与运行时验证需在工具链恢复后补做（见批次 0）。*
