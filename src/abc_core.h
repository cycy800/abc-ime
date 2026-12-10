#pragma once
// abc_core.h — 智能 ABC 风格输入逻辑引擎（纯 ISO C++17，无 Windows 依赖）
// 供 x64 TSF 文字服务调用；数据统一用 UTF-8 std::string 存储。
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <cstdint>
#include <functional>

namespace abc {

// ── 改动4A：二进制索引磁盘结构（abc.idx v1，小端、定长、位置无关）──────────
// 全部字段为 uint32_t/int64_t 定长类型，禁止指针 / std::string / size_t 落盘；
// 每个结构配 static_assert 锁定尺寸，保证 32/64 位进程映射同一文件时布局一致。
// 位置无关：所有引用一律用相对字符串池 / 表的 uint32 偏移，不用绝对地址。
#pragma pack(push, 1)
struct IdxHeader {
  char     magic[8];          // 0   : "ABCIDX01"（8 字节 ASCII，无 '\0'）
  uint32_t version;           // 8   : 1
  uint32_t headerSize;        // 12  : 256
  uint32_t flags;             // 16  : 预留（bit0 保留）
  uint32_t reserved;          // 20  : 0
  uint64_t totalFileSize;     // 24  : 文件总长
  uint64_t fileHash;          // 32  : 除本字段外全文件 FNV-1a 64
  uint64_t srcOff;            // 40  : 源指纹区偏移
  uint32_t srcCount;          // 48  : 固定 7
  uint32_t srcEntrySize;      // 52  : 48
  uint64_t strPoolOff;        // 56  : 字符串池偏移
  uint64_t strPoolSize;       // 64  : 字符串池字节数
  uint64_t lexOff;            // 72  : 词条表偏移
  uint64_t lexCount;          // 80  : 词条条数
  uint64_t idxKeyOff;         // 88  : 索引 key 表偏移
  uint64_t idxKeyCount;       // 96  : 索引 key 条数
  uint64_t idxValOff;         // 104 : 索引 value（id 扁平数组）偏移
  uint64_t idxValCount;       // 112 : 索引 value 条数
  uint64_t rankOff;           // 120 : 字频表偏移
  uint64_t rankCount;         // 128 : 字频条数
  uint64_t firstKeyOff;       // 136 : 首字索引 key 偏移
  uint64_t firstKeyCount;     // 144 : 首字索引 key 条数
  uint64_t firstValOff;       // 152 : 首字索引 id 偏移
  uint64_t firstValCount;     // 160 : 首字索引 id 条数
  char     reserved2[88];     // 168 : 补零到 256
};
struct SrcFingerprint {
  char     name[32];   // 源文件名（ASCII，含扩展名）
  uint64_t srcSize;    // 字节数
  uint64_t srcHash;    // FNV-1a 64
};
struct LexEntryOnDisk {
  uint32_t textOff;
  uint32_t textLen;
  uint32_t fullOff;
  uint32_t fullLen;
  int64_t  w;
  int32_t  type;
  uint32_t reserved;
};
struct IndexKeyOnDisk {
  uint32_t codeOff;
  uint32_t codeLen;
  uint32_t valOff;
  uint32_t valCount;
};
struct RankEntryOnDisk {
  uint32_t charOff;
  uint32_t charLen;
  int64_t  count;
};
#pragma pack(pop)
static_assert(sizeof(IdxHeader) == 256, "IdxHeader must be exactly 256 bytes");
static_assert(sizeof(SrcFingerprint) == 48, "SrcFingerprint must be exactly 48 bytes");
static_assert(sizeof(LexEntryOnDisk) == 32, "LexEntryOnDisk must be exactly 32 bytes");
static_assert(sizeof(IndexKeyOnDisk) == 16, "IndexKeyOnDisk must be exactly 16 bytes");
static_assert(sizeof(RankEntryOnDisk) == 16, "RankEntryOnDisk must be exactly 16 bytes");

// ── 审查 🟡5：排序模式的唯一分派 ──────────────────────────────────────────
// 放在头文件：候选后处理层（CandidatePolicy / applyCandidatePolicy）需要它做参数。
// 模式只在 abc_core.cpp::sortModeOf 判定，比较器只有一个入口（CandidateCmp）。
// 长码阈值取 5 音节：三段实输全部编码最大 4 音节（实测 SYL max=4），
// 阈值不会落在任何已验证的实输编码上。
enum class SortMode { kSingleSyllable, kLongCode, kAbbr, kDefault };

struct Candidate {
  std::string text;    // UTF-8 候选文本
  std::string hint;    // 编码/来源提示
  int type = 0;        // 0单字 1词语 2短句 3自定义 4符号 5笔形 6数字
  long long score = 0;
  // 动态优先等级（方案A）：用户词频 + 最近上屏词上下文。0=无，越大越靠前。
  // 只在同类型内部先于「词长 4>3>2>1」比较，不改动无上下文时的默认排序。
  int boost = 0;
};

struct Options {
  bool shuangpin = false;   // 双打模式
  bool pure_stroke = false; // 纯笔形模式（全数字）
  bool take_first = false;  // '[' 以词定字取首字
  bool take_last = false;   // ']' 以词定字取尾字
};

// 音形混合输入的一段：(拼音 + [笔形描述])
struct Segment {
  std::string py;      // 全拼 / 简拼 / 混拼
  std::string stroke;  // 1-8 数字，最多 6 位，可为空
};

// ── 候选后处理策略（Filter 层）─────────────────────────────────────────────
// 吸收清风 Rime 的优点：候选生成（pinyinCandidates）只负责产出候选，截断 /
// 保留策略由调用方用本结构体**显式声明**，集中在一处（applyCandidatePolicy）
// 实现。原先策略内嵌在候选生成函数末尾，改策略就要动生成代码，本轮两个
// 回归 bug（分组 merge 误用 seen、小 cap 调用点被放大）正源于此。
struct CandidatePolicy {
  // 每个字数分组（1/2/3/4/5 字）的保留上限。词库有 180+ 就 180，只有 N 条就 N 条。
  size_t groupCap = 180;
  // 总上限：SIZE_MAX = 不另设总上限（各组互不挤占，不丢词库词）；
  // 有限值 = 「取前 N 条」精简路径（如简拼+笔形补码打错的兜底 cap=9）。
  size_t totalCap = SIZE_MAX;
  // 单音节码单字优先 / 多音节码词组优先。
  bool singleSylFirst = false;
  // 用户词优先（清风 PreferUserPhrase）：把用户自造词/高频词提到最前。
  // 默认 false 以保持既有输出完全不变，需要时由调用方开启。
  bool userFirst = false;
  // false = 不做任何后处理（音形混拼预筛等中间产物按原样返回）。
  bool enabled = true;
};

// 候选后处理唯一入口：分组截断 / 总上限 / 合并顺序 / 用户词优先都在这里。
// pinyinCandidates 不再内嵌这些逻辑。
std::vector<Candidate> applyCandidatePolicy(const std::vector<Candidate>& in,
                                           const CandidatePolicy& pol,
                                           SortMode mode,
                                           const std::unordered_set<std::string>* userWords = nullptr);

class Engine {
 public:
  // 从 dataDir 加载 pinyin.tsv / strokes.tsv / words.tsv / sentences.tsv /
  // phrase_pinyin.tsv（多音字显式词组拼音）。
  // 审查 🔴3：缺 pinyin.tsv / words.tsv 时返回 false 并把文件名写进 err；
  // 引擎仍保留内置最小数据可用，但调用方必须能看见加载失败。
  bool load(const std::string& dir, std::string* err = nullptr);

