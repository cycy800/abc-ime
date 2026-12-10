# 智能ABC风格输入法（abc-ime）

一个**智能ABC风格的 TSF（Text Services Framework）输入法**：形音混拼、双打/双拼、
笔画（纯形码）输入、多音字消歧、皮肤自定义。个人工具项目，供学习与研究。

- 语言：C++（C++17）
- 目标：Windows 10/11，64 位 + 32 位双 DLL（`abc_ime.dll` / `abc_ime32.dll`）
- 许可：MIT（见 `LICENSE`）；词库来源见 `NOTICE`

---

## 目录结构

```
abc-ime/
├─ src/                      # 输入法核心源码
│   ├─ abc_core.cpp / abc_core.h     # 词库引擎、索引、形音混拼
│   ├─ abc_tip.cpp / abc_tip.h       # TSF 前端（候选窗、按键、组合区）
│   ├─ abc_settings.cpp / abc_settings.h  # 设置面板与持久化
│   ├─ abc_eat.h                   # 公共工具
│   ├─ abc_ime.def / abc_ime.rc     # 导出定义 + 版本资源（.rc 源码，不随库带 .res）
│   └─ abclogo.ico / abclogo.png    # 图标
├─ data/                     # 词库（tsv）—— build_index 的输入
│   ├─ words.tsv  sentences.tsv  strokes.tsv
│   ├─ pinyin.tsv  rules.tsv  shuangpin.tsv  phrase_pinyin.tsv
│   └─ (abc.idx 由 build_index 生成，不入库，见下节)
├─ build/
│   ├─ build_all.bat  build_ime.bat  build_ime32.bat   # 编译（MinGW 双工具链）
│   ├─ Makefile.ime                                   # make 等价记录
│   ├─ build_index.bat  build_index.cpp               # 生成 data/abc.idx
│   └─ install.bat  uninstall.bat  uninstall_final.bat
├─ installer/
│   ├─ installer.nsi                   # NSIS 安装包脚本（makensis）
│   └─ fix_hklm_reg*.reg              # 早期 HKLM 注册修复（历史归档，动态路径已替代）
├─ tests/                    # 验证程序（只带 .cpp/.py/.bat，不带 .exe）
│   ├─ probe_*  combo_test  gedit_test  news_ime_test  realapp_test
│   ├─ verify_*.cpp  diag_*.cpp
│   ├─ selftest_gui.py  run_selftest.bat
│   └─ baseline/                     # 小夹具（final/group/lex）
├─ skins/                  # 皮肤（QQ拼音.ini / 经典白.ini / 深色.ini）
├─ docs/                   # 设计/性能/QA/缺陷 文档
├─ README.md  LICENSE  NOTICE  .gitignore
```

