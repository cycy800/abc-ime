# 智能ABC风格输入法（abc-ime）

一个**智能ABC风格的 TSF（Text Services Framework）输入法**：形音混拼、双打/双拼、
笔画（纯形码）输入、多音字消歧、皮肤自定义。个人工具项目，供学习与研究。

- 语言：C++（C++17），纯 Win32 + TSF，无第三方运行时依赖
- 目标：Windows 10/11，64 位 + 32 位双 DLL（`abc_ime.dll` / `abc_ime32.dll`）
- 许可：MIT（见 `LICENSE`）；词库来源见 `NOTICE`
- 当前版本：**v2.0.0（2026-12-10）**

---

## 下载安装

最新安装包在 [Releases](https://github.com/cycy800/abc-ime/releases) 页面：

| 文件 | 大小 | SHA256 |
|---|---|---|
| `abc-ime-installer-v2.0.0.exe` | 4,133,022 B | `47f666c47db25f7e24b9409d69285a162efb9d3ad6365b9aacf63609b72f42f6` |

安装步骤（需管理员权限）：

1. 双击安装包，向导安装到 `C:\Program Files\AbcIme`
2. 安装器自动注册双架构 DLL（内部走 Sysnative + `SetRegView 64` 调 64 位 `regsvr32`）
3. 重启目标程序（记事本 / 浏览器 / WPS）后，用 `Ctrl+Shift` 或任务栏输入法图标切到「智能ABC风格输入法」

> 免安装替换：也可只替换 `C:\Program Files\AbcIme\abc_ime.dll`、`abc_ime32.dll`
> 后重新 `regsvr32` 注册（先注销再注册）。

---

## v2.0.0 更新内容（2026-12-10）

| 变更 | 说明 |
|---|---|
| **Tier0 热频词加载** | 启动只同步加载热频词档（约 11.5 万 key），首键从 ~2.5 s 降到 **~67 ms**；生僻字由后台线程分块补全，不再启动即物化 437 万 key 全量索引 |
| **候选框锁饥饿修复** | 冷词补全单块持锁从 2000 条降到 256 条（单块 <10 ms）+ 块间让出，前台候选窗全程不被饿死（实测峰值 24 ms，0 次 >50 ms） |
| **设置窗口新增「关于」页** | 设置面板第 6 页，含致敬原智能 ABC 作者朱守涛教授、设计初衷、授权说明、作者与日期 |
| **全角数字/标点光标修复** | 修复 Shift + 数字键输入全角数字后光标不后移、后输入字符排在前面（`ITfInsertAtSelection` 成功后补 `Collapse(TF_ANCHOR_END)` + `SetSelection`） |
| **不再依赖 abc.idx** | 移除 151 MB 二进制索引映射；索引由 `data/*.tsv` 运行时按热/冷分档生成 |

---

## 目录结构

```
abc-ime/
├─ src/                      # 输入法核心源码
│   ├─ abc_core.cpp / abc_core.h     # 词库引擎、热/冷分档索引、形音混拼
│   ├─ abc_tip.cpp / abc_tip.h       # TSF 前端（候选窗、按键、组合区、上屏）
│   ├─ abc_settings.cpp / abc_settings.h  # 设置面板（6 页）与持久化
│   ├─ abc_eat.h                   # 公共工具
│   ├─ abc_ime.def / abc_ime.rc     # 导出定义 + 版本资源
│   └─ abclogo.ico / abclogo.png    # 图标
├─ data/                     # 词库（tsv）
│   ├─ words.tsv  sentences.tsv  strokes.tsv
│   ├─ pinyin.tsv  rules.tsv  shuangpin.tsv  phrase_pinyin.tsv
│   └─ tier0_hot.tsv                # Tier0 热频词档（由工具从 tsv 抽取，见下节）
├─ build/
│   ├─ build_all.bat  build_ime.bat  build_ime32.bat   # 编译（MinGW 双工具链）
│   ├─ Makefile.ime                                   # make 等价记录
│   ├─ extract_tier0_hot.cpp / .bat                   # 从 tsv 抽取 Tier0 热频词档
│   ├─ build_index.cpp / .bat                         # （可选）生成旧版 abc.idx 快路索引
│   └─ install.bat  uninstall.bat  uninstall_final.bat
├─ installer/
│   ├─ installer.nsi                   # NSIS 安装包脚本（makensis）
│   └─ fix_hklm_reg*.reg              # 早期 HKLM 注册修复（历史归档）
├─ tests/                    # 验证程序（只带 .cpp/.py/.bat，不带 .exe）
├─ skins/                    # 皮肤（QQ拼音.ini / 经典白.ini / 深色.ini）
├─ docs/                     # 设计/性能/QA/缺陷 文档
├─ dist/                     # 本地产物（安装包，不入库）
└─ README.md  LICENSE  NOTICE  .gitignore
```

---

## 词库加载机制（v2.0.0 重点）

启动时 `Engine::load()` 按三路分派，越靠前越快：

| 路径 | 触发条件 | 启动耗时 | 说明 |
|---|---|---|---|
| ② Tier0 热文件（默认） | `data/tier0_hot.tsv` 存在且文件头阈值与引擎一致 | **~67 ms** 首键可用 | 同步建热档索引（约 11.5 万 key），冷行交后台线程分块补全 |
| ③ 全量 tsv 回退 | 热文件缺失 / 损坏 / 阈值不匹配 | ~1.2 s | 全量解析 `words.tsv` + `sentences.tsv` 再分档，功能完整 |
| ① 内置最小表 | `data/` 关键表全缺 | 极快 | 仅内置少量条目，候选不完整（会写日志告警） |

> `abc.idx`（151 MB 二进制索引）在 v2.0.0 已不再是默认路径，仅保留为可选回退分支
> （`setPreferIndex(true)`），常规使用无需生成。

### 生成 Tier0 热频词档（tier0_hot.tsv）

`build/extract_tier0_hot.cpp` 是构建期抽取器：按 `words.tsv`/`sentences.tsv` 第 2 列词频
阈值（默认 `wordMin=5000`、`sentMin=5000`）抽出热频行，输出 `data/tier0_hot.tsv`（约 426 KB），
文件头写入阈值：

```
#abc-tier0-hot	wordMin=5000	sentMin=5000
```

```bat
:: 在 build/ 目录下执行（需 x64 g++）
build\extract_tier0_hot.bat
```

**阈值一致性校验**：运行时 `tryHotFile()` 会比对文件头阈值与引擎阈值
（`settings.ini` 的 `hotWordMin` / `hotSentMin`）。不一致即判定热文件失效，自动回退全量 tsv——
所以改过阈值后需重新抽取热文件。

### 阈值配置

`%APPDATA%\AbcIme\settings.ini` 的 `[settings]` 节可覆盖（默认 5000/5000）：

```ini
[settings]
hotWordMin=5000
hotSentMin=5000
```

档位参考：紧档 `5000/8000`（更快、词少）、宽档 `3000/8000`（词多、稍慢）。
改后需重启宿主进程（或让 DLL 重新加载）才生效。

---

## 构建

`build/build_all.bat` 一次构建 **x64 + x86 双 DLL**：

```bat
build\build_all.bat
```

依赖：

- **MinGW-w64 双工具链**：x64（`TC64`，`g++.exe` + `windres.exe`）与 x86（`TC32`，`i686-w64-mingw32-g++.exe`）。
  探测顺序：`TC64`/`TC32` 环境变量 → `%LOCALAPPDATA%\abc-build\mgw[32]` → `C:\msys64\mingw{64,32}` → `C:\mingw64|32` → PATH
- 源码在 `src/`、词库在 `data/`

产物：`abc_ime.dll`（64 位应用用）、`abc_ime32.dll`（32 位应用，如 WPS 用）。

> **windres 已知坑**：`windres.exe --codepage=65001 abc_ime.rc -O coff -o abc_ime.res`
> 需在干净环境（`PATH` 只含目标工具链）下执行，且工作目录需有 `abclogo.ico`；
> 32 位资源须用 32 位 `windres.exe` 单独生成，否则链接器不认。

---

## 测试

`tests/` 提供激活探测、组合区、形音混拼、双打、多音字、纯笔画、缩写、懒加载等验证程序
（只随库带源码，`.exe` 需自行编译，均被 `.gitignore` 忽略）。

- 热加载回归：`probe_hotload.exe --all`（三档阈值 diff 应为 0）
- 候选一致性：`diff_candidates.exe`
- 锁等待：`probe_lock.exe`（峰值应 <50 ms）
- GUI 自检：`tests\selftest_gui.py` + `tests\run_selftest.bat`（可用 `ABC_IME_TEST_TARGET` 指定被测程序）

---

## 词库来源（重要）

`data/*.tsv` 由「智能ABC 5.0（Microsoft）」提取的 **20932 字形音数据**构建，
**仅供学习与研究**。详见 `NOTICE`。如需替换词库，替换 `data/*.tsv` 后重新抽取
`tier0_hot.tsv` 即可。

---

## 许可

MIT —— 见 `LICENSE`。词库来源与学习/研究用途说明见 `NOTICE`。
软件允许私人使用，不得作为商业用途。