  // 改动4A：二进制索引通路。load() = prepare() + (loadIndex() 或 finishFromTsv())。
  // 校验/解析失败时无损回退原 words.tsv 路径，候选结果与改动前逐项一致。
  // prepare() 只建内置兜底与全部小表（含词库行解析），不 addLex/buildIndex；
  // 平台层（改动4B）在 prepare() 后用 CreateFileMapping 映射视图调 loadIndexView()，
  // 失败再调 finishFromTsv()。Win32 代码只在 abc_tip.cpp，本层保持纯 ISO C++17。
  bool prepare(const std::string& dir, std::string* err = nullptr,
               bool parseLexRows = true);
  bool finishFromTsv(std::string* err = nullptr);
  bool loadIndex(const std::string& path, std::string* err = nullptr);
  bool loadIndexView(const char* base, size_t size, std::string* err = nullptr);
  // 构建期序列化：把当前 lex_/index_/charRank_/firstIndex_ 写成 abc.idx。
  bool saveIndex(const std::string& path, std::string* err = nullptr) const;
  // 构建期需要强制走 tsv 全量重建路径时使用（避免把旧 idx 当成源）。
  void setPreferIndex(bool prefer) { preferIndex_ = prefer; }
  bool lastLoadUsedIndex() const { return usedIndex_; }
  // 改动4B：平台层（abc_tip.cpp）把只读内存映射视图交给 load() 使用，
  // load() 内 loadIndex() 优先用它而非 readFile；视图必须在 load() 返回后才失效。
  // 这里只保存指针，不含任何 Win32 代码，abc_core 保持纯 ISO C++17。
  void setIndexView(const char* base, size_t size) { idxViewBase_ = base; idxViewSize_ = size; }
  void clearIndexView() { idxViewBase_ = nullptr; idxViewSize_ = 0; }
  // ── 照老方案改热频词加载（Tier0 热档索引 + 冷词后台分块补全）─────────────
  // 启动只同步索引 w>=阈值 的热词（Tier0，~115K key），冷词下标入队后台补；
  // 补完 coldDone_ 后 index_/charRank_/firstIndex_/lex_ 与全量 tsv 路径逐字段一致（0 diff）。
  void setHotThresholds(long long wordMin, long long sentMin) {
    hotWordMin_ = wordMin; hotSentMin_ = sentMin;
  }
  void loadColdChunk(size_t n, std::string* err = nullptr);   // 后台分块补全（持 mu_，可安全并发）
  size_t coldPending() const;        // 尚未补索引的冷词条数（load 后可查，用于诊断/probe）
  bool   coldDone() const { return coldDone_; }
  // ── 二轮热文件（2026-12-10）：data/tier0_hot.tsv 同步 Tier0，全量冷行后台补 ──────
  bool lastLoadUsedHotFile() const { return usingHotFile_; }  // 本次 load 是否走热文件快路
  void setAllowHotFile(bool allow) { allowHotFile_ = allow; } // 置 false 强制全量 tsv 回退路径
  // ── 锁饥饿可观测（2026-12-10 修复）─────────────────────────────────────────
  // convert() 入口等 mu_ 的最坏耗时（毫秒，跨线程累计峰值）。修复目标 <50ms。
  // 后台补全线程可在结束后读它确认前台未被饿死；probe 模拟 Typing 也读它取证。
  static double maxConvertLockWaitMs();
  static void   resetConvertLockWaitStats();