> 说明：`build_all.bat` 等批处理沿用原工作区的**扁平目录**相对路径假设（源码在
> 同级、词库在 `data\`）。本仓库已把源码归到 `src/`、词库归到 `data/`、索引
> 构建器归到 `build/`。若按本仓库布局编译，请以 `src/`、`data/`、`build/`
> 的实际位置为准调整批处理内的相对路径（见下「构建」）。

---

## 如何生成 abc.idx（重点）

`abc.idx` 是由 `build_index` 从 `data/*.tsv` **一次性全量构建**出的**二进制词库索引**
（本机实测约 **151 MB**，随词库规模变化）。它是**生成物**，**不入库**（已在
`.gitignore` 中忽略 `data/abc.idx`），需要时本地生成。

- **输入**：`data/` 下的 7 个 tsv（`words.tsv` `sentences.tsv` `strokes.tsv`
  `pinyin.tsv` `rules.tsv` `shuangpin.tsv` `phrase_pinyin.tsv`）。
- **输出**：`data/abc.idx`（生成在 `data/` 目录下，与 tsv 同目录）。
- **运行时行为**：输入法优先加载 `abc.idx`；若缺失，自动**回退到 `words.tsv`**
  全量加载（启动约慢 4 秒），功能不受影响。

### 生成方法

`build/build_index.cpp` 是独立的控制台构建器，它 `#include` 了核心引擎
（`abc_core.h`/`abc_core.cpp`），先**强制走 tsv 全量重建**（避免把旧 idx 误当源），
再序列化写到 `data/abc.idx`。

```bat
:: 1) 确保 MinGW-w64 x64 工具链在 TC64（或用 msys64）
set TC64=C:\msys64\mingw64
::    或：set TC64=C:\mingw64   或本机绿色版 %LOCALAPPDATA%\abc-build\mgw

:: 2) 编译 build_index（需与源码、data 同目录布局；见下方「布局提示」）
"%TC64%\bin\g++.exe" -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 ^
  -fexec-charset=UTF-8 -I. abc_core.cpp build_index.cpp -o build_index.exe

:: 3) 运行（工作目录为 data/ 的上一级，使 "..\data" 指向词库目录）
build_index.exe
```

一键脚本 `build/build_index.bat` 已封装「解析工具链 → 编译 → 运行 → 校验」，
它假定 `abc_core.cpp`/`build_index.cpp` 在同一目录、词库在 `..\data`：

```bat
:: 从 build_index.bat 所在目录执行
build\build_index.bat
```

> **布局提示**：`build_index.cpp` 通过 `-I.. ..\abc_core.cpp` 与 `..\data` 引用
> 源与词库，即按「源码在 `src/`、词库在 `data/`、构建器在 `build/`」的**兄弟目录**
> 结构定位。直接在本仓库 `build/` 下运行 `build_index.bat` 时，请把编译命令里的
> `..` 调整成对应目录（`src` / `..` 视你放置位置），或按原扁平布局把源码/词库铺平。
> 生成成功的判据：`data/abc.idx` 出现且脚本回显其字节数。

---

## 构建（build_all.bat）

`build/build_all.bat` 一次构建 **x64 + x86 双 DLL**，并顺带生成 `abc.idx`
（索引失败不致命，运行时会回退 tsv）：

```bat
build\build_all.bat
```

依赖：
- **MinGW-w64 双工具链**：x64（`TC64`，`g++.exe` + `windres.exe`）与
  x86（`TC32`，`i686-w64-mingw32-g++.exe`）。
  工具链探测顺序：`TC64`/`TC32` 环境变量 → `%LOCALAPPDATA%\abc-build\mgw[32]`
  → `C:\msys64\mingw{64,32}` → `C:\mingw64|32` → PATH。
- 源码在 `src/`、词库在 `data/`（本仓库布局）。
- 批处理内部 `cd /d "%~dp0"`，相对路径按原扁平布局编写；若目录已重组，
  请按实际位置微调 `build_ime.bat` / `build_ime32.bat` / `build_index.bat` 内的
  `-I` 与源文件相对路径。

产物：`abc_ime.dll`（64 位应用用）、`abc_ime32.dll`（32 位应用，如 WPS 用）。

---

## 安装

两种方式（**均需管理员**，且建议在隔离虚拟机先验证，勿直接用于工作机）：

1. **安装包（推荐）**：`installer/installer.nsi` →
   ```
   makensis installer\installer.nsi
   ```
   产出 `智能ABC风格输入法-安装包.exe`（NSIS stub 为 32 位，安装脚本内部通过
   Sysnative + `SetRegView 64` 调真正的 64 位 `regsvr32` 注册双架构 DLL）。
2. **脚本**：`build/install.bat`（需先 build 出两个 DLL 与之同目录）→
   右键「以管理员身份运行」，执行 `regsvr32`（Sysnative）+ 注册表登记；
   卸载用 `build/uninstall.bat` / `uninstall_final.bat`。

> 注册表相关的 `installer\fix_hklm_reg*.reg` 为**历史归档**（内嵌早期调试路径，
> 已中性化占位符），当前安装走 `install.bat` / `installer.nsi` 动态取 DLL 路径，
> 无需再手工导入这些 .reg。

## v2.0.0（2026-12-10）—— 本版本更新

| 修复/功能 | 说明 |
|---|---|
| 设置窗口新增「关于」页 | 设置面板第 6 页（常用/按键/外观/词库/高级/关于），含致敬朱守涛教授、设计初衷、授权说明、作者与日期 |
| 全角数字/标点/字母上屏光标修复 | 修复按 Shift + 数字键输入全角数字时，光标不后移、后输入字符排在前面（`abc_tip.cpp` //collapse-to-end + SetSelection） |
| Tier0 热频词加载（首键<100ms） | 启动时由 `data/tier0_hot.tsv` 建约 11.5 万 key 的热档小 index_（~67 ms），生僻字后台分块（256 条/块）补全；移除 151 MB `abc.idx` 映射 |
| 锁饥饿（候选框卡顿）修复 | `buildHotColdRows()` 冷行无锁构造 + `reserve(6000000)` + 后台补全块间 `yield`，候选框恢复即时出窗 |
| 双架构最终 DLL | `abc_ime.dll`（x64，4,261,796 B，SHA256 `bca078f9c3d980bf9542d55e4ee5954f81d1acd27cbe19f8d68e1570a669ca3c`）+ `abc_ime32.dll`（x86，3,641,474 B，SHA256 `e03b74846d868f8619bfbb4de0e17d0e8eb06cab6c98335bb6e8c223f3e5b341`） |

> 安装包与说明：见 `dist/智能ABC风格输入法-安装包.exe`（4,133,022 B，SHA256 `47f666c47db25f7e24b9409d69285a162efb9d3ad6365b9aacf63609b72f42f6`）

---

## 词库来源（重要）

`data/*.tsv` 由「智能ABC 5.0（Microsoft）」提取的 **20932 字形音数据**构建，
**仅供学习与研究**。详见 `NOTICE`。如需替换/移除词库，删 `data/*.tsv` 后按上文
重新生成 `abc.idx`，程序会自动回退到 tsv。

---

## 测试

`tests/` 提供激活探测、组合区验证、形音混拼/双打/多音字/纯笔画验证等程序
（只随库带源码，`.exe` 需自行编译，均被 `.gitignore` 忽略）。

- GUI 自检：`tests\selftest_gui.py` + `tests\run_selftest.bat`
  （自动用 PATH 上的 `python`；也可设 `ABC_IME_TEST_TARGET` 指定被测程序）。
- 真实应用验证：`realapp_test.cpp` 默认目标 = 系统默认 `notepad.exe`，
  可用环境变量 `ABC_IME_TEST_TARGET` 覆盖被测可执行程序路径（**不要再写死任何
  用户机器路径**）。

---

## 许可

MIT —— 见 `LICENSE`。词库来源与学习/研究用途说明见 `NOTICE`。