  std::vector<Candidate> convert(const std::string& raw, const Options& opt = Options()) const;
  // 最长前缀匹配（自动成词）：从码首找最长可完整消费的前缀，
  // 整串无解则逐位截短直到单字；matchedLen 返回命中前缀长度（0 = 无解）。
  std::vector<Candidate> convertLongest(const std::string& raw, const Options& opt,
                                        size_t* matchedLen) const;
  // 编码单元边界（升序，末位恒为码长）：拼音按音节、音形按「字母+紧随数字组」、
  // 纯笔形按每位数字切分。回退键据此按完整单元缩短待选段，不劈开音节。
  std::vector<size_t> segmentBounds(const std::string& code,
                                    const Options& opt = Options()) const;
  // 段候选：只取 code 前 segLen 个字符，并仅保留「完整消费该段全部编码」的
  // 候选（顺序与 convert 一致）。segLen 非法或无完整匹配候选时返回空。
  // 供「空格出段0候选 / 选词后余码续匹配 / 回退重算」统一使用。
  std::vector<Candidate> convertSegment(const std::string& code, size_t segLen,
                                        const Options& opt = Options()) const;
  std::vector<Segment> parseMixed(const std::string& code) const;
  // 逐字编码匹配：用 code 的前缀为 text 中每个汉字找出它消费的编码段
  // （每字优先全拼、退简拼首字母，多音字逐读音尝试，带回溯）。
  // 成功返回与 text 等长的编码段序列；配不上返回空 vector，
  // 调用方据此保证「汉字与字母编码一一对应」——剩余字母绝不静默丢弃。
  std::vector<std::string> matchCharCodes(const std::string& code, const std::string& text) const;
  // 候选实际从码首消费的长度（三种模式口径统一）：
  //   普通/音形 = matchCharCodes 段累加；双拼 = 解码后按 2 键/音节折算；
  //   纯笔形 = convert 只产出整串笔形码候选，视为消费整串。
  // 返回 0 表示候选不从码首消费（例如只匹配编码后半段）。
  size_t codeConsume(const std::string& code, const std::string& text,
                     const Options& opt = Options()) const;
  // 活动编码段长度（爸爸裁定 2026-11-16）：code 开头被「当前首选词组候选」经词库
  // 严格对照实际消费的字符数（全拼/简拼/混拼统一，音形码含数字补码）。
  // 首选未从开头匹配时（如 zss 的「试试」在尾），退回最长的开头前缀词组；再无则 1。
  // 编码窗据此把这段字母在基础字色上加深，其余字母保持原色。返回 0 表示无活动段。
  // opt 必须与候选生成用同一套（双拼/纯笔形），否则分段口径不一致会算错长度。
  size_t activeSegLen(const std::string& code, const Options& opt = Options()) const;
  std::vector<std::string> splitPinyin(const std::string& s) const;
  // 单音节码判定（爸爸第1/2条 2026-11-16）：编码只描述**一个**汉字——全拼单音节
  // （de/shi/sheng）、单字母（w/h）、双声母（sh/zh/ch）、音形单字（s2/z4/wu8）。
  // 这类码出全部候选、不截 180；多音节码仍守 180。TIP 用它判定「逐段重选态」是否
  // 只出当前段单音节候选（爸爸圈改 womenzai 的 我+menzai 情形前段=wo 即单音节）。
  bool isSingleSyllable(const std::string& code) const;
  std::vector<std::string> decodeShuangpin(const std::string& code) const;
  // hintPrefix 拼在数字前作候选提示：u 模式传 "u"（提示与输入一致），
    // 纯笔形模式传 ""（提示就是实际敲的数字，不误导成 u 前缀）。
    std::vector<Candidate> pureStroke(const std::string& digits,
                                     const char* hintPrefix = "u") const;
  std::vector<Candidate> symbols(const std::string& code) const;
  std::vector<Candidate> chineseNumber(const std::string& code, bool upper) const;

  // 强制记忆 / 词频 / 朦胧回忆
  bool addCustom(const std::string& code, const std::string& text, std::string* err = nullptr);
  void removeCustom(const std::string& code, const std::string& text);
  void record(const std::string& text);
  void resetFreq();
  void clearCustom();
  bool exportUser(const std::string& path) const;
  bool importUser(const std::string& path);
  // 用户数据落盘（词频 + 自造词）：设置存储路径、必要时写盘、按周衰减。
  // 审查 🔴1：设置窗口跑在独立线程，与 TIP 按键线程共享同一个 Engine 单例。
  // 锁放在 Engine 内部、覆盖全部 public 入口，调用方无需（也不会漏）加锁。
  // custom()/freq() 返回拷贝而不是引用：返回引用会在锁释放后被并发修改。
  void setUserStore(const std::string& path) {
    std::lock_guard<std::recursive_mutex> lk(mu_); userPath_ = path;
  }
  bool flushUser();                       // 仅在有改动时写盘
  void touchUser() {                      // 强制下次 flushUser 写盘（导入合并/清空后用）
    std::lock_guard<std::recursive_mutex> lk(mu_); dirty_ = true;
  }
  void decayFreq(double factor, long long cap);
  bool userDirty() const {
    std::lock_guard<std::recursive_mutex> lk(mu_); return dirty_;
  }
  std::unordered_map<std::string, std::vector<std::string>> custom() const {
    std::lock_guard<std::recursive_mutex> lk(mu_); return custom_;
  }
  std::unordered_map<std::string, long long> freq() const {
    std::lock_guard<std::recursive_mutex> lk(mu_); return freq_;
  }
  std::string lastCommit() const {
    std::lock_guard<std::recursive_mutex> lk(mu_); return last_;
  }
  size_t lexSize() const {
    std::lock_guard<std::recursive_mutex> lk(mu_); return lex_.size();
  }
  // W23：因缺读音被降级收录的词条数（首字读音兜底索引），供 TIP 层写诊断日志。
  size_t lexMissingPy() const {
    std::lock_guard<std::recursive_mutex> lk(mu_); return wordPyMissing_;
  }

 private:
  struct Lex {
    std::string text, full;
    std::vector<std::string> cs;   // 改动3：text 的 UTF-8 逐字分解，只算一次
    long long w = 0;
    int type = 0;
  };
  std::unordered_map<std::string, std::string> py2hz_, hz2py_, strokes_, phrasePy_;
  // 外部笔形表与内置智能 ABC 经典码口径不同时（如「果」87134 / 81734），
  // 保留内置码作为别名，两套码都能命中，不丢原程序行为。
  std::unordered_map<std::string, std::string> strokeAlias_;
  // 多音字的其它读音：词条/短句索引同时登记替代读音，避免「本地」只能按 bende 检索
  std::unordered_map<std::string, std::vector<std::string>> hz2pyAlt_;
  // 显式词组拼音切成的逐字音节，供 abbrVariants 生成正确的全拼/简拼/混拼索引
  std::unordered_map<std::string, std::vector<std::string>> phraseChars_;
  // ── 简码/模糊音规则表（吸收清风 Rime Spelling Algebra 的「规则数据化」）────
  // 由 data/rules.tsv 驱动，缺失时用内置默认（行为与无规则表完全一致）。
  // 行格式（# 开头为注释）：
  //   abbr2<TAB>sh        以 sh 开头的音节额外登记双字母简码；内置已含 sh/zh/ch，
  //                       规则表里的 abbr2 是**追加**，不会覆盖内置。
  //   fuzzy<TAB>an->ang  模糊音等价类，自动登记双向（打 an 可查 ang 的字，反之亦然）。
  std::unordered_set<std::string> abbr2_;
  std::unordered_map<std::string, std::vector<std::string>> fuzzy_;
  std::vector<Lex> lex_;
  std::unordered_map<std::string, std::vector<size_t>> index_;
  std::unordered_map<std::string, std::string> spIni_, spFin_;
  std::unordered_map<std::string, std::vector<std::string>> custom_;
  std::unordered_map<std::string, long long> freq_;
  // 字 → 出现在多少个词条里（数据驱动的常用度），用于单字候选排序。
  // 词典里没有单字词频，靠它把「的/大/地」排到「德/得」前面。
  std::unordered_map<std::string, long long> charRank_;
  // 方案A：最近上屏词窗口（最多 12 条），为同码词提供上下文加权。
  // 由 record() 维护，convert() 只读；不落盘，重启后自然清空。
  std::vector<std::string> recent_;
  // W26：recent_ 变化时预计算的掩码（bit i = recent_[i]）。
  // recentCharMask_：字 → 含该字的词位掩码；recentTextMask_：整词 → 词位掩码。
  // contextBoost 只做按位与/计数，不再为每条最近词构造 chars() vector。
  std::unordered_map<std::string, unsigned int> recentCharMask_;
  std::unordered_map<std::string, unsigned int> recentTextMask_;
  void rebuildRecentMasks();
  // W23：wordFull 为空（含未收录生僻读音）时降级收录的词条数
  size_t wordPyMissing_ = 0;
  // P2：convert 结果小缓存（同一编码 + 同一选项 + 数据未变时直接复用）。
  // gen_ 在词频/自造词/词库发生变化时 +1，缓存随之失效；activeSegLen 与
  // 编码窗刷新因此不再为同一编码重复跑整轮 convert。
  unsigned long long gen_ = 0;
  mutable unsigned long long cacheGen_ = ~0ull;
  mutable std::string cacheCode_;
  mutable bool cacheUpperI_ = false;
  mutable bool cacheSp_ = false, cacheTf_ = false, cacheTl_ = false, cachePs_ = false;
  mutable std::vector<Candidate> cacheOut_;
  // 首字 → 词条 id、读音 → 汉字：音形「词联想」只扫首字读音匹配的那几条，
  // 否则每次转换都要遍历整个词库（十万级），一次 40ms 卡手。
  std::unordered_map<std::string, std::vector<size_t>> firstIndex_;
  std::unordered_map<std::string, std::vector<std::string>> py2chars_;
  std::vector<std::string> syls_;
  mutable std::string last_;
  std::string userPath_;                  // 词频/自造词存储文件
  bool        dirty_ = false;             // 自上次写盘后是否有改动
  // 照老方案（2026-12-10）Tier0 热频词加载：默认 false -> load() 恒走 tsv 分档路径
  // （Tier0 同步建小 index_ + 冷词后台分块补全，首键 ~67ms，见 hotWordMin_/hotSentMin_）。
  // 翻回 true 即恢复「读 154MB abc.idx」旧快路（§2.4 项6 回退资产）；构建期 build_index/
  // verify_index 显式 setPreferIndex(...) 覆盖默认，不受此处影响。
  bool        preferIndex_ = false;
  bool        usedIndex_   = false;       // 上次 load 是否走了 idx 路径（验证工具用）
  // ── 热频词加载档位（照老方案：tsv 直接加载 + 词频切 Tier0，去 idx 4.38M map 物化）────
  // words/sentences 第 2 列词频阈值：w>=阈值 的词在 load() 同步索引（Tier0 热档），
  // 其余入 coldPending_ 队列由后台 loadColdChunk() 分块补索引。默认 5000/5000（A 档，
  // 12,676 条 → 派生 ~115K key），可由 settings.ini 覆盖；收紧/放宽均走配置不硬编码。
  long long   hotWordMin_  = 5000;
  long long   hotSentMin_  = 5000;
  // 后台分块补全：load() 后尚未建索引的冷词条 lex_ 下标队列（下标单调递增，分块不交叉）。
  // 仅 load 期间 + 后台补全程有效；补完 coldDone_ 后置空。
  std::vector<size_t>      coldPending_;
  size_t      coldCursor_  = 0;          // loadColdChunk 已消费到 coldPending_ 的位置
  bool        coldDone_    = false;      // 冷词补索引是否完成（probe/diff 判 0 diff 用）
  // ── 二轮热文件方案（2026-12-10）：load() 优先读 data/tier0_hot.tsv 做同步 Tier0 索引
  //    （首键几十 ms），全量 words/sentences.tsv 的冷行交给后台 loadColdChunk() 解析补全，
  //    补完 coldDone_ 后与全量 tsv 路径 0-diff。热文件缺失/损坏/阈值不匹配 -> 回退全量解析。
  bool   usingHotFile_  = false;         // 本次 load 是否走了热文件路径
  bool   allowHotFile_  = true;          // 置 false 强制全量 tsv 回退路径（diff 全量基准/回退验证用）
  // 已同步入 lex_ 的热词键 "type\x1Ftext"（后台判 全量行−热行；(text,type) 全库唯一，见 extract 工具）
  std::unordered_set<std::string> hotKeys_;
  // 后台待补冷行 = 全量 words/sentences 中「不在热文件」的行 + 「外部未收录」的内置 seed。
  // 热文件模式下 load() 同步只 addLex/indexOne 热行，这些冷行由 loadColdChunk() 分块补（0-diff 关键：
  // 补完 coldDone_ 后 lex_ 的 (text,type,w) 多重集与全量 tsv 路径逐条一致 -> 候选 0 diff）。
  // 首块时 loadColdChunk 一次性读全量 words/sentences 构造本向量（后台，不在首键同步路径），
  // 补完即 clear，不长期驻留（32 位 RAM 友好）。
  struct HotColdRow { std::string text; long long w; int type; };
  std::vector<HotColdRow>  coldRows_;
  size_t  coldRowCursor_   = 0;          // loadColdChunk 已消费的冷行位置
  bool    coldRowsBuilt_   = false;      // 冷行向量是否已构造（首块构造）
  const char* idxViewBase_ = nullptr;     // 平台层注入的只读 idx 映射视图（仅 load 期间有效）
  size_t      idxViewSize_ = 0;
  std::string dataDir_;                   // 当前 data 目录（loadIndex/verifySources 用）
  // prepare() 与 finishFromTsv()/buildIndex() 之间传递的已解析数据（仅 load 期间有效）。
  // 注意：LoadRow 必须先定义再被下面的 vector 成员引用（ owning 容器需完整类型）。
  struct LoadRow { std::string a, b; long long w = 0; int type = 0; };
  std::vector<LoadRow>     pendingRows_;
  std::vector<Lex>         pendingBuiltin_;
  std::vector<std::string> pendingMissing_;
  // 递归锁：flushUser -> exportUser、load -> splitPinyin 等 public 之间会互相调用。
  // 放在最后声明，成员销毁顺序上它最后释放。
  mutable std::recursive_mutex mu_;

  void seed();
  void rebuildSyllables();
  void rebuildHz2Py();
  std::string wordFull(const std::string& w) const;
  // 改动3：复用已算好的逐字分解，避免热循环里重复 chars() 堆分配。
  std::string wordFull(const std::string& w, const std::vector<std::string>& cs) const;
  bool strokeHit(const std::string& ch, const std::string& code) const;
  std::vector<std::string> abbrVariants(const std::string& w) const;
  // 改动3：复用传入 cs；无 cs 版本保留为薄包装，兼容其它调用点。
  std::vector<std::string> abbrVariants(const std::string& w, const std::vector<std::string>& cs) const;
  void addLex(const std::string& text, long long w, int type);
  void buildIndex();
  // 照老方案：把 buildIndex() 逐条循环体抽成单条索引器，Tier0（load 同步）与
  // loadColdChunk（后台补全）共用，保证分块增量合并与全量 buildIndex 逐字段等价。
  void indexOne(size_t i);
  // 二轮热文件（2026-12-10）：读 data/tier0_hot.tsv 建同步 Tier0 索引。成功返回 true 并置
  // usingHotFile_；缺失/损坏/阈值不匹配返回 false（load() 据此回退全量 tsv 解析路径，不报错）。
  bool tryHotFile(std::string* err);
  // 后台一次性构造「全量行−热行」的冷行向量 coldRows_（读全量 words/sentences.tsv，跳过已在
  // hotKeys_ 的热行，追加外部未收录的内置 seed）。仅热文件模式、loadColdChunk 首块调用（后台，
  // 不在首键同步路径）。口径与全量 finishFromTsv 的 builtin/extText 去重逐条一致 -> 补完 0 diff。
  // 锁饥饿修复（2026-12-10）：读文件 + 构造 46.8 万行这段在**不持 mu_** 下完成（进局部向量），
  // 仅最后一步短暂持锁 swap 进 coldRows_，避免秒级霸锁饿死前台 convert。
  void buildHotColdRows(std::string* err);
  // 改动4：tsv 路径（可强制，供构建期生成 idx）；idx 解析与校验。
  void loadWordsTsAndBuild(const std::vector<LoadRow>& rows,
                           const std::vector<Lex>& builtinLex);
  bool verifySources(const IdxHeader& hdr, const SrcFingerprint* fps,
                     const std::string& dir) const;
  bool rebuildFromIdx(const char* base, size_t size, std::string* err);
  void rebuildPy2chars();
  // prefilter 非空时（音形混拼用），生成阶段就按笔形码预过滤词条，
  // 只放行返回 true 的文本：避免先无界放大候选源再逐条做逐字 DFS（审查 🟡7）。
  // 传 nullptr 时行为与原来完全一致。
  // policy 承载截断/保留策略（Filter 层）；本函数只生成候选，不再内嵌截断。
  // P1：sylHint 非空时直接复用调用方已算好的 splitPinyin(plain)，
  // 不再在函数内重复切分（convert 一次调用只切一次音节）。
  std::vector<Candidate> pinyinCandidates(
      const std::string& code, const CandidatePolicy& policy,
      const std::function<bool(const std::string&)>* prefilter = nullptr,
      const std::vector<std::string>* sylHint = nullptr) const;
  std::vector<Candidate> mixedCandidates(const std::string& code, const std::vector<Segment>& segs) const;
  // 方案B：简拼 + 尾部笔形补码（ld7 / js7），只从词库全量索引里精确定位。
  std::vector<Candidate> abbrStrokeCandidates(const std::string& abbr, const std::string& stroke) const;
  // 方案A：用户词频 + 最近上屏词共字，得出动态优先等级 0~6。
  int contextBoost(const std::string& text) const;
  // 单字母输入（d / j / x…）：只出以该字母开头的音节里的高频单字，不出词组。
  std::vector<Candidate> singleLetterCandidates(const std::string& code) const;
  void pushCandidate(std::vector<Candidate>& out, std::unordered_map<std::string, int>& seen,
                     const std::string& text, const std::string& hint, int type, long long base) const;
};

}  // namespace abc
