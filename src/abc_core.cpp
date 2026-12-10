#include "abc_core.h"
#ifdef _WIN32
#include <windows.h>   // MultiByteToWideChar：修正 UTF-8 中文路径在窄 ifstream 下打不开
#endif
#include <algorithm>
#include <fstream>
#include <sstream>
#include <cctype>
#include <functional>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstring>   // 改动4：磁盘结构 memcpy / memset / strlen
#include <atomic>
#include <chrono>
#include <thread>

namespace abc {
namespace {

// 锁饥饿可观测：convert() 入口等 mu_ 的最坏毫秒数（跨线程峰值，atomic 无锁更新）。
// 修复后目标 <50ms；probe 模拟 Typing 读它取证。
std::atomic<double> g_maxConvertLockWaitMs{0.0};
void noteConvertLockWait(double ms) {
  double cur = g_maxConvertLockWaitMs.load(std::memory_order_relaxed);
  while (ms > cur &&
         !g_maxConvertLockWaitMs.compare_exchange_weak(cur, ms, std::memory_order_relaxed)) {}
}

// 前台入口锁计时器：测量「因 mu_ 被后台占而争用等待」的时间（不是持锁时长、也不是
// 线程被 OS 调度挂起的时间），用于验证后台补全期间前台候选框不被饿死。
// 实现要点：先 try_lock()，成功即 0 等待直接返回（此时即便线程曾被调度挂起也**不**
// 算等锁——那是调度延迟，不是锁争用，实测会把峰值虚高到数百 ms）；只有 try_lock
// 失败（锁真被别人持有）才计时并阻塞 lock()。recursive_mutex 重入时 try_lock 成功，
// 不会虚增峰值。
class TimedLock {
 public:
  explicit TimedLock(std::recursive_mutex& m) : m_(m) {
    if (m_.try_lock()) { held_ = true; return; }   // 锁空闲/重入：零等待
    const auto t0 = std::chrono::steady_clock::now();
    m_.lock();                                     // 真正争用：阻塞至锁释放
    const double ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    noteConvertLockWait(ms);
    held_ = true;
  }
  ~TimedLock() { if (held_) m_.unlock(); }
  TimedLock(const TimedLock&) = delete;
  TimedLock& operator=(const TimedLock&) = delete;
 private:
  std::recursive_mutex& m_;
  bool held_ = false;
};

size_t clen(unsigned char c) {
  if (c < 0x80) return 1;
  if ((c >> 5) == 0x6) return 2;
  if ((c >> 4) == 0xE) return 3;
  if ((c >> 3) == 0x1E) return 4;
  return 1;
}
std::vector<std::string> chars(const std::string& s) {
  std::vector<std::string> v;
  for (size_t i = 0; i < s.size();) {
    size_t n = clen((unsigned char)s[i]);
    if (i + n > s.size()) n = 1;
    v.push_back(s.substr(i, n));
    i += n;
  }
  return v;
}
// 与 chars(s).size() 完全等价，但不为每个字符分配 std::string / vector。
// 排序比较器一次 nth_element / std::sort 会做数千次词长比较，用它可以避免
// 热路径上的临时对象分配（审查 🟡7 的性能收尾，不改变任何排序结果）。
size_t charCount(const std::string& s) {
  size_t n = 0;
  for (size_t i = 0; i < s.size();) {
    size_t l = clen((unsigned char)s[i]);
    if (i + l > s.size()) l = 1;
    i += l;
    ++n;
  }
  return n;
}
std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\r' || s[a] == '\t' || s[a] == '\n')) ++a;
  while (b > a && (s[b-1] == ' ' || s[b-1] == '\r' || s[b-1] == '\t' || s[b-1] == '\n')) --b;
  return s.substr(a, b - a);
}
std::vector<std::string> tsv(const std::string& line) {
  std::vector<std::string> v;
  size_t p = 0;
  for (;;) {
    size_t q = line.find('\t', p);
    if (q == std::string::npos) { v.push_back(trim(line.substr(p))); break; }
    v.push_back(trim(line.substr(p, q - p)));
    p = q + 1;
  }
  return v;
}
bool sw(const std::string& a, const std::string& b) {
  return a.size() >= b.size() && a.compare(0, b.size(), b) == 0;
}
// 用户词库是 TSV：字段里的制表符/换行/反斜杠必须转义，否则导出再导入会
// 把一列切成两列，词频被 stoll 解析失败、自造词被截断（审查 🔴4 实测数据损坏）。
// 只识别 \\ \t \n \r 四个序列，其它「\x」原样保留，兼容旧版未转义文件。
std::string escapeField(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 8);
  for (char c : s) {
    if (c == '\\') o += "\\\\";
    else if (c == '\t') o += "\\t";
    else if (c == '\n') o += "\\n";
    else if (c == '\r') o += "\\r";
    else o += c;
  }
  return o;
}
std::string unescapeField(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '\\' || i + 1 >= s.size()) { o += s[i]; continue; }
    const char n = s[i + 1];
    if (n == 't') { o += '\t'; ++i; }
    else if (n == 'n') { o += '\n'; ++i; }
    else if (n == 'r') { o += '\r'; ++i; }
    else if (n == '\\') { o += '\\'; ++i; }
    else o += s[i];           // 未知转义：保留原字符，旧文件不受影响
  }
  return o;
}
bool isStrokeDigit(char c) { return c >= '1' && c <= '8'; }
// 方案B：拆出「简拼字母串 + 尾部 1~2 位笔形补码」，如 ld7 / js7 / zz1。
// 只认纯字母前缀 + 纯笔形数字结尾；中间夹数字的逐字音形码（j7s1 / d8n3 / c3c）
// 不在这里处理，继续走原有 mixedCandidates + strict 通路。
bool splitAbbrStroke(const std::string& code, std::string& abbr, std::string& stroke) {
  size_t i = code.size();
  while (i > 0 && isStrokeDigit(code[i - 1])) --i;
  const size_t n = code.size() - i;
  if (n < 1 || n > 2 || i < 2 || i > 6) return false;
  abbr = code.substr(0, i);
  stroke = code.substr(i);
  for (char c : abbr) if (c < 'a' || c > 'z') return false;
  return true;
}
bool allDigits(const std::string& s) {
  if (s.empty()) return false;
  for (char c : s) if (!isStrokeDigit(c)) return false;
  return true;
}
// 编码模式判定（三分法，见 Engine::convert）：
//   ① 首字符是字母、整串里出现过数字  -> 整条编码按「音形混拼」处理
//   ② 整串只有字母                    -> 按「全拼 / 简拼 / 混拼」处理
//   ③ 整串只有数字                    -> 根本不是编码，原样当数字输入
bool anyDigit(const std::string& s) {
  for (char c : s) if (c >= '0' && c <= '9') return true;
  return false;
}
bool onlyDigits(const std::string& s) {
  if (s.empty()) return false;
  for (char c : s) if (c < '0' || c > '9') return false;
  return true;
}
std::string lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

// ── 审查 🟡5：排序模式的唯一分派 ──────────────────────────────────────────
// 旧实现 pinyinCandidates 中间排一次、convert 末尾又用另一套比较器推翻，
// 「最后谁说了算」要猜两次。现在模式只在 sortModeOf 定义，比较器只有一个入口
// （candidateLess，见下方三套底层比较器之后）；截断预筛与最终排序都调用它。
// 长码阈值取 5 音节：三段实输全部编码最大 4 音节（实测 SYL max=4），
// 阈值不会落在任何已验证的实输编码上。
// SortMode 枚举已上移到 abc_core.h（候选后处理层需要它做参数）。
// 逐字简拼/混拼整串判定（爸爸裁定 2026-11-15）：纯小写字母、≥2 字符（每个字符
// 当作一个字声母首字母，如 wmzss、womenss）。全拼码（women 切得出音节）由
// sortModeOf 的 sylCount>0 拦下，走既有路径，不受影响。
static bool isAbbrLetters(const std::string& s) {
  if (s.size() < 2) return false;
  for (char c : s)
    if (c < 'a' || c > 'z') return false;
  return true;
}
static SortMode sortModeOf(const std::string& code, size_t sylCount) {
  if (code.size() <= 1 || sylCount == 1) return SortMode::kSingleSyllable;
  if (sylCount == 0 && isAbbrLetters(code)) return SortMode::kAbbr;   // 逐字简拼/混拼整串
  if (sylCount >= 5) return SortMode::kLongCode;
  return SortMode::kDefault;
}

// 单音节码判定（爸爸第1条 2026-11-16）：编码只描述**一个**汉字——全拼单音节
// （de/shi/sheng）、单字母（w/h）、双声母（sh/zh/ch）、音形单字（s2/z4/wu8）。
// 这类码出**全部**候选、不受 180 上限截断；多音节码（词/短句：women/wmzss/lc）
// 仍守 180。音形单字候选极少（笔形精确锁定单字，实测 <180），本判定主要覆盖
// 随词库扩展可能 >180 的全拼单音节 / 单字母 / 双声母三类。
static bool isSingleSyllableRaw(const std::string& code, size_t sylCount) {
  if (code.size() <= 1) return true;                       // 单字母 w/h
  if (sylCount == 1) return true;                          // 全拼单音节 de/shi/sheng
  if (code.size() == 2 &&
      (sw(code, "sh") || sw(code, "zh") || sw(code, "ch")))
    return true;                                           // 双声母 sh/zh/ch
  return false;
}

// 成员版单音节判定（Engine::isSingleSyllable）定义在匿名命名空间闭合之后
// （成员函数不能在匿名命名空间内定义）；此处只保留上面的 Raw 口径。

// 现代汉语常用字频序（前 200 字）。词库没有单字词频，用这张小表给单字候选定序，
// 让 de 的首位是「的」而不是「德」。
const char* kFreqOrder =
    "的一是了我不人在他有这上们来到时大地为子中你说生国年着就那和要她出也得里后自以会家可下而过天去能"
    "对小多然于心学么之都好看起发当没成只如事把还用第样道想作种开美总从无情己面最女但现前些所同日手又"
    "行意动方期它头经长儿回位分爱老因很给名法间斯知世什两次使身者被高已亲其进此话常与活正感红";
// 红 不在前 161 个常用字之列，但它远比前 200 表的许多字都常用（词条中约 2000 次），
// 必须入表，否则 h 的单字母候选里见不到红、打 hty 也镇不住红太阳。
// 审查 💭12：不再假定「一个汉字恒为 3 字节」。启动时按 UTF-8 字符边界把字频表
// 切成字符 -> 名次，之后查询是 O(1) 哈希查找：
//   · 3 字节常用字名次与原实现逐字一致；
//   · 4 字节字符（扩展区汉字等）也能作为完整字符参与比对，未来扩表直接生效，
//     查不到则安全返回 -1，不会把后续字节误当成表里的另一个字；
//   · 比原来「每个候选跑 200 次变长 compare」更快，避免热路径被放大。
int freqRankOf(const std::string& ch) {
  static const std::unordered_map<std::string, int> rank = [] {
    std::unordered_map<std::string, int> m;
    const std::string tbl(kFreqOrder);
    int idx = 0;
    for (size_t p = 0; p < tbl.size();) {
      size_t n = clen((unsigned char)tbl[p]);
      if (p + n > tbl.size()) n = 1;      // 截断的坏字节按单字节处理，与 chars() 一致
      m.emplace(tbl.substr(p, n), idx++);
      p += n;
    }
    return m;
  }();
  if (ch.empty()) return -1;
  auto it = rank.find(ch);
  return it == rank.end() ? -1 : it->second;
}
// 字频加成：名次越前分越高，200 名外为 0
long long freqBonus(const std::string& ch) {
  const int r = freqRankOf(ch);
  if (r < 0) return 0;
  const long long b = 190 - (long long)r;
  return b > 0 ? b : 0;
}
const char* kSmall[] = {"〇","一","二","三","四","五","六","七","八","九"};
const char* kBig[]   = {"零","壹","贰","叁","肆","伍","陆","柒","捌","玖"};
const char* kPages[] = {
  "，。、；：？！……——《》〈〉（）【】「」『』“”‘’",
  "①②③④⑤⑥⑦⑧⑨⑩⑴⑵⑶⑷⑸ⅠⅡⅢⅣⅤ",
  "＋－×÷＝≠≈≡＜＞≤≥±∑∏√∞",
  "¥$€£¢￥％‰℃℉㎏㎎㎝㎜㎞㎡",
  "←→↑↓↔↕↖↗↘↙⇐⇒⇑⇓⇔",
  "○●◎⊙△▲□■◇◆☆★▽▼",
  "αβγδεζηθικλμνξπρστυφχψω",
  "āáǎàōóǒòēéěèīíǐìūúǔùǖǘǚǜü",
  "※§¶†‡‥…‧‰‱％㊣⊙⊕⊗⊥∥∠"
};
bool readFile(const std::string& path, std::string& out) {
#ifdef _WIN32
  // 路径入参为 UTF-8。Windows 下 std::ifstream 的窄路径重载走 ANSI(GBK) 转换，
  // 中文目录名（如“智能ABC输入法-v2”）会被误码导致找不到文件——表现为
  // “词库存在却读不到、降级成内置 20 条、打不出字”。先转 UTF-16 用宽路径打开。
  {
    int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), (int)path.size(), nullptr, 0);
    if (n > 0) {
      std::wstring w((size_t)n, L'\0');
      MultiByteToWideChar(CP_UTF8, 0, path.c_str(), (int)path.size(), &w[0], n);
      std::ifstream f(w.c_str(), std::ios::binary);
      if (f) { std::ostringstream ss; ss << f.rdbuf(); out = ss.str(); return true; }
      return false;  // 路径已是 UTF-8，宽路径打不开即真不存在，不用 ANSI 再试以免误判
    }
  }
#endif
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss; ss << f.rdbuf(); out = ss.str(); return true;
}

// ── 改动4：二进制写文件（UTF-8 路径 -> 宽路径，与 readFile 对称）──────────
bool writeFileBin(const std::string& path, const char* data, size_t n) {
#ifdef _WIN32
  {
    int m = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), (int)path.size(), nullptr, 0);
    if (m > 0) {
      std::wstring w((size_t)m, L'\0');
      MultiByteToWideChar(CP_UTF8, 0, path.c_str(), (int)path.size(), &w[0], m);
      std::ofstream f(w.c_str(), std::ios::binary | std::ios::trunc);
      if (!f) return false;
      f.write(data, (std::streamsize)n);
      return f.good();
    }
  }
#endif
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) return false;
  f.write(data, (std::streamsize)n);
  return f.good();
}

// ── 改动4：FNV-1a 64（abc.idx fileHash 与源指纹共用同一实现）──────────────
// 工具与运行时共用：都调用本处 saveIndex/verifySources，不另写一份。
constexpr uint64_t kFnvBasis = 14695981039346656037ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;
uint64_t fnv1aUpdate(uint64_t h, const char* p, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    h ^= static_cast<unsigned char>(p[i]);
    h *= kFnvPrime;
  }
  return h;
}
uint64_t fnv1a64(const char* p, size_t n) { return fnv1aUpdate(kFnvBasis, p, n); }
uint64_t fnv1a64(const std::string& s) { return fnv1a64(s.data(), s.size()); }
// 整文件 hash：跳过 fileHash 字段本身（header 偏移 32 起 8 字节），分段续算。
uint64_t idxFileHash(const char* base, size_t size) {
  if (size < 40) return kFnvBasis;
  uint64_t h = fnv1aUpdate(kFnvBasis, base, 32);
  return fnv1aUpdate(h, base + 40, size - 40);
}

// 7 个固定核对的源文件（顺序稳定，写入指纹表与校验共用）。
const char* const kSrcNames[7] = {
  "pinyin.tsv", "strokes.tsv", "words.tsv", "sentences.tsv",
  "phrase_pinyin.tsv", "rules.tsv", "shuangpin.tsv"
};

std::string stripBom(const std::string& s) {
  if (s.size() >= 3 && (unsigned char)s[0] == 0xEF &&
      (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) return s.substr(3);
  return s;
}
std::vector<std::string> linesOf(const std::string& s) {
  std::vector<std::string> v;
  std::istringstream is(s);
  std::string line;
  while (std::getline(is, line)) {
    if (v.empty()) line = stripBom(line);  // 只读数据源可能带 UTF-8 BOM，剥掉首行
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (!line.empty()) v.push_back(line);
  }
  return v;
}

// 智能 ABC 双打键位（南京大学双拼A版基准；v1.8.3 旧表 v=zh/i=ch/u=sh 与引导键
// v/i/u 全冲突，判定为错误，已废弃。新表：特殊声母 zh=A ch=E sh=V，零声母=o，
// 普通声母/韵母=同名（decodeShuangpin 用 fallback 处理，故 ini 只列特殊声母、
// fin 列全部多字韵母；值里 ü 一律用 v，与词库 pinyin.tsv 一致）。可被
// data/shuangpin.tsv 覆盖（Engine::load 读，爸爸核对真机可改 tsv 不重编译）。
struct Pair { const char* k; const char* v; };
const Pair kIni[] = {
  {"a","zh"},{"e","ch"},{"v","sh"}   // 三个特殊声母；普通声母走 fallback=同名
};
const Pair kFin[] = {
  {"a","a"},{"b","ou"},{"c","in/uai"},{"d","ia/ua"},{"e","e"},
  {"f","en"},{"g","eng"},{"h","ang"},{"i","i"},{"j","an"},{"k","ao"},
  {"l","ai"},{"m","ui/ve"},{"n","un/vn"},{"o","uo/o"},{"p","uan"},
  {"q","ei"},{"r","iu/er"},{"s","ong/iong"},{"t","iang/uang"},{"u","u"},
  {"v","v"},{"w","ian"},{"x","ie"},{"y","ing"},{"z","iao"}
};

}  // namespace

// 成员版单音节判定（爸爸第1/2条 2026-11-16）：给 TIP「逐段重选态」用。
// 比纯字母口径多覆盖音形单字（s2/z4/wu8：带笔形数字、splitPinyin 切不出音节）：
// 音形解析成「恰好 1 段、且该段拼音部分切不出多音节」即单字。纯字母码走 Raw 口径。
// 定义放匿名命名空间闭合之后（成员函数不能在匿名命名空间内定义）。
bool Engine::isSingleSyllable(const std::string& code) const {
  const std::string lc = lower(code);
  if (!anyDigit(lc)) {
    return isSingleSyllableRaw(lc, splitPinyin(lc).size());
  }
  // 音形码：解析成段，恰好 1 段且该段拼音部分切不出多音节 = 单字（如 wu8/s2/z4）。
  const std::vector<Segment> segs = parseMixed(lc);
  if (segs.size() != 1) return false;
  return splitPinyin(segs[0].py).size() <= 1;
}

void Engine::seed() {
  // W24：seed 统一清空动态容器，二次 load（如运行时重建索引）不再叠加
  // 上一次的内置词与旧双拼表。下面的填充会重新写入。
  lex_.clear();
  spIni_.clear();
  spFin_.clear();
  // 简码规则内置默认（吸收清风 Spelling Algebra 的「规则数据化」）：
  // zh/ch/sh 双字母声母额外登记双字母简码。data/rules.tsv 只能**追加**，
  // 不会覆盖内置规则；规则表缺失时行为与内置完全一致。
  abbr2_ = {"sh", "zh", "ch"};
  fuzzy_.clear();
  py2hz_ = {
    {"a",""}, {"ai","爱哀挨碍"}, {"b",""}, {"bei","呗唄"}, {"bi","臂賁贲"}, {"bo","伯剝剥勃哱"}, {"bu","簿"}, {"c",""}, {"cao","艹"}, {"ch",""},
    {"chai","拆"}, {"chan","掺摲"}, {"chang","长常场厂唱畅"}, {"che","屮"}, {"cheng","成城程称承乘偁爯称稱"}, {"chi","尺"}, {"chuo","惙綽绰"}, {"cuo","髊"},
    {"d",""}, {"dan","单單惮憚疸"}, {"dang","鐺铛"}, {"de","的地得德"}, {"di","地嶳底慸柢棣"}, {"dian","点电店典殿"}, {"diao","扚殦"}, {"die","嵽"},
    {"du","毒渎瀆读"}, {"dui","嵟"}, {"dun","敦蹲頓顿"}, {"duo","仛"}, {"e","屵"}, {"f",""}, {"fa","发法罚乏"}, {"fan","籓蕃"}, {"fang","枋"},
    {"fen","份玢"}, {"fu","佛拂捬畐砩笰艴鶝"}, {"g",""}, {"ge","胳"}, {"geng","亙"}, {"gong","工公共功供篢"}, {"gu","扢頋"}, {"guai","箉"}, {"guang","侊广"},
    {"gun","璭"}, {"guo","国过果锅裹咼掴"}, {"h",""}, {"ha","丷蛤"}, {"hai","胲"}, {"han","厈屽嵅"}, {"hang","夯"}, {"hao","好号毫豪"}, {"he","佫合呵颌"},
    {"heng","桁"}, {"hong","硔紅红銾"}, {"hu","抇摢箎隺"}, {"hua","磆"}, {"huan","换环欢缓幻"}, {"huang","潢"}, {"hui","隳"}, {"huo","捇灬砉豁"},
    {"i",""}, {"j",""}, {"ji","机基计记及级即几集鸡峜雦鮆"}, {"jia","夹夾戛賈贾"}, {"jian","见件间建检简侟"}, {"jiao","剿摷"}, {"jie","尐拮芥颉魝"}, {"jin","金今进近紧仅矜"},
    {"jing","丼净凈淨燞颈"}, {"jiong","炅"}, {"jiu","摎"}, {"ju","局据举具句居句拘捄據焣苴"}, {"juan","鵑"}, {"jue","嚼嶡殌爝覺觉镼"}, {"k",""}, {"ka","咖"},
    {"kai","嘅楷"}, {"kan","槛檻"}, {"kang","亢扛摃"}, {"ke","峇嵑嶱搕痾苛"}, {"keng","吭"}, {"ku","崫"}, {"kua","挎"}, {"kuan","窾"}, {"kui","傀匮匱欳殨溃潰蒉"},
    {"kun","尡貇"}, {"kuo","括挄"}, {"l",""}, {"lan","礷"}, {"le","乐扐樂竻饹"}, {"lei","勒嘞肋"}, {"li","樆疠癘隸"}, {"liao","潦"}, {"lie","峢擸"},
    {"lin","啉"}, {"ling","崚"}, {"long","屸"}, {"lu","璷碌陆露"}, {"lun","綸纶"}, {"luo","落罗络洛捋砢絡络落"}, {"lv","侣侶儢勴吕呂寽屡屢履嵂律慮旅榈櫚氯滤濾率稆箻綠縷绿缕膂膐藘虑褛褸鋁鑢铝閭闾馿驢驴"},
    {"m",""}, {"mang","尨"}, {"mao","毜毝"}, {"me","么麽"}, {"mei","攟"}, {"men","玣"}, {"mi","宓泌祕秘糜谜"}, {"mian","俛絻臱黾"}, {"min","民敏湣碈"},
    {"ming","蓂"}, {"mo","抹摩麿"}, {"mou","繆缪鉾"}, {"n",""}, {"nan","南"}, {"nao","脑闹恼憹淖碙"}, {"ne","抐"}, {"nei","内"}, {"neng","能"},
    {"ni","你尼泥拟儗屰袮"}, {"niao","鳥"}, {"nong","弄"}, {"nu","搙"}, {"nv","女恧衂衄钕"}, {"o","哦"}, {"p",""}, {"pa","皅"}, {"pai","箄"},
    {"pang","旁沗胖髈"}, {"pao","刨炮铇麃"}, {"pei","笩"}, {"pen","噴"}, {"peng","堋彭挷搒"}, {"pi","崥抷揊擗毞淠睥笓簲紕纰芘辟"}, {"piao","僄磦篻"}, {"pin","品拼贫频琕頻频"},
    {"ping","屏泙苹蘋"}, {"po","奤桲泊迫酦"}, {"pou","抙捊箁"}, {"pu","巬巭抪曝朴瀑脯"}, {"q",""}, {"qi","其奇岂帺摖期礘豈齐"}, {"qian","乾傔凵堑塹婜嵌揵摼浅雃"},
    {"qiang","丬強强抢搶玱篬羟"}, {"qiao","喬嵪撽"}, {"qie","且倿藒"}, {"qing","情请清青轻晴掅擏殑殸箐"}, {"qiong","璚"}, {"qu","匷区區岨朐渠竘螶趋趣趨"}, {"quan","圈弮惓"},
    {"que","硞碻礐雀"}, {"r",""}, {"rao","桡橈"}, {"ren","人任认忍恁"}, {"rong","搑髶"}, {"rou","厹"}, {"ru","入如儒"}, {"ruan","软耎"}, {"ruo","捼若"},
    {"s",""}, {"sai","揌"}, {"san","三散伞"}, {"se","琗"}, {"sen","篸"}, {"sh",""}, {"sha","刹剎帹"}, {"shan","幓杉膻"}, {"shang","仩裳"},
    {"shao","少烧稍哨绍梢芍"}, {"she","摄摵攝"}, {"shen","抌沈"}, {"sheng","盛"}, {"shi","是时实事市式使十石识始势试崼拾石籭适適酾"}, {"shu","书数术树输属侸橾熟跾"}, {"shuai","衰"},
    {"shui","瞓"}, {"shuo","硕碩箾說说"}, {"si","似俟厶思"}, {"song","捒"}, {"sou","摗"}, {"suan","算酸"}, {"sui","浽隋"}, {"suo","惢縮缩髿"}, {"t",""},
    {"ta","她沓跶"}, {"tai","箈駘"}, {"tan","撢覃醈"}, {"tang","倘嵣帑樘汤淌湯"}, {"tao","夲梼"}, {"te","貣"}, {"ti","提揥珶碮"}, {"tian","捵搷靦"},
    {"tiao","跳铫"}, {"tie","僣呫鴩"}, {"ting","町铤"}, {"tong","同通统痛"}, {"tou","殕鈄"}, {"tu","捈"}, {"tuan","剬"}, {"tun","呑"}, {"tuo","侻媠扡挩捝沲馱駄驮"},
    {"u",""}, {"v",""}, {"w",""}, {"wa","聉"}, {"wan","万"}, {"wang","王网往望忘迋"}, {"wang2",""}, {"wei","囗硊硙霻"}, {"wen","汶砇"}, {"wo","我握窝卧倭捰斡涡渦"},
    {"wu","吴无五务武午舞误屋伆唔敄无芴"}, {"x",""}, {"xi","西系细希习洗喜吸戏咥恓戏戯戱戲滊系繫郗雟"}, {"xia","吓嚇搳磍笚虾蝦"}, {"xian","先现线显险限县攕纤莶铦閒"}, {"xiang","巷瓨"},
    {"xiao","嚣撨校"}, {"xie","些劦嶰挟挾焎猲瑎"}, {"xin","信馸"}, {"xing","行"}, {"xu","嘘噓戌揟许"}, {"xuan","玹琁"}, {"xue","削烕血觷"}, {"xun","荨駨"},
    {"y",""}, {"ya","吖啞軋轧"}, {"yan","偣夵掞腌醶"}, {"yang","仰崵氜羊"}, {"yao","抭"}, {"ye","叶擖殗"}, {"yi","仡佁佚埶媐欹泆疑眙睪詒诒軼遗醳阝飴"}, {"yin","因音引印银吲歅殷珢龂龈"},
    {"ying","巆攚"}, {"yong","傛涌硧"}, {"you","尢斿牗羐"}, {"yu","俞峿愉扜於矞禺育铻"}, {"yuan","垸夗箢蚖"}, {"yue","箹約约"}, {"yun","熨玧縕缊耺韫"}, {"z",""},
    {"za","磼"}, {"zan","偺咱撍攒攢"}, {"zao","喿璅"}, {"ze","伬泽澤"}, {"zh",""}, {"zha","喳扎搩柵栅楂甴皻紥迊"}, {"zhan","站展占战崭嶃嶄嶦拃粘辗鳣"}, {"zhang","张章掌涨丈"},
    {"zhao","佋召啁箌"}, {"zhe","厇啫折着"}, {"zhen","籈"}, {"zheng","正整证争政幀掟揁撜氶"}, {"zhi","之知只直支值制纸指治质职志乿傂厔峙崻扻抧搱擿枝殖疐聁臸豸鉄馶"}, {"zhong","中种重众终偅种重"},
    {"zhou","粥"}, {"zhu","助朱竺苧著霔"}, {"zhuai","拽"}, {"zhuan","转"}, {"zhui","椎硾笍追隹"}, {"zhun","肫"}, {"zhuo","叕濯篧"}, {"zi","子自字资仔兹呰啙"},
    {"zong","揔碂綜综"}, {"zou","掫楱"}, {"zu","傶卒崒珇"}, {"zuan","揝"}, {"zuo","做作左坐座怍琢"}
  };
  // 单字母/空条目只是简拼切分辅助，不产生候选
  for (auto it = py2hz_.begin(); it != py2hz_.end();) {
    if (it->second.empty()) it = py2hz_.erase(it); else ++it;
  }
  strokes_ = {
    {"吴","8"},{"长","3164"},{"城","71135"},{"王","171"},{"电","816"},{"果","87134"},
    {"中","82"},{"石","138"},{"的","3"},{"实","44"},{"现","11"},{"希","34"},
    {"望","41"},{"计","42"},{"算","314"},{"机","1234"},{"你","32"},{"好","53"},
    {"张","515"},{"三","111"},{"我","312"},{"爱","34"},{"脑","3514"},{"簪","314163"},
    {"情","42"},{"吴","8"}
  };
  rebuildHz2Py();  // wordFull 依赖 hz2py_，必须先于 addLex
  const char* lex1[] = {"计算机","长城","实现","电脑","你好","战争","喜欢","希望",
                        "中国","人民","工作","智能","拼音","输入法","软件","网络",
                        "数据","系统","程序","状态","候选","编码","词库"};
  const char* lex2[] = {"我爱你","我爱中国","今天天气很好","请输入拼音"};
  for (const char* w : lex1) addLex(w, 100, 1);
  for (const char* w : lex2) addLex(w, 80, 2);
  for (const Pair& p : kIni) spIni_[p.k] = p.v;
  for (const Pair& p : kFin) spFin_[p.k] = p.v;
  rebuildSyllables();
  buildIndex();
}

void Engine::rebuildHz2Py() {
  hz2py_.clear();
  // W22：unordered_map 的迭代序跨进程/跨标准库不确定，多音字的主读音会随
  // 哈希序漂移（同一份词库两次启动得到不同读音，索引键随之不同）。
  // 改为按音节字典序**固定顺序**遍历：主读音 = 字典序最小音节，完全可复现。
  // 「重庆」这类词靠 phrasePy_ 显式标注兜底，不受主读音影响。
  std::vector<std::string> keys;
  keys.reserve(py2hz_.size());
  for (const auto& kv : py2hz_) keys.push_back(kv.first);
  std::sort(keys.begin(), keys.end());
  for (const std::string& k : keys) {
    for (const std::string& c : chars(py2hz_.at(k)))
      if (!hz2py_.count(c)) hz2py_[c] = k;
  }
}
void Engine::rebuildSyllables() {
  syls_.clear();
  for (const auto& kv : py2hz_) syls_.push_back(kv.first);
  std::sort(syls_.begin(), syls_.end(), [](const std::string& a, const std::string& b) {
    return a.size() != b.size() ? a.size() > b.size() : a < b;
  });
}
std::string Engine::wordFull(const std::string& w) const {
  // 无 cs 版本保留为薄包装，兼容 convert() 等其它调用点（836/1613 等）。
  return wordFull(w, chars(w));
}
std::string Engine::wordFull(const std::string& w, const std::vector<std::string>& cs) const {
  // 多音字词组优先用显式标注的读音，避免逐字反查把「银行」读成 yinxing
  auto pp = phrasePy_.find(w);
  if (pp != phrasePy_.end()) return pp->second;
  std::string s;
  for (const std::string& c : cs) {
    auto it = hz2py_.find(c);
    if (it == hz2py_.end()) return "";
    s += it->second;
  }
  return s;
}
bool Engine::strokeHit(const std::string& ch, const std::string& code) const {
  auto f = strokes_.find(ch);
  if (f != strokes_.end() && sw(f->second, code)) return true;
  auto a = strokeAlias_.find(ch);
  if (a != strokeAlias_.end() && sw(a->second, code)) return true;
  return false;
}
std::vector<std::string> Engine::abbrVariants(const std::string& w) const {
  // 无 cs 版本保留为薄包装，兼容其它调用点。
  return abbrVariants(w, chars(w));
}
std::vector<std::string> Engine::abbrVariants(const std::string& w, const std::vector<std::string>& cs) const {
  // 改动3：cs 由调用方(addLex/buildIndex)算一次后复用，不再内部 chars(w)。
  // 逐字读音来源：显式词组拼音切分结果优先，否则退回 hz2py_ 逐字反查
  std::vector<std::string> pyOf;
  auto pc = phraseChars_.find(w);
  if (pc != phraseChars_.end() && pc->second.size() == cs.size()) {
    pyOf = pc->second;
  } else {
    for (const std::string& c : cs) {
      auto it = hz2py_.find(c);
      if (it == hz2py_.end()) return {};
      pyOf.push_back(it->second);
    }
  }
  std::vector<std::vector<std::string>> forms;
  for (const std::string& py : pyOf) {
    std::vector<std::string> f = {py, py.substr(0, 1)};
    // 简码规则由 rules.tsv 驱动（内置默认 sh/zh/ch）：命中双字母声母的音节
    // 额外登记双字母简码，如 shi -> sh。
    if (abbr2_.count(py.substr(0, 2))) f.push_back(py.substr(0, 2));
    // 模糊音（rules.tsv 的 fuzzy 行，解析时已自动登记双向）：
    // an <-> ang 等价，打 an 能查到 ang 的字、打 ang 也能查到 an 的字。
    auto fz = fuzzy_.find(py);
    if (fz != fuzzy_.end())
      for (const std::string& alt : fz->second) f.push_back(alt);
    std::sort(f.begin(), f.end());
    f.erase(std::unique(f.begin(), f.end()), f.end());
    forms.push_back(f);
  }
  std::vector<std::string> out;
  // 长词只生成全拼与首字母串，避免组合爆炸
  if (forms.size() > 4) {
    std::string full, abbr;
    for (const std::string& py : pyOf) { full += py; abbr += py.substr(0, 1); }
    out.push_back(full); out.push_back(abbr);
  } else {
    size_t total = 1;
    for (const auto& f : forms) total *= f.size();
    for (size_t mask = 0; mask < total; ++mask) {
      size_t m = mask; std::string s;
      for (const auto& f : forms) { s += f[m % f.size()]; m /= f.size(); }
      out.push_back(s);
    }
  }
  // 多音字：额外登记替代读音组合的全拼/简拼索引，例如「本地」同时有 bende / bendi。
  // 只替换确有替代读音的位置，组合数封顶 16，避免长词索引爆炸。
  std::vector<std::pair<size_t, std::vector<std::string>>> altPos;
  for (size_t i = 0; i < cs.size() && altPos.size() <= 4; ++i) {
    auto a = hz2pyAlt_.find(cs[i]);
    if (a == hz2pyAlt_.end() || a->second.empty()) continue;
    std::vector<std::string> opts = {pyOf[i]};
    for (const std::string& p : a->second)
      if (std::find(opts.begin(), opts.end(), p) == opts.end()) opts.push_back(p);
    if (opts.size() > 1) altPos.push_back({i, opts});
  }
  if (!altPos.empty() && altPos.size() <= 4) {
    size_t combos = 1;
    for (const auto& p : altPos) combos *= p.second.size();
    size_t limit = std::min<size_t>(combos, 16);
    for (size_t mask = 1; mask < limit; ++mask) {
      size_t m = mask;
      std::vector<std::string> v = pyOf;
      for (const auto& p : altPos) { v[p.first] = p.second[m % p.second.size()]; m /= p.second.size(); }
      std::string full, abbr;
      for (const std::string& p : v) { full += p; abbr += p.substr(0, 1); }
      out.push_back(full); out.push_back(abbr);
    }
  }
  // 显式标注的全拼串强制入索引：即使音节切分失败也能用全拼命中该词
  auto pp = phrasePy_.find(w);
  if (pp != phrasePy_.end()) out.push_back(pp->second);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}
void Engine::addLex(const std::string& text, long long w, int type) {
  // 改动3：chars(text) 全函数只算一次，wordFull / 缺读音兜底 / buildIndex 三处复用。
  const std::vector<std::string> cs = chars(text);
  std::string full = wordFull(text, cs);
  if (full.empty()) {
    // W23：含未收录读音的生僻字不能整条丢弃。降级用首字读音作占位全拼，
    // 词条仍进入 lex_，buildIndex 再按首字读音建索引，保证能被检索到；
    // 缺失量由 lexMissingPy() 暴露给 TIP 层写诊断日志，便于补 pinyin.tsv。
    if (cs.empty()) return;
    auto it = hz2py_.find(cs.front());
    if (it == hz2py_.end()) return;   // 首字也无读音：无法建任何索引
    full = it->second;
    ++wordPyMissing_;
  }
  // push_back 用移动，避免 cs 再拷贝一次。
  lex_.push_back({text, full, cs, w, type});
}
void Engine::buildIndex() {
  index_.clear();
  // 字 → 词条数：数据驱动的常用度，词库没有单字词频，用「被多少词条用到」近似
  charRank_.clear();
  firstIndex_.clear();
  // 单字候选由 pinyinCandidates 的切分分支提供，这里只索引词库条目
  for (size_t i = 0; i < lex_.size(); ++i)
    indexOne(i);
  // 读音 → 汉字（含多音字备选读音），供词联想把 py0 换成首字候选
  rebuildPy2chars();
}

// 照老方案改热频词加载：把 buildIndex() 逐条循环体抽成单条索引器 indexOne(i)。
// Tier0（load 同步 buildIndex 里逐条调）与冷词后台 loadColdChunk() 共用同一函数，
// 保证「分块增量合并 ≡ 全量 buildIndex」逐字段等价（index_/charRank_/firstIndex_ 的
// 累加满足交换律，与处理顺序无关，见等价性论证 a/b/c）。调用方必须持 mu_。
void Engine::indexOne(size_t i) {
  // 改动3：abbrVariants / charRank / firstIndex 三处复用 lex_[i].cs，
  // 不再各自 chars() 重新分解。lex_ 顺序、full 值、索引内容均与改动前逐字节一致。
  const std::vector<std::string>& cs = lex_[i].cs;
  std::vector<std::string> codes = abbrVariants(lex_[i].text, cs);
  if (codes.empty()) {
    // W23：含未收录读音的生僻字词条退回首字读音索引，保证仍可被检索到。
    if (!cs.empty()) {
      auto it = hz2py_.find(cs.front());
      if (it != hz2py_.end()) codes.push_back(it->second);
    }
  }
  for (const std::string& code : codes) {
    index_[code].push_back(i);
  }
  for (const std::string& c : cs) charRank_[c] += 1;
  // 首字索引：音形词联想按「首字读音」查，避免全库扫描
  if (!cs.empty()) firstIndex_[cs[0]].push_back(i);
}

void Engine::rebuildPy2chars() {
  // 从 hz2py_/hz2pyAlt_ 重建，很快；tsv / idx 两条路径共用，保证 py2chars_ 一致。
  py2chars_.clear();
  for (const auto& kv : hz2py_)
    if (!kv.second.empty()) py2chars_[kv.second].push_back(kv.first);
  for (const auto& kv : hz2pyAlt_)
    for (const std::string& r : kv.second)
      if (!r.empty()) py2chars_[r].push_back(kv.first);
}

// 二轮热文件（2026-12-10）：parseLexRows=false 时只建「小表」——pinyin/strokes/rules/shuangpin/
// phrase_pinyin + seed()，不解析 words/sentences 全量行（481k 行的 TSV 切分/字符串分配是首键
// 1060ms 的主因）。热文件路径用它做几十 ms 同步 Tier0；全量 words/sentences 改由后台
// loadColdChunk() 分块解析补冷行（0-diff 不变量在补完 coldDone_ 后成立）。
bool Engine::prepare(const std::string& dir, std::string* err, bool parseLexRows) {
  (void)err;   // 关键表缺失诊断由 load() 统一写 err
  std::lock_guard<std::recursive_mutex> lk(mu_);
  dataDir_ = dir;
  pendingRows_.clear();
  pendingBuiltin_.clear();
  pendingMissing_.clear();
  hotKeys_.clear();
  coldRows_.clear();
  coldRowCursor_ = 0;
  coldRowsBuilt_ = false;
  usingHotFile_ = false;
  usedIndex_ = false;
  seed();
  const auto builtinHz2Py = hz2py_;  // 内置简体常用字的读音固定，防止外部表改变多音字归属
  const auto builtinStrokes = strokes_;  // 内置智能 ABC 经典笔形码，防止外部表口径不同时丢失
  pendingBuiltin_ = lex_;
  const auto& builtinLex = pendingBuiltin_;

  using Row = LoadRow;
  std::vector<Row>& rows = pendingRows_;
  // 审查 🔴3：词库表缺失时不能静默降级。内置 seed 只有 20 条，
  // 「输入法能启动、状态条能显示、但打什么都没有」是部署期最难查的故障。
  // 关键表（拼音表 / 词库）缺失 -> load 返回 false 并把文件名写进 err；
  // 笔形表、短句表属可选增强，缺失不阻断，仍由内置数据兜底。
  std::vector<std::string>& missing = pendingMissing_;
  auto readTsv = [&](const std::string& name, int kind, bool required) {
    std::string buf;
    if (!readFile(dir + "/" + name, buf)) {
      if (required) missing.push_back(name);
      return;
    }
    for (const std::string& line : linesOf(buf)) {
      std::vector<std::string> f = tsv(line);
      if (f.size() < 2 || f[0].empty()) continue;
      long long w = 100;
      if (kind >= 2) { try { w = std::stoll(f[1]); } catch (...) {} }
      rows.push_back({f[0], f[1], w, kind});
    }
  };
  readTsv("pinyin.tsv", 0, true);
  readTsv("strokes.tsv", 1, false);
  // 二轮热文件：parseLexRows=false 时不在此同步解析 words/sentences 全量行（首键 1060ms 主因）；
  // 冷行改由后台 loadColdChunk() 读全量 tsv 补。此模式下 words/sentences 缺失不再判「缺关键表」
  // （同步路径只需要小表 + 热文件即可出 Tier0 首键），缺失退化为「只有热词」，由后台补全兜底。
  if (parseLexRows) {
    readTsv("words.tsv", 2, true);
    readTsv("sentences.tsv", 3, false);
  }

  // 显式词组拼音：解决「银行/睡觉/音乐/调整/便宜/重复」等多音字逐字反查读错的问题
  phrasePy_.clear();
  {
    std::string buf;
    if (readFile(dir + "/phrase_pinyin.tsv", buf)) {
      for (const std::string& line : linesOf(buf)) {
        std::vector<std::string> f = tsv(line);
        if (f.size() < 2 || f[0].empty() || f[1].empty()) continue;
        std::string py;
        for (char c : lower(f[1])) if (c >= 'a' && c <= 'z') py += c;
        if (!py.empty()) phrasePy_[f[0]] = py;
      }
    }
  }

  // ── 简码 / 模糊音规则表（吸收清风 Rime Spelling Algebra 的「规则数据化」）──
  // 可选文件：缺失时用 seed() 里的内置默认，行为与无规则表完全一致。
  // 行格式（TAB 或空格分隔，# 开头为注释）：
  //   abbr2  sh            以 sh 开头的音节额外登记双字母简码（追加，不覆盖内置）
  //   fuzzy  an->ang      模糊音等价类，自动登记双向
  // 规则在 buildIndex 之前生效，爸爸可自行编辑加模糊音、无需重编译。
  {
    std::string buf;
    if (readFile(dir + "/rules.tsv", buf)) {
      for (const std::string& line : linesOf(buf)) {
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t sp = line.find_first_of(" \t");
        if (sp == std::string::npos) continue;
        auto trim = [](const std::string& s) {
          size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
          return (a == std::string::npos) ? std::string{} : s.substr(a, b - a + 1);
        };
        const std::string t = lower(trim(line.substr(0, sp)));
        const std::string a = lower(trim(line.substr(sp + 1)));
        if (t == "abbr2" && a.size() == 2) {
          abbr2_.insert(a);
        } else if (t == "fuzzy") {
          const size_t ar = a.find("->");
          if (ar == std::string::npos || ar == 0 || ar + 2 >= a.size()) continue;
          const std::string from = a.substr(0, ar), to = a.substr(ar + 2);
          if (from.empty() || to.empty() || from == to) continue;
          auto addF = [&](const std::string& k, const std::string& v) {
            auto& vs = fuzzy_[k];
            if (std::find(vs.begin(), vs.end(), v) == vs.end()) vs.push_back(v);
          };
          addF(from, to);
          addF(to, from);
        }
      }
    }
  }

  // 外部拼音表：补充新字，并把内置已占用字的其它读音也并入对应音节，
  // 使单字候选覆盖多音（如 di -> 地）；顺便收集「字 -> 全部读音」供词条索引使用。
  std::unordered_map<std::string, std::vector<std::string>> allPy;
  auto hasChar = [](const std::string& s, const std::string& c) {
    for (const std::string& x : chars(s)) if (x == c) return true;
    return false;
  };
  for (const Row& r : rows) {
    if (r.type != 0) continue;
    std::string py = lower(r.a);
    std::string& dst = py2hz_[py];
    for (const std::string& c : chars(r.b)) {
      auto& vs = allPy[c];
      if (std::find(vs.begin(), vs.end(), py) == vs.end()) vs.push_back(py);
      if (!hasChar(dst, c)) dst += c;
    }
  }
  for (auto it = py2hz_.begin(); it != py2hz_.end();)
    if (it->second.empty()) it = py2hz_.erase(it); else ++it;

  strokeAlias_.clear();
  for (const Row& r : rows) {
    if (r.type != 1) continue;
    auto b = builtinStrokes.find(r.a);
    if (b != builtinStrokes.end() && b->second != r.b) strokeAlias_[r.a] = b->second;
    strokes_[r.a] = r.b;
  }

  rebuildHz2Py();
  for (const auto& kv : builtinHz2Py) hz2py_[kv.first] = kv.second;
  // 主读音之外的读音登记为替代索引，让「本地 / 地铁站」等词两种拼法都能命中
  hz2pyAlt_.clear();
  for (const auto& kv : allPy) {
    auto m = hz2py_.find(kv.first);
    if (m == hz2py_.end()) continue;
    for (const std::string& py : kv.second)
      if (py != m->second) hz2pyAlt_[kv.first].push_back(py);
  }
  rebuildSyllables();

  // 把显式词组拼音切成逐字音节，供 abbrVariants 生成正确的全拼/简拼/混拼索引
  phraseChars_.clear();
  for (const auto& kv : phrasePy_) {
    std::vector<std::string> cs = chars(kv.first);
    std::vector<std::string> syl = splitPinyin(kv.second);
    if (syl.size() == cs.size()) { phraseChars_[kv.first] = syl; continue; }
    // 连续拼音无法按字数切开时（如 xian=西+安），退回逐字反查；
    // 全拼仍由 abbrVariants 中显式串兜底，不受影响。
    std::vector<std::string> fb;
    bool ok = true;
    for (const std::string& c : cs) {
      auto it = hz2py_.find(c);
      if (it == hz2py_.end()) { ok = false; break; }
      fb.push_back(it->second);
    }
    if (ok) phraseChars_[kv.first] = fb;
  }

  // 改动4：词条索引重建（addLex + buildIndex）移到 finishFromTsv()，
  // 由 load() 在「idx 不可用」时才调用；prepare() 只建小表，两条路径共用。

  // 双打键位表（data/shuangpin.tsv，南大基准）：可用文件覆盖 seed() 写入的内置 kIni/kFin。
  // 格式：类型<TAB>键<TAB>拼音，类型∈{ini,fin}；同键多读用 / 分隔；# 开头为注释。
  // 文件不存在或无有效行 -> 保持内置表（南大基准），不阻断加载；
  // 普通声母/韵母同名键靠 decodeShuangpin 的 fallback 兜底。
  {
    std::string buf;
    if (readFile(dir + "/shuangpin.tsv", buf)) {
      for (const std::string& line : linesOf(buf)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> f = tsv(line);
        if (f.size() < 3) continue;
        std::string k = lower(f[1].substr(0, 1));  // 键取首字母（小写）
        std::string v = f[2];
        if (k.empty() || v.empty()) continue;
        if (f[0] == "ini") spIni_[k] = v;
        else if (f[0] == "fin") spFin_[k] = v;
      }
    }
  }

  // 关键表缺失语义：prepare 只负责建表与解析行；返回值反映关键表是否齐全。
  return missing.empty();   // 缺关键表 = 加载失败（调用方必须能看见）
}

// 照老方案改热频词加载：从 prepare() 解析好的行重建词条 + 索引。
// 关键设计（0-diff 不变量）：lex_ 按全量文件序 addLex 填**满**（下标与全量 tsv 路径
// 逐条一致，lexSize 稳定、单字池/词组池候选集不变）；只对「4.38M-key 的 index_ 物化」
// 做分档——w>=阈值 的热词（Tier0）在 load 内同步逐条 indexOne，冷词下标入队
// coldPending_，由 abc_tip.cpp 后台线程 loadColdChunk() 分块补全。补完 coldDone_ 后
// index_/charRank_/firstIndex_/lex_ 与全量 buildIndex 路径逐字段一致（累加满足交换律、
// 排序全序与插入序无关）→ 全候选 0 diff。

// ── 二轮热文件（2026-12-10）：Tier0 热文件快路 ─────────────────────────────
// 读 data/tier0_hot.tsv（构建期 extract_tier0_hot 抽出的 w>=阈值 热行，~410KB）做**同步**
// Tier0 索引：首键几十 ms（对比全量 tsv 解析 1060ms）。小表（pinyin/strokes/kFreqOrder）
// 已由 prepare(parseLexRows=false) 整份建好；热文件只含热行，冷行全量 words/sentences.tsv
// 改由后台 loadColdChunk() 读全量 tsv、按「全量行 − hotKeys_」补冷行（0-diff 关键：补完
// coldDone_ 后 lex_ 的 (text,type,w) 多重集与全量 tsv 路径逐条一致 -> 候选 0 diff）。
// 热文件缺失/损坏/阈值头与 Engine 阈值成员不匹配 -> 返回 false，load() 无损回退全量 tsv
// 解析路径（1.2s 级降级，不报错）。返回 true 时已 addLex+indexOne 全部热行、清干净旧索引。
bool Engine::tryHotFile(std::string* err) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (err) err->clear();
  if (!allowHotFile_) return false;                 // 显式禁用热文件（diff 全量基准/回退验证）
  std::string buf;
  if (!readFile(dataDir_ + "/tier0_hot.tsv", buf)) {
    if (err) *err = "tier0_hot: 文件不存在 -> 回退全量 tsv";
    return false;                                    // 缺失：静默回退（构建未抽热文件属正常）
  }
  const auto lines = linesOf(buf);
  if (lines.empty()) { if (err) *err = "tier0_hot: 空文件"; return false; }
  // 文件头校验：首行必须 #abc-tier0-hot 且阈值与 Engine 成员一致；不一致 -> 回退全量
  // （阈值被 settings 改成非 5000/5000 时热文件即失效，行为写明，见 ②C）。
  const std::string& hdr = lines.front();
  if (!sw(hdr, "#abc-tier0-hot")) { if (err) *err = "tier0_hot: 文件头非法"; return false; }
  long long hw = 0, hs = 0;
  for (const std::string& tok : tsv(hdr)) {
    // correctness（二轮返工 2026-12-10）：头字段 stoll 必须和下方数据行 859/862 同口径防抛。
    // 损坏头（如 wordMin=abc）若让 std::invalid_argument/out_of_range 逃出 tryHotFile，
    // 会沿 load()->EnsureEngineStatic()->AbcEngineEnsure() 穿越 COM 边界使宿主
    // (explorer/记事本/WPS) 崩溃。捕获即按「热文件损坏」处理：写 err + 回退全量 tsv。
    if (sw(tok, "wordMin=")) {
      try { hw = std::stoll(tok.substr(8)); }
      catch (...) { if (err) *err = "tier0_hot: 头 wordMin 非数字 -> 回退全量"; return false; }
    } else if (sw(tok, "sentMin=")) {
      try { hs = std::stoll(tok.substr(8)); }
      catch (...) { if (err) *err = "tier0_hot: 头 sentMin 非数字 -> 回退全量"; return false; }
    }
  }
  if (hw != hotWordMin_ || hs != hotSentMin_) {
    if (err) *err = "tier0_hot: 阈值不匹配(文件 " + std::to_string(hw) + "/" +
                       std::to_string(hs) + " vs 引擎 " + std::to_string(hotWordMin_) + "/" +
                       std::to_string(hotSentMin_) + ") -> 回退全量";
    return false;
  }
  // 清干净旧索引（同 buildIndex 三张 map + lex_），从热文件重建 Tier0 热档。
  // 二轮性能：预 reserve 避免 12,676 行插入时 index_/charRank_/firstIndex_ 反复 rehash
  // （实测热档 index_ 约 11.5 万 key）。只改容量、不改内容/顺序 -> 0-diff 不受影响。
  lex_.clear();
  lex_.reserve(lines.size() + 32);
  index_.clear();
  // 锁饥饿修复：冷补全会向 index_ 插入约 300 万个 key。旧 reserve(160000) 远不够，
  // 补到 35万/71万/144万/293万时 index_ 触发 4 次 rehash（bucket 翻倍 + 重排全部节点），
  // 单次 44~449ms 全程持 mu_，前台 convert 被连带饿死。同步期（首键前）一次性预留
  // 到最终规模，把 4 次秒级 rehash 提前为 1 次后台加载期分配；只改容量不改内容/顺序 ->
  // 0-diff 不变量保持。
  index_.reserve(6000000);
  charRank_.clear();
  charRank_.reserve(60000);
  firstIndex_.clear();
  firstIndex_.reserve(60000);
  hotKeys_.clear();
  coldRows_.clear();
  coldRowCursor_ = 0;
  coldRowsBuilt_ = false;
  coldPending_.clear();
  coldCursor_ = 0;
  coldDone_ = false;
  // 逐热行 addLex + 立即 indexOne（热行同步建 Tier0 index_）。行格式：text\ttype\tw。
  // 保留 source type（1=words、2=sentences）：与全量路径「words 行在前、sents 行在后」的
  // 加入序一致 -> 同 (text,type,w) 多重集，first-seen 去重口径与全量逐条 0 diff。
  for (size_t li = 1; li < lines.size(); ++li) {
    const std::vector<std::string> f = tsv(lines[li]);
    if (f.size() < 3 || f[0].empty()) continue;
    int type = 0;
    try { type = (int)std::stoll(f[1]); } catch (...) { if (err) *err = "tier0_hot: 坏行(type)"; return false; }
    if (type != 1 && type != 2) continue;           // 热文件只含 words(1)/sentences(2)
    long long w = 0;
    try { w = std::stoll(f[2]); } catch (...) { if (err) *err = "tier0_hot: 坏行"; return false; }
    const size_t before = lex_.size();
    addLex(f[0], w, type);
    if (lex_.size() == before) continue;            // addLex 早退（缺读音），跳过
    indexOne(lex_.size() - 1);                       // 热行同步索引
    hotKeys_.insert(std::to_string(type) + "\x1F" + f[0]);  // 后台判「全量行−热行」用
  }
  // 内置 seed 兜底不在这里做：外部未收录的内置 seed（如 我爱中国/今天天气很好/请输入拼音）
  // 由后台 buildHotColdRows() 统一补（与全量 finishFromTsv 的 extText gate 口径逐条一致 ->
  // 补完 0 diff）。这里只保证热行已 addLex+indexOne；seed 补全归冷行阶段。
  rebuildPy2chars();
  usedIndex_ = false;
  usingHotFile_ = true;
  return true;
}

bool Engine::finishFromTsv(std::string* err) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  using Row = LoadRow;
  const std::vector<Row>& rows = pendingRows_;
  const std::vector<Lex>& builtinLex = pendingBuiltin_;

  // 用更新后的字→拼音表重建全部词条索引
  lex_.clear();
  // 自查 Bug4（0-diff 不变量）：load() 调用链 prepare()→seed()→buildIndex() 已给 20 条 seed
  // 词在 index_/charRank_/firstIndex_ 里建过索引（buildIndex 行 556-559 先 clear 再逐条入）。
  // 若此处只 lex_.clear() 而不清这三张 map，seed 遗留的下标 0..19 会残留、指向已被清空的
  // 旧 lex_ 槽位；indexOne 再往同一 code 向量 push 新下标 -> 候选向量混入 stale 旧下标，
  // 候选重复/错位，且二次 load 持续累加（不幂等）。必须与 buildIndex() 同构、先把三 map 清空，
  // 让 finishFromTsv 从干净状态重建，补完 coldDone_ 后与全量 buildIndex 路径逐字段 0 diff。
  index_.clear();
  charRank_.clear();
  firstIndex_.clear();
  // 内置 seed 词只作兜底：外部词库已收录的同名词条一律以外部真实词频为准。
  // 否则内置的固定低权重（100/80）会因为索引先命中而被去重保留，
  // 把「计算机」这类权重 30 万的词压到候选末尾。
  // extText 提升到函数作用域：builtin 与外部行两遍循环都需查「外部是否已收录」，
  // 若放进局部 {} 块，块结束后 builtin 循环引用它会编译不过（自查 Bug1）。
  std::unordered_map<std::string, int> extText;
  for (const Row& r : rows)
    if (r.type == 2 || r.type == 3) extText[r.a] = 1;
  // Tier0 分档：外部行按第 2 列词频 w 切。w>=阈值 同步索引；w<阈值 入 coldPending_
  // 后台补。builtinLex 非ext 部分全部同步索引（内置 seed 净 3 条，量小且必须即时可用）。
  coldPending_.clear();
  coldCursor_ = 0;
  coldDone_ = false;
  // builtin：只索引「外部未收录」的内置兜底词。用 addLex 前后 lex_.size() 变化定位
  // 刚入 lex_ 的真实下标——addLex 在缺读音时会早退（不入 lex_，见 addLex 行 546/548），
  // 若盲目用 size()-1 会指向上一条，造成索引错位（自查 Bug3）。builtin 必须「先过滤、
  // 再 addLex、再立即 indexOne」一气呵成，不能拆成第二遍独立循环（size 恒定会错位，自查 Bug2）。
  for (const Lex& L : builtinLex) {
    if (extText.count(L.text)) continue;   // 外部已收录 -> 以外部真实词频为准，内置跳过
    const size_t before = lex_.size();
    addLex(L.text, L.w, L.type);
    if (lex_.size() == before) continue;   // addLex 早退（缺读音），未入 lex_，跳过
    indexOne(lex_.size() - 1);             // 该内置词刚入 lex_ 的下标，与全量 buildIndex 同序
  }
  // 外部行：全量文件序 addLex（与全量路径逐条一致）；w>=阈值 同步索引，w<阈值 入冷队列。
  for (const Row& r : rows) {
    if (r.type != 2 && r.type != 3) continue;
    const size_t before = lex_.size();
    addLex(r.a, r.w, r.type == 2 ? 1 : 2);   // lex_ 全量文件序（与全量路径一致）
    if (lex_.size() == before) continue;      // addLex 早退（缺读音），不入队/不索引，下标不错位
    const size_t i = lex_.size() - 1;
    const int type = r.type == 2 ? 1 : 2;
    const bool hot = (type == 1 && r.w >= hotWordMin_) ||
                     (type == 2 && r.w >= hotSentMin_);
    if (hot) indexOne(i);
    else coldPending_.push_back(i);           // 冷词：下标单调递增，后台分块不交叉
  }
  rebuildPy2chars();   // py2chars_ 由 hz2py_/hz2pyAlt_ 建，与词条无关；补完前也需就绪
  // 冷词补全完成后（loadColdChunk 全量 drain 时）再补一次 rebuildPy2chars 兜底
  // （此时与全量路径一致，因 py2chars_ 与词条无关，实际无差异，仅保语义完整）。
  usedIndex_ = false;
  // Tier0 内存预算（计划 §2.4 项 4）：lex_ 已由上方全量 addLex 填满（热+冷词条都在，
  // 冷词条只是延迟 indexOne），后台 loadColdChunk 补全读的是 lex_[i] 而非原始行。
  // 因此 pendingRows_（全量 468k 行原始解析，32 位 ~16.5 MiB）在 finishFromTsv 后即冗余，
  // 立即归还堆（swap 空 vector 真正释放，非 clear 只复位 size）。冷队列 coldPending_ 只存
  // lex_ 下标（size_t，2~4 MiB），不重复驻留整行文本，32 位宿主 RAM 峰值显著下降。
  std::vector<Row>().swap(pendingRows_);
  if (err) err->clear();
  return true;
}

// 照老方案改热频词加载：后台分块补全冷词索引。调用方（abc_tip.cpp 后台线程）负责
// 串行调用直至 coldDone()。
// ── 锁饥饿修复（2026-12-10）──────────────────────────────────────────────
// 旧实现整函数持 mu_，首块还在锁内读 7.36MB/46.7万行 tsv + 构造 46.8 万 HotColdRow
// （秒级霸锁），后续 235 块每块 2000 条、块间立即重抢非公平锁 -> 前台 convert 饿死
// ~8 秒（候选框卡死）。新实现：
//   · 冷行构造（读文件 + 46.8 万行）在**不持 mu_** 下完成（buildHotColdRows）；
//   · mu_ 只在「小粒度块处理」时短暂持有；块大小从 2000 降到 kColdChunkRows=256，
//     单块持锁 <10ms；块间由调用方 yield，前台随时能插队拿锁。
// ── 两种冷补全口径，按 usingHotFile_ 分派（0-diff 口径不变）────────────────
//   · 全量 tsv 回退（usingHotFile_=false）：finishFromTsv 已 addLex 全部行，冷词下标在
//     coldPending_；本函数逐条 indexOne（增量合并 ≡ 全量 buildIndex，0 diff）。
//   · 热文件快路（usingHotFile_=true）：热行已同步 addLex+indexOne；冷行首块无锁构造后，
//     逐块 addLex+indexOne。补完 lex_ 的 (text,type,w) 多重集与全量 tsv 路径逐条一致 -> 0 diff。
static const size_t kColdChunkRows = 256;   // 单块持锁 <10ms（旧 2000 -> 前台饿死根因之一）

void Engine::loadColdChunk(size_t n, std::string* err) {
  if (err) err->clear();
  // ── 阶段 A：热文件模式首块冷行构造 —— 全程不持 mu_ ────────────────────────
  // buildHotColdRows 内部读全量 tsv + 构造 46.8 万行（秒级），自己只在最后 swap 时
  // 短暂持锁。这里它在 mu_ 之外调用，前台 convert 在该秒级窗口内畅通无阻。
  if (usingHotFile_ && !coldRowsBuilt_) {
    buildHotColdRows(err);
    if (err && !err->empty()) return;   // 读失败：本块不处理，错误已写明（不吞）
  }
  // ── 阶段 B：小粒度块处理 —— 短暂持 mu_ ──────────────────────────────────
  const size_t chunk = std::min(n ? n : kColdChunkRows, kColdChunkRows);
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (usingHotFile_) {
    if (!coldRowsBuilt_) return;   // 防御：构造未完成（并发保护见 buildHotColdRows）
    const size_t limit = std::min(coldRows_.size(), coldRowCursor_ + chunk);
    for (; coldRowCursor_ < limit; ++coldRowCursor_) {
      const HotColdRow& r = coldRows_[coldRowCursor_];
      const size_t before = lex_.size();
      addLex(r.text, r.w, r.type);
      if (lex_.size() == before) continue;   // 缺读音早退，与全量路径同口径
      indexOne(lex_.size() - 1);
    }
    ++gen_;   // 词库索引变化 -> convert 小缓存失效（与全量路径 ++gen_ 语义一致）
    if (coldRowCursor_ >= coldRows_.size()) {
      coldDone_ = true;
      std::vector<HotColdRow>().swap(coldRows_);  // 补完即释放（32 位 RAM 友好）
      hotKeys_.clear();
      coldRowCursor_ = 0;
    }
    return;
  }
  if (coldPending_.empty()) { coldDone_ = true; return; }
  const size_t limit = std::min(coldPending_.size(), coldCursor_ + chunk);
  for (; coldCursor_ < limit; ++coldCursor_)
    indexOne(coldPending_[coldCursor_]);
  ++gen_;   // 词库索引变化 -> convert 小缓存失效（与全量路径 ++gen_ 语义一致）
  if (coldCursor_ >= coldPending_.size()) {
    coldDone_ = true;
    coldPending_.clear();   // 补完即释放冷行驻留（32 位 RAM 量化见实施计划 2.4 项 4）
    coldCursor_ = 0;        // 复位游标，保持「cursor 恒 <= size」不变量；否则下方
                            // coldPending() 的 size()-cursor 会在 size=0、cursor=N 时无符号下溢
  }
}

size_t Engine::coldPending() const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (coldDone_) return 0;   // 补完即 0（诊断/probe 读 coldPending 不会拿到下溢垃圾值）
  if (usingHotFile_) {
    // 热文件模式：冷行懒构造（loadColdChunk 首块读全量 tsv 过滤）。未构造时返回哨兵 1，
    // 让 TIP 层 g.engine.coldPending()>0 判据仍会 spawn 后台线程（实际数首块才落定）。
    return coldRowsBuilt_ ? (coldRows_.size() - coldRowCursor_) : 1;
  }
  return coldPending_.size() - coldCursor_;
}

// 二轮热文件（2026-12-10）：后台一次性读全量 words/sentences.tsv，过滤掉已同步入 lex_ 的
// 热行（hotKeys_），得到「全量行 − 热行」的冷行向量 coldRows_；并追加「外部未收录」的内置
// seed（与全量 finishFromTsv 的 extText gate 口径逐条一致 -> 补完 0 diff）。仅在热文件模式、
// loadColdChunk 首块调用（后台，不在首键同步路径）。口径要点：
//   · 行序 = words 全量在前、sents 全量在后（与全量路径一致）-> 同 (text,type,w) 多重集；
//   · 外部 text 集 extTexts 用**全量**行（非热行），seed gate 才不会把冷外部词误当内置补上
//     （如「长城」w=1559 是冷外部词，必须以外部词频为准，不能用 seed 权重 100 顶掉它）。
void Engine::buildHotColdRows(std::string* err) {
  // ── 锁饥饿修复（2026-12-10）──────────────────────────────────────────────
  // 全段**不持 mu_**：读 7.36MB words.tsv + 456KB sentences.tsv、linesOf 切分、
  // 构造 46.8 万 HotColdRow —— 这是秒级操作，旧实现在 mu_ 内做，前台 convert 全饿死。
  // 只读共享态：dataDir_/hotKeys_/pendingBuiltin_ 由 load()/tryHotFile() 在起后台线程之前
  // 写完，之后到补完前无并发写（coldDone 时的 hotKeys_.clear 在阶段 B 持锁、发生在构造完成之后）。
  // 构造进**局部** localRows，最后仅一次短暂持锁做 double-check + swap（微秒级）。
  std::vector<HotColdRow> localRows;
  std::unordered_set<std::string> extTexts;
  bool readOk = true;
  auto ingest = [&](const std::string& name, int type) {
    std::string buf;
    if (!readFile(dataDir_ + "/" + name, buf)) {
      if (err) *err = "hot cold: 读不到 " + name;
      readOk = false;
      return;
    }
    for (const std::string& line : linesOf(buf)) {
      const std::vector<std::string> f = tsv(line);
      if (f.size() < 2 || f[0].empty()) continue;
      long long w = 100;
      try { w = std::stoll(f[1]); } catch (...) {}
      extTexts.insert(f[0]);
      const std::string key = std::to_string(type) + "\x1F" + f[0];
      if (hotKeys_.count(key)) continue;   // 热行已同步入 lex_，跳过
      localRows.push_back({f[0], w, type});
    }
  };
  ingest("words.tsv", 1);
  ingest("sentences.tsv", 2);
  // 外部未收录的内置 seed（全量 finishFromTsv 用 extText gate 丢外部、留内置；此处同口径）。
  for (const Lex& L : pendingBuiltin_) {
    if (extTexts.count(L.text)) continue;
    localRows.push_back({L.text, L.w, L.type});
  }
  if (!readOk) return;   // 读失败：不 swap、不置 coldRowsBuilt_，错误已写明（不吞）

  // 仅此处短暂持锁：double-check 防并发重复构造（TIP 单后台线程，probe 可能多线程），
  // 然后 swap。持锁时长 = 一次指针交换，微秒级，前台convert不受影响。
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (coldRowsBuilt_) return;
  coldRows_.swap(localRows);
  coldRowCursor_ = 0;
  coldRowsBuilt_ = true;
}


// 改动4 + Tier0 热频词加载（照老方案，2026-12-10）+ 二轮热文件快路：load() 组合入口。
// 默认 preferIndex_=false。优先级：
//   ① 旧 idx 快路（仅显式 setPreferIndex(true)）：读 154MB abc.idx（v1 回退资产，保留不删）。
//   ② 二轮热文件快路（默认）：prepare(parseLexRows=false) 只建小表（几十 ms 内）->
//      tryHotFile() 读 data/tier0_hot.tsv 同步 addLex+indexOne 全部热行（Tier0，首键几十 ms）；
//      冷行（全量 words/sentences − 热行 + 外部未收录内置 seed）交给后台 loadColdChunk()
//      读全量 tsv 分块补全，补完 coldDone_ 后与全量 tsv 路径逐字段 0 diff。
//   ③ 全量 tsv 回退路径：热文件缺失/损坏/阈值不匹配（或 setAllowHotFile(false)）->
//      prepare(parseLexRows=true) 全量解析 + finishFromTsv()，1.2s 级降级，不报错。
// 关键表缺失（pinyin）仍按原语义返回 false 并把文件名写进 err（热文件模式下 words/sentences
// 缺失不阻断同步首键，退化为「只有热词」，后台补全兜底）。
bool Engine::load(const std::string& dir, std::string* err) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  dataDir_ = dir;
  usingHotFile_ = false;

  if (preferIndex_) {
    // ① 旧 idx 快路（回退资产，仅显式 setPreferIndex(true) 启用）：
    // 全量解析小表 + 词库行后尝试映射/反序列化 154MB abc.idx；读失败无损回退全量 tsv 分档。
    const bool tablesOk = prepare(dir, nullptr, /*parseLexRows=*/true);
    std::string idxErr;
    const bool idxOk = tablesOk && loadIndex(dir + "/abc.idx", &idxErr);
    if (!idxOk) finishFromTsv(nullptr);      // idx 不可用 -> 全量 tsv 分档（Tier0 冷词后台补）
    usedIndex_ = idxOk;
    ++gen_;
    if (err) {
      if (pendingMissing_.empty()) {
        *err = (!idxOk && !idxErr.empty()) ? std::string("abc.idx 回退: ") + idxErr : "";
      } else {
        std::string m = "缺少关键词库文件: ";
        for (size_t i = 0; i < pendingMissing_.size(); ++i) {
          if (i) m += ", ";
          m += pendingMissing_[i];
        }
        m += "；已降级为内置 " + std::to_string(lex_.size()) + " 条，候选功能不完整";
        *err = m;
      }
    }
    return tablesOk;
  }

  // ② 二轮热文件快路（默认）：小表 + 热文件同步 Tier0（首键几十 ms），冷行后台补全。
  const bool smallOk = prepare(dir, nullptr, /*parseLexRows=*/false);
  std::string hotErr;
  const bool hotOk = smallOk && tryHotFile(&hotErr);
  if (hotOk) {
    usingHotFile_ = true;
    ++gen_;
    if (err) *err = hotErr;   // 通常空
    return true;             // 热行已同步建 Tier0 index_，首键即出候选；冷行后台 loadColdChunk 补
  }
  // ③ 全量 tsv 回退路径：热文件缺失/损坏/阈值不匹配（或 setAllowHotFile(false)）->
  // 全量解析 words/sentences + finishFromTsv 分档（1.2s 级降级，不报错）。重跑 prepare
  // （幂等重 seed + 全量词库行），缺关键表则 pendingMissing_ 非空、返回 false。
  const bool tablesOk = prepare(dir, nullptr, /*parseLexRows=*/true);
  if (pendingMissing_.empty())
    finishFromTsv(nullptr);
  usedIndex_ = false;
  ++gen_;
  if (err) {
    if (pendingMissing_.empty())
      *err = hotErr.empty() ? std::string("tier0_hot 回退全量 tsv") : hotErr;
    else {
      std::string m = "缺少关键词库文件: ";
      for (size_t i = 0; i < pendingMissing_.size(); ++i) {
        if (i) m += ", ";
        m += pendingMissing_[i];
      }
      m += "；已降级为内置 " + std::to_string(lex_.size()) + " 条，候选功能不完整";
      *err = m;
    }
  }
  return tablesOk && pendingMissing_.empty();
}

// ── 改动4A：二进制索引序列化 / 反序列化 / 校验 ─────────────────────────────

bool Engine::verifySources(const IdxHeader& hdr, const SrcFingerprint* fps,
                           const std::string& dir) const {
  if (hdr.srcCount != 7 || hdr.srcEntrySize != sizeof(SrcFingerprint)) return false;
  for (uint32_t i = 0; i < hdr.srcCount; ++i) {
    const SrcFingerprint& f = fps[i];
    // name[32] 可能无结尾 \0：按定长 32 截到第一个 \0。
    char name[33] = {};
    std::memcpy(name, f.name, 32);
    std::string buf;
    if (!readFile(dir + "/" + name, buf)) return false;      // 源缺失 -> 指纹不符
    if ((uint64_t)buf.size() != f.srcSize) return false;
    if (fnv1a64(buf) != f.srcHash) return false;
  }
  return true;
}

bool Engine::rebuildFromIdx(const char* base, size_t size, std::string* err) {
  const IdxHeader* h = reinterpret_cast<const IdxHeader*>(base);
  const char* pool = base + h->strPoolOff;
  auto at = [&](uint64_t off, uint32_t len) -> std::string {
    // 边界已在 loadIndexView 内校验
    return std::string(pool + off, len);
  };
  // 全文重建：清掉 prepare()/seed() 产生的内置 lex_/index_/charRank_/firstIndex_。
  lex_.clear();
  lex_.reserve((size_t)h->lexCount);
  const LexEntryOnDisk* le = reinterpret_cast<const LexEntryOnDisk*>(base + h->lexOff);
  for (uint64_t i = 0; i < h->lexCount; ++i) {
    Lex L;
    L.text = at(le[i].textOff, le[i].textLen);
    L.full = at(le[i].fullOff, le[i].fullLen);
    // cs 保持为空：convert() 各路径不读它（架构假设3），行为等价。
    L.w = (long long)le[i].w;
    L.type = le[i].type;
    lex_.push_back(std::move(L));
  }
  index_.clear();
  const IndexKeyOnDisk* ik = reinterpret_cast<const IndexKeyOnDisk*>(base + h->idxKeyOff);
  const char* ivBase = base + h->idxValOff;   // 偏移可能非 4 对齐：用 memcpy 逐项读
  for (uint64_t k = 0; k < h->idxKeyCount; ++k) {
    std::string code = at(ik[k].codeOff, ik[k].codeLen);
    auto& vec = index_[std::move(code)];
    vec.reserve(ik[k].valCount);
    for (uint32_t j = 0; j < ik[k].valCount; ++j) {
      uint32_t id = 0;
      std::memcpy(&id, ivBase + ((uint64_t)ik[k].valOff + j) * sizeof(uint32_t), sizeof(id));
      vec.push_back((size_t)id);
    }
  }
  charRank_.clear();
  const RankEntryOnDisk* rk = reinterpret_cast<const RankEntryOnDisk*>(base + h->rankOff);
  for (uint64_t r = 0; r < h->rankCount; ++r)
    charRank_[at(rk[r].charOff, rk[r].charLen)] = (long long)rk[r].count;
  firstIndex_.clear();
  const IndexKeyOnDisk* fk = reinterpret_cast<const IndexKeyOnDisk*>(base + h->firstKeyOff);
  const char* fvBase = base + h->firstValOff;  // 同上：非 4 对齐，memcpy 逐项读
  for (uint64_t k = 0; k < h->firstKeyCount; ++k) {
    std::string ch = at(fk[k].codeOff, fk[k].codeLen);
    auto& vec = firstIndex_[std::move(ch)];
    vec.reserve(fk[k].valCount);
    for (uint32_t j = 0; j < fk[k].valCount; ++j) {
      uint32_t id = 0;
      std::memcpy(&id, fvBase + ((uint64_t)fk[k].valOff + j) * sizeof(uint32_t), sizeof(id));
      vec.push_back((size_t)id);
    }
  }
  rebuildPy2chars();
  // 诊断计数 lexMissingPy() 与 tsv 路径保持一致（放 header 保留字段，不影响候选）。
  uint64_t missPy = 0;
  std::memcpy(&missPy, h->reserved2, 8);
  wordPyMissing_ = (size_t)missPy;
  if (err) err->clear();
  return true;
}

bool Engine::loadIndexView(const char* base, size_t size, std::string* err) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  auto fail = [&](const char* why) { if (err) *err = why; return false; };
  // 1) 长度 / magic / 版本 / headerSize / totalFileSize
  if (size < 256) return fail("abc.idx: 文件过短（<256）");
  const IdxHeader* h = reinterpret_cast<const IdxHeader*>(base);
  if (std::memcmp(h->magic, "ABCIDX01", 8) != 0) return fail("abc.idx: magic 不符");
  if (h->version != 1) return fail("abc.idx: 版本不支持");
  if (h->headerSize != 256) return fail("abc.idx: headerSize 不符");
  if ((uint64_t)size != h->totalFileSize) return fail("abc.idx: 长度不符（截断/附加）");
  // 2) fileHash（跳过本字段）：防损坏
  if (idxFileHash(base, size) != h->fileHash) return fail("abc.idx: fileHash 不符（损坏）");
  // 3) 各表边界 lambda（off + count*entrySize <= fileSize，uint64 防溢出）
  auto bounded = [&](uint64_t off, uint64_t count, uint64_t esz) {
    if (count == 0) return true;
    if (esz && count > (UINT64_MAX / esz)) return false;
    return off <= size && count * esz <= (uint64_t)size - off;
  };
  // 3a) O-3：源指纹表边界必须先于 verifySources——后者会读 srcOff 指向的数组，
  // 越界偏移若不在此时挡住，会造成越界读取。
  if (!bounded(h->srcOff, h->srcCount, sizeof(SrcFingerprint))) return fail("abc.idx: 指纹表越界");
  // 4) 7 源指纹：size + FNV-1a64，任一不符回退
  const SrcFingerprint* fps = reinterpret_cast<const SrcFingerprint*>(base + h->srcOff);
  if (!verifySources(*h, fps, dataDir_)) return fail("abc.idx: 源 TSV 指纹不符（已变更）");
  // 5) 其余各表边界
  if (!bounded(h->strPoolOff, h->strPoolSize, 1)) return fail("abc.idx: 字符串池越界");
  if (!bounded(h->lexOff, h->lexCount, sizeof(LexEntryOnDisk))) return fail("abc.idx: 词条表越界");
  if (!bounded(h->idxKeyOff, h->idxKeyCount, sizeof(IndexKeyOnDisk))) return fail("abc.idx: 索引 key 越界");
  if (!bounded(h->idxValOff, h->idxValCount, sizeof(uint32_t))) return fail("abc.idx: 索引 value 越界");
  if (!bounded(h->rankOff, h->rankCount, sizeof(RankEntryOnDisk))) return fail("abc.idx: 字频表越界");
  if (!bounded(h->firstKeyOff, h->firstKeyCount, sizeof(IndexKeyOnDisk))) return fail("abc.idx: 首字 key 越界");
  if (!bounded(h->firstValOff, h->firstValCount, sizeof(uint32_t))) return fail("abc.idx: 首字 value 越界");
  // 5) 字符串引用边界：每个 off+len 必须落在字符串池内
  auto poolOk = [&](uint32_t off, uint32_t len) {
    return (uint64_t)off + len <= h->strPoolSize;
  };
  const LexEntryOnDisk* le = reinterpret_cast<const LexEntryOnDisk*>(base + h->lexOff);
  for (uint64_t i = 0; i < h->lexCount; ++i)
    if (!poolOk(le[i].textOff, le[i].textLen) || !poolOk(le[i].fullOff, le[i].fullLen))
      return fail("abc.idx: 词条字符串引用越界");
  const IndexKeyOnDisk* iks = reinterpret_cast<const IndexKeyOnDisk*>(base + h->idxKeyOff);
  for (uint64_t k = 0; k < h->idxKeyCount; ++k) {
    if (!poolOk(iks[k].codeOff, iks[k].codeLen)) return fail("abc.idx: 索引字符串越界");
    if ((uint64_t)iks[k].valOff + iks[k].valCount > h->idxValCount)
      return fail("abc.idx: 索引 value 引用越界");
  }
  const RankEntryOnDisk* rks = reinterpret_cast<const RankEntryOnDisk*>(base + h->rankOff);
  for (uint64_t r = 0; r < h->rankCount; ++r)
    if (!poolOk(rks[r].charOff, rks[r].charLen)) return fail("abc.idx: 字频字符串越界");
  const IndexKeyOnDisk* fks = reinterpret_cast<const IndexKeyOnDisk*>(base + h->firstKeyOff);
  for (uint64_t k = 0; k < h->firstKeyCount; ++k) {
    if (!poolOk(fks[k].codeOff, fks[k].codeLen)) return fail("abc.idx: 首字字符串越界");
    if ((uint64_t)fks[k].valOff + fks[k].valCount > h->firstValCount)
      return fail("abc.idx: 首字 value 引用越界");
  }
  // 6) 全部通过 -> 反序列化到引擎自有容器
  if (!rebuildFromIdx(base, size, err)) return false;
  usedIndex_ = true;
  return true;
}

bool Engine::loadIndex(const std::string& path, std::string* err) {
  // 改动4B：平台层已注入只读映射视图时直接用它（零拷贝、共享物理页）；
  // 否则退回 readFile（构建工具 / 单进程验证走这条）。
  if (idxViewBase_ && idxViewSize_ >= 256)
    return loadIndexView(idxViewBase_, idxViewSize_, err);
  std::string buf;
  if (!readFile(path, buf)) { if (err) *err = "abc.idx: 文件不存在"; return false; }
  return loadIndexView(buf.data(), buf.size(), err);
}

bool Engine::saveIndex(const std::string& path, std::string* err) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  // 1) 字符串池（去重，位置无关）
  std::string pool;
  std::unordered_map<std::string, uint32_t> poolOff;
  auto addStr = [&](const std::string& s) -> uint32_t {
    auto it = poolOff.find(s);
    if (it != poolOff.end()) return it->second;
    uint32_t off = (uint32_t)pool.size();
    poolOff[s] = off;
    pool += s;
    return off;
  };
  // 2) 构建各内存表
  std::vector<LexEntryOnDisk> lexDisk;
  lexDisk.reserve(lex_.size());
  for (const Lex& L : lex_) {
    LexEntryOnDisk e{};
    e.textOff = addStr(L.text); e.textLen = (uint32_t)L.text.size();
    e.fullOff = addStr(L.full); e.fullLen = (uint32_t)L.full.size();
    e.w = (int64_t)L.w; e.type = (int32_t)L.type; e.reserved = 0;
    lexDisk.push_back(e);
  }
  std::vector<IndexKeyOnDisk> idxKeys;
  std::vector<uint32_t> idxVals;
  idxKeys.reserve(index_.size());
  for (const auto& kv : index_) {
    IndexKeyOnDisk k{};
    k.codeOff = addStr(kv.first); k.codeLen = (uint32_t)kv.first.size();
    k.valOff = (uint32_t)idxVals.size(); k.valCount = (uint32_t)kv.second.size();
    for (size_t id : kv.second) idxVals.push_back((uint32_t)id);
    idxKeys.push_back(k);
  }
  std::vector<RankEntryOnDisk> rankDisk;
  rankDisk.reserve(charRank_.size());
  for (const auto& kv : charRank_) {
    RankEntryOnDisk r{};
    r.charOff = addStr(kv.first); r.charLen = (uint32_t)kv.first.size();
    r.count = (int64_t)kv.second;
    rankDisk.push_back(r);
  }
  std::vector<IndexKeyOnDisk> fkKeys;
  std::vector<uint32_t> fkVals;
  fkKeys.reserve(firstIndex_.size());
  for (const auto& kv : firstIndex_) {
    IndexKeyOnDisk k{};
    k.codeOff = addStr(kv.first); k.codeLen = (uint32_t)kv.first.size();
    k.valOff = (uint32_t)fkVals.size(); k.valCount = (uint32_t)kv.second.size();
    for (size_t id : kv.second) fkVals.push_back((uint32_t)id);
    fkKeys.push_back(k);
  }
  // 3) 源指纹（构建期读当前 7 个 TSV）
  SrcFingerprint fps[7] = {};
  for (int i = 0; i < 7; ++i) {
    std::string buf;
    if (!readFile(dataDir_ + "/" + kSrcNames[i], buf)) {
      if (err) *err = std::string("saveIndex: 无法读取源文件 ") + kSrcNames[i];
      return false;
    }
    SrcFingerprint& f = fps[i];
    std::memset(f.name, 0, sizeof(f.name));
    std::memcpy(f.name, kSrcNames[i], std::strlen(kSrcNames[i]));
    f.srcSize = (uint64_t)buf.size();
    f.srcHash = fnv1a64(buf);
  }
  // 4) 拼装：header(256) + 指纹 + 池 + 各表
  IdxHeader h{};
  std::memset(&h, 0, sizeof(h));
  std::memcpy(h.magic, "ABCIDX01", 8);
  h.version = 1; h.headerSize = 256; h.flags = 0; h.reserved = 0;
  // 诊断计数随 idx 保存，使 idx/tsv 两路径的 lexMissingPy() 一致。
  uint64_t missPy = (uint64_t)wordPyMissing_;
  std::memcpy(h.reserved2, &missPy, 8);
  std::string out;
  out.resize(256, '\0');                                   // header 占位
  h.srcOff = out.size();
  out.append(reinterpret_cast<const char*>(fps), sizeof(fps));
  h.srcCount = 7; h.srcEntrySize = sizeof(SrcFingerprint);
  h.strPoolOff = out.size(); h.strPoolSize = pool.size();
  out += pool;
  h.lexOff = out.size(); h.lexCount = lexDisk.size();
  out.append(reinterpret_cast<const char*>(lexDisk.data()), lexDisk.size() * sizeof(LexEntryOnDisk));
  h.idxKeyOff = out.size(); h.idxKeyCount = idxKeys.size();
  out.append(reinterpret_cast<const char*>(idxKeys.data()), idxKeys.size() * sizeof(IndexKeyOnDisk));
  h.idxValOff = out.size(); h.idxValCount = idxVals.size();
  out.append(reinterpret_cast<const char*>(idxVals.data()), idxVals.size() * sizeof(uint32_t));
  h.rankOff = out.size(); h.rankCount = rankDisk.size();
  out.append(reinterpret_cast<const char*>(rankDisk.data()), rankDisk.size() * sizeof(RankEntryOnDisk));
  h.firstKeyOff = out.size(); h.firstKeyCount = fkKeys.size();
  out.append(reinterpret_cast<const char*>(fkKeys.data()), fkKeys.size() * sizeof(IndexKeyOnDisk));
  h.firstValOff = out.size(); h.firstValCount = fkVals.size();
  out.append(reinterpret_cast<const char*>(fkVals.data()), fkVals.size() * sizeof(uint32_t));
  h.totalFileSize = out.size();
  // 关键顺序（QA P0-2）：先把「除 fileHash 外均已定型」的 header 写入 out，
  // 再算 fileHash（idxFileHash 跳过 fileHash 字段本身），最后回填。
  // 旧写法先算 hash 后 memcpy，导致计算时 header 全 0 占位、落盘后非 0，
  // 运行时重算必然不符 -> idx 路径永远回退 tsv。
  h.fileHash = 0;
  std::memcpy(&out[0], &h, sizeof(h));
  h.fileHash = idxFileHash(out.data(), out.size());
  std::memcpy(&out[0], &h, sizeof(h));
  if (!writeFileBin(path, out.data(), out.size())) {
    if (err) *err = "saveIndex: 写入 abc.idx 失败";
    return false;
  }
  if (err) err->clear();
  return true;
}

std::vector<std::string> Engine::splitPinyin(const std::string& s) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  // 审查 🟡7：编码长度上限 64。超长串不再逐位置回溯（旧 DFS 会沿 397 个音节
  // 逐层试探），也不会再生成几百段的音节序列；超出上限一律当作「切不出音节」。
  // 64 远大于本项目最长实输编码（14）与最长词组拼音，不影响任何正常输入。
  constexpr size_t kMaxSplitLen = 64;
  if (s.empty() || s.size() > kMaxSplitLen) return {};
  const size_t n = s.size();
  // DP + 记忆化：can[pos] 表示 s[pos..n) 能否被完整切成音节。自后向前一次算完，
  // 替代原来「每位置试全部音节、失败即回溯」的指数级 DFS。切不出时 O(n*|syls|)
  // 直接返回空，不再逐层展开。
  std::vector<char> can(n + 1, 0);
  can[n] = 1;
  for (size_t pos = n; pos-- > 0;) {
    for (const std::string& py : syls_) {
      const size_t l = py.size();
      if (pos + l <= n && can[pos + l] && s.compare(pos, l, py) == 0) {
        can[pos] = 1;
        break;
      }
    }
  }
  if (!can[0]) return {};
  // 重建时按 syls_ 原顺序（长度降序、同长度字典序）挑第一个可行音节，
  // 与旧 DFS 找到的「第一个完整切分」逐字一致，保证候选结果零变化。
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos < n) {
    bool found = false;
    for (const std::string& py : syls_) {
      const size_t l = py.size();
      if (pos + l <= n && can[pos + l] && s.compare(pos, l, py) == 0) {
        out.push_back(py);
        pos += l;
        found = true;
        break;
      }
    }
    if (!found) return {};   // can[] 已保证可达，留作防御
  }
  return out;
}

// ── 双拼多读音韵母键：按前一声母消歧（2026-12-07 修复）──────────────────
// 南大双拼若干韵母键一个键对应两种读音，需按声母判断取哪个读法，否则取第一读
// 会顾此失彼（如 o 键在 w 后应读 o=我，在 g 后应读 uo=国）。规则为标准双拼
// 通用声母-韵母搭配约束，与键名/表内顺序无关（爸爸改 tsv 顺序不影响正确性）：
//   o  键 uo/o  : b/p/m/f/w -> o（波坡摸佛我），其余声母 -> uo（多托诺落国阔火…）
//   s  键 ong/iong: j/q/x -> iong（窘穷凶），其余 -> ong（中东风工红…）
//   m  键 ui/ve : j/q/x/y -> ue（决缺学月），n/l -> ve（虐略），其余 -> ui（贵堆推回最…）
//   r  键 iu/er : 零声母 -> er（儿而二），其余 -> iu（六九求牛丢…）
//   c  键 in/uai: g/k/h/zh/ch/sh -> uai（怪快坏拽揣帅），其余 -> in（因今心民…）
//   t  键 iang/uang: g/k/h/zh/ch/sh -> uang（光狂黄庄窗双），其余 -> iang（量江香想…）
//   n  键 un/vn : 恒取 un（vn 读法无独立音节：n/l 的 ü 走 v 键，j/q/x/y 的 ü 拼写 un）
//   d  键 ia/ua : g/k/h/zh/ch/sh -> ua（瓜夸花抓刷），其余 -> ia（家恰下俩…）
static std::string pickFin(const std::string& ini, const std::string& fin) {
  size_t slash = fin.find('/');
  if (slash == std::string::npos) return fin;   // 单读音，直接用
  std::vector<std::string> parts;
  std::string cur = fin;
  size_t p = 0;
  while ((p = cur.find('/')) != std::string::npos) { parts.push_back(cur.substr(0, p)); cur = cur.substr(p + 1); }
  parts.push_back(cur);
  auto has = [&](const char* s) { for (const auto& x : parts) if (x == s) return true; return false; };
  auto in = [&](std::initializer_list<const char*> ss) { for (const char* s : ss) if (ini == s) return true; return false; };
  if (has("o") && has("uo"))        return in({"b","p","m","f","w"}) ? "o" : "uo";
  if (has("ong") && has("iong"))    return in({"j","q","x"}) ? "iong" : "ong";
  if (has("ui") && has("ve"))       return in({"j","q","x","y"}) ? "ue"   // üe 在 j/q/x/y 后写作 ue（jue/que/xue/yue）
                                       : (in({"n","l"}) ? "ve" : "ui");  // n/l 后写 ve（nve/lve），其余 ui
  if (has("iu") && has("er"))       return ini.empty() ? "er" : "iu";
  if (has("in") && has("uai"))      return in({"g","k","h","zh","ch","sh"}) ? "uai" : "in";
  if (has("iang") && has("uang"))   return in({"g","k","h","zh","ch","sh"}) ? "uang" : "iang";
  if (has("un") && has("vn"))       return "un";
  if (has("ia") && has("ua"))       return in({"g","k","h","zh","ch","sh"}) ? "ua" : "ia";
  return parts[0];   // 兜底：第一读
}

std::vector<std::string> Engine::decodeShuangpin(const std::string& code) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  std::vector<std::string> out;
  for (size_t i = 0; i + 1 < code.size(); i += 2) {
    std::string a(1, code[i]), b(1, code[i+1]);
    std::string ini = spIni_.count(a) ? spIni_.at(a) : (a == "o" ? "" : a);
    std::string fin = spFin_.count(b) ? spFin_.at(b) : b;
    fin = pickFin(ini, fin);   // 多读音韵母键按前一声母消歧（2026-12-07）
    out.push_back(ini + fin);
  }
  return out;
}

std::vector<Segment> Engine::parseMixed(const std::string& code) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  std::vector<Segment> segs;
  std::string py, st;
  bool inStroke = false;
  for (char ch : code) {
    if (isStrokeDigit(ch)) { st += ch; inStroke = true; }
    else if (std::isalpha((unsigned char)ch)) {
      if (inStroke) { segs.push_back({py, st}); py.clear(); st.clear(); inStroke = false; }
      py += (char)std::tolower((unsigned char)ch);
    }
  }
  if (!py.empty() || !st.empty()) segs.push_back({py, st});
  return segs;
}

// ── 方案A：动态优先等级 ────────────────────────────────────────────────────
// 只对多字词生效（单字候选仍需严格按字频，de 的首位必须还是「的」）。
//   +2 用户选过（freq_ 里有记录）；
//   +2 与最近一条上屏词有共字，或尾字与候选首字顺接（「拉动」后接「楼层」类）；
//   +1 最近 12 条上屏词里还有别的共字词（每命中一个 +1，最多 +2）。
// 180 上限不变；这个等级只决定「20 页里先装谁」。
int Engine::contextBoost(const std::string& text) const {
  const std::vector<std::string> cs = chars(text);
  if (cs.size() < 2 || cs.size() > 8) return 0;
  int b = 0;
  auto fit = freq_.find(text);
  if (fit != freq_.end() && fit->second > 0) b += 2;
  if (recent_.empty()) return b;
  // W26：用 record() 预计算的字符掩码做按位与，不再为每条最近词构造 chars()。
  unsigned int mask = 0;
  for (const std::string& c : cs) {
    auto it = recentCharMask_.find(c);
    if (it != recentCharMask_.end()) mask |= it->second;
  }
  // 候选自身也在 recent_ 里时不算「与上文共字」
  auto self = recentTextMask_.find(text);
  if (self != recentTextMask_.end()) mask &= ~self->second;
  const unsigned int backBit = 1u << (recent_.size() - 1);
  const bool lastShared = (mask & backBit) != 0;
  const int sharedOthers = __builtin_popcount(mask & ~backBit);
  if (b < 6) b += sharedOthers;
  if (b > 6) b = 6;
  if (lastShared) b += 2;
  // 顺接：上一词尾字 == 本词首字（「计算机」->「机会」）
  const std::vector<std::string> pw = chars(recent_.back());
  if (!pw.empty() && pw.back() == cs.front()) b += 1;
  return b > 6 ? 6 : b;
}

// W26：recent_ 变化时重建字符/整词位掩码（最多 12 条，unsigned int 足够）。
void Engine::rebuildRecentMasks() {
  recentCharMask_.clear();
  recentTextMask_.clear();
  for (size_t i = 0; i < recent_.size() && i < 32; ++i) {
    const unsigned int bit = 1u << i;
    recentTextMask_[recent_[i]] |= bit;
    for (const std::string& c : chars(recent_[i])) recentCharMask_[c] |= bit;
  }
}

void Engine::pushCandidate(std::vector<Candidate>& out,
                           std::unordered_map<std::string, int>& seen,
                           const std::string& text, const std::string& hint,
                           int type, long long base) const {
  if (text.empty() || seen.count(text)) return;
  seen[text] = 1;
  long long f = 0;
  auto it = freq_.find(text);
  if (it != freq_.end()) f = it->second;
  const size_t n = charCount(text);
  // 词频按对数压缩：选一次只把该词轻轻往前带（+120），避免一次选择长期霸榜
  const long long fBoost = f > 0 ? (long long)(std::log10((double)f + 1.0) * 400.0) : 0;
  Candidate c;
  c.text = text; c.hint = hint; c.type = type;
  c.score = fBoost + (type == 2 ? 200 : 0) + (n >= 2 ? 100 : 0) + base;
  c.boost = (n >= 2 && (type == 1 || type == 2)) ? contextBoost(text) : 0;
  out.push_back(c);
}

// 词组的排序：同 type 内优先词长（4字>3字>2字>1字），再按分，再按字。
static bool sortCandidates(const Candidate& a, const Candidate& b) {
  auto pri = [](int t) -> int {
    return t == 3 ? 40 : t == 2 ? 30 : t == 1 ? 20 : t == 0 ? 10 :
           t == 5 ? 5 : t == 6 ? 3 : 1;
  };
  int pa = pri(a.type), pb = pri(b.type);
  if (pa != pb) return pa > pb;
  // 方案A：同类型内，动态优先（用户词频/上下文）先于词长。
  // 没有上下文时 boost 全为 0，4>3>2>1 的默认规则原样保留。
  if (a.boost != b.boost) return a.boost > b.boost;
  if (pa >= 20) {
    const size_t la = charCount(a.text), lb = charCount(b.text);
    if (la != lb) return la > lb;
  }
  if (a.score != b.score) return a.score > b.score;
  return a.text < b.text;
}
// 只要分数：单音节码下「单字频率优先」是已经排好序的局部顺序，
// 按 type 排序的重叠会把它打乱（比如把同码的二字词压到「的」之上）。
static bool scoreDesc(const Candidate& a, const Candidate& b) {
  if (a.score != b.score) return a.score > b.score;
  return a.text < b.text;
}
// 多音节长码的词组排序：先 score（词频 + 码覆盖率），再词长。
// 避免"十一个"这类吃中间碎片的词霸榜，把覆盖率最高/词频最高的真词排在前面。
static bool sortWordsScoreFirst(const Candidate& a, const Candidate& b) {
  if (a.boost != b.boost) return a.boost > b.boost;
  if (a.score != b.score) return a.score > b.score;
  const size_t la = charCount(a.text), lb = charCount(b.text);
  if (la != lb) return la > lb;
  return a.text < b.text;
}

// ── 审查 🟡5：唯一比较器入口 ───────────────────────────────────────────────
// 三套底层比较器退化为「模式实现」，不再各自决定最终顺序：
//   · convert 末尾只在这里按模式选一次比较器；
//   · pinyinCandidates 的 cap 截断预筛复用同一个 CandidateCmp，
//     保证「截断保留的 180 条」就是「最终排序的前 180 条」。
// 改排序规则只需改本函数，不必再猜「中间排一次、末尾谁推翻了谁」。
static bool candidateLess(SortMode mode, const Candidate& a, const Candidate& b) {
  switch (mode) {
    case SortMode::kSingleSyllable:
      // 单音节码：局部顺序已是「单字频率优先」，只按分数排；de 首位仍是「的」。
      return scoreDesc(a, b);
    case SortMode::kLongCode: {
      // 多音节长码：组内先分后词长（sortWordsScoreFirst），让全池最高分的真词
      // 居首（woshiyigexuesheng 的「一个」469 压住「十一个」441）。
      // 先做「词组 vs 单字」分组：sortWordsScoreFirst 不区分 type，直接用于合并池
      // 会让单字「一」(735) 压过词组，违反红线 4「多音节码词组优先、单字在后」。
      const bool wa = (a.type == 1 || a.type == 2 || a.type == 3);
      const bool wb = (b.type == 1 || b.type == 2 || b.type == 3);
      if (wa != wb) return wa;   // 一真一假时：词组在前（cppcheck 建议：布尔差直接返回，不用关系比较）
      return sortWordsScoreFirst(a, b);
    }
    case SortMode::kAbbr: {
      // 逐字简拼/混拼整串（wmzss/womenss）：爸爸裁定 2026-11-16——**字数优先、同字数
      // 再按词频**：词组之间先比汉字数（4字>3字>2字），汉字数相同才比词频分数；
      // 单字（type 0）一律垫底。词组池只收词库真实收录的 type 1/2，不造词。
      const bool wa = (a.type == 1 || a.type == 2 || a.type == 3);
      const bool wb = (b.type == 1 || b.type == 2 || b.type == 3);
      if (wa != wb) return wa;                // 词组永远排在单字前
      if (wa) {
        const size_t la = charCount(a.text), lb = charCount(b.text);
        if (la != lb) return la > lb;         // 字数优先：4字>3字>2字
        return sortWordsScoreFirst(a, b);     // 同字数再按词频（分数）
      }
      return scoreDesc(a, b);                 // 单字垫底，按分数
    }
    case SortMode::kDefault:
    default:
      break;
  }
  return sortCandidates(a, b);
}
struct CandidateCmp {
  SortMode mode;
  bool operator()(const Candidate& a, const Candidate& b) const {
    return candidateLess(mode, a, b);
  }
};

// ── 候选后处理层（Filter 层，吸收清风 Rime 的架构优点）─────────────────────
// 候选生成（pinyinCandidates）只负责产出候选；截断 / 保留 / 合并顺序策略集中
// 在本函数一处实现，由调用方用 CandidatePolicy 显式声明。旧实现把这套逻辑内嵌在
// pinyinCandidates 末尾，改策略就要动候选生成代码，本轮两个回归 bug（分组 merge
// 误用 seen、小 cap 调用点被放大到 180）正源于此。
std::vector<Candidate> applyCandidatePolicy(const std::vector<Candidate>& in,
                                           const CandidatePolicy& pol,
                                           SortMode mode,
                                           const std::unordered_set<std::string>* userWords) {
  if (!pol.enabled) return in;
  std::vector<Candidate> out = in;

  // 用户词优先（清风 PreferUserPhrase）：把用户自造词/高频词稳定提到最前。
  // 默认关闭，保持既有输出完全不变；需要时由调用方在 policy 里开启。
  if (pol.userFirst && userWords && !out.empty())
    std::stable_partition(out.begin(), out.end(),
                          [&](const Candidate& c) { return userWords->count(c.text) != 0; });

  // 总上限：有限值 = 「取前 N 条」精简路径（如简拼+笔形补码打错的兜底 cap=9）。
  // 这条路径**不做字数分组**——那是有意的「取前 N 条」语义，分组反而会把
  // cap=9 的兜底错误放大到 180 条。
  if (pol.totalCap < SIZE_MAX) {
    const size_t cap = std::min<size_t>(pol.totalCap, out.size());
    // nth_element 要求 nth ∈ [first,last)；cap == size 时 nth==end 属未定义行为
    if (cap < out.size())
      std::nth_element(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(cap),
                       out.end(), CandidateCmp{mode});
    out.resize(cap);
    return out;
  }

  // 字数分组保留：1/2/3/4/5 字各自最多 groupCap 条（词库有 180+ 就 180，只有
  // N 条就 N 条，不虚增）。各组互不挤占，不丢词库原有词字——这是「不丢词」口径。
  std::vector<Candidate> by1, by2, by3, by4, by5;
  for (const Candidate& c : out) {
    const size_t n = charCount(c.text);
    (n <= 1 ? by1 : n == 2 ? by2 : n == 3 ? by3 : n == 4 ? by4 : by5).push_back(c);
  }
  auto trim = [&](std::vector<Candidate>& g) {
    if (g.size() > pol.groupCap) {
      std::sort(g.begin(), g.end(), CandidateCmp{mode});
      g.resize(pol.groupCap);
    }
  };
  trim(by1); trim(by2); trim(by3); trim(by4); trim(by5);
  // 合并：单音节单字优先、多音节词组优先（最终顺序仍由 convert 末尾的唯一
  // 排序决定，此处只决定「保留哪些词」）。各组由 out 按字数划分，内部已由
  // pushCandidate 去重、组间字数不同天然互不相交，故用独立 seen2 去重即可——
  // 绝不能复用生成阶段的外层 seen（那里已把词组标为已见，复用会把词组整批判空）。
  out.clear();
  std::unordered_map<std::string, int> seen2;
  auto merge = [&](const std::vector<Candidate>& g) {
    for (const Candidate& c : g) {
      if (seen2.count(c.text)) continue;
      seen2[c.text] = 1;
      out.push_back(c);
    }
  };
  if (pol.singleSylFirst) { merge(by1); merge(by2); merge(by3); merge(by4); merge(by5); }
  else                     { merge(by2); merge(by3); merge(by4); merge(by5); merge(by1); }
  return out;
}

// ── 候选输出主路（两池：词组池 + 单字池）───────────────────────────────────
// 一行编码对应一次完整输入：
//   词组池：把 code 拆成完整音节后，按连续音节子串（2~4 音节）拼出全拼，
//          只在词库中真实存在的词/短句里挑，不造词、不组句；
//   单字池：每个音节对应的每个汉字都列出来，按频率排序（单字频率优先）。
//   退路：码切不出完整音节（简拼/外码如 dxk）时，退回单字母候选池，
//         按字母出高频单字，绝不给用户真空。
// 输出顺序：多音节先词组（高覆盖率/词频优先）、单字在后；单音节码单字频率优先
//          （如 de 首位是单字"的"，不是"第二"）；合并后去重，最多 180 条（20页x9）。
// cap 默认 180（20页×9）。音形混拼的候选源要按笔形精确定位，
// 会传更大的 cap 先取全量同码词，最终 convert 仍统一截到 180。
std::vector<Candidate> Engine::pinyinCandidates(
    const std::string& code, const CandidatePolicy& policy,
    const std::function<bool(const std::string&)>* prefilter,
    const std::vector<std::string>* sylHint) const {
  std::vector<Candidate> out;
  std::unordered_map<std::string, int> seen;
  // 音形混拼（prefilter 非空）时，生成阶段就按笔形码预过滤，只放行命中的文本，
  // 避免先放大候选源再逐条做逐字 DFS（审查 🟡7）。
  auto allowed = [&](const std::string& t) -> bool {
    return !prefilter || (*prefilter)(t);
  };
  // 「该码在词库/单字表里有没有源」不受预过滤影响：退路分支必须按未过滤的源
  // 判断，否则预过滤后 words 变空会误触发退路、凭空多出单字母候选。
  bool hadSource = false;

  // 1. 强制记忆（最高分，先于一切）
  for (const std::string& w : (custom_.count(code) ? custom_.at(code) : std::vector<std::string>{}))
    if (allowed(w)) pushCandidate(out, seen, w, "自定义", 3, 900);

  // 2. 词组池：整条 code 全拼串 + 连续音节子串，词库里真实收录才出（不复用 DFS 造词）
  std::vector<Candidate> words;
  std::unordered_map<std::string, int> seenWords;
  bool multiSyl = false;
  std::vector<std::string> syy;
  if (sylHint != nullptr) {
    // P1：复用调用方（convert）已算好的音节切分，避免同码重复 splitPinyin
    syy = *sylHint;
    multiSyl = syy.size() > 1;
  } else if (code.size() > 1) {
    syy = splitPinyin(code);
    multiSyl = syy.size() > 1;
  }
  // 逐字简拼/混拼整串（wmzss/womenss）：全拼音节切不出（syy 空）但每个字符可当
  // 一个字声母。词组池按字符子区间查 index_，单字池按码位出该字母字（爸爸裁定
  // 2026-11-15）。全拼码 syy 非空，abbrMode 恒 false，走既有路径不受影响。
  const bool abbrMode = syy.empty() && isAbbrLetters(code);
  auto pushWord = [&](const std::string& fullPy, size_t len) {
    auto it = index_.find(fullPy);
    if (it == index_.end()) return;
    hadSource = true;   // 索引里有该码的词条（即使全被笔形预过滤挡掉）
    for (size_t id : it->second) {
      if (id == SIZE_MAX || id >= lex_.size()) continue;
      const Lex& L = lex_[id];
      if (L.type != 1 && L.type != 2) continue;   // 只收词和短句，不造词
      if (!allowed(L.text)) continue;             // 🟡7 生成阶段按笔形预过滤
      // 覆盖率奖励 = 200 x (本词覆盖的音节数 / 整条码音节数)：覆盖音节越多的词，
      // 这一项得分越高。审查 💭11/🟡5：旧注释写成「让一个/学生压得住十一个」，
      // 与公式方向正好相反，此处如实描述公式。它只是「整条码匹配度」的加分项，
      // 总分还含词频项；不再承担压住长词的职责——长码最终顺序统一由 convert
      // 末尾的 sortWordsScoreFirst（先分后词长）决定，分高的「一个」自然居首。
      long long coverage = 0;
      if (multiSyl && !syy.empty())
        coverage = (long long)(200.0 * len / syy.size());
      pushCandidate(words, seenWords, L.text, fullPy, L.type,
                    200 + (long long)(std::log10((double)L.w + 1.0) * 20.0) + coverage);
    }
  };
  pushWord(code, syy.size());
  if (multiSyl) {
    for (size_t i = 0; i < syy.size(); ++i) {
      for (size_t len = 2; i + len <= syy.size() && len <= 4; ++len) {
        std::string full;
        for (size_t k = i; k < i + len; ++k) full += syy[k];
        pushWord(full, len);
      }
    }
  }
  // 逐字简拼/混拼码（wmzss/womenss）：全拼音节切不出，把 code 按「每字符=一字声母」
  // 做**开头锚定**子区间（仅 i=0，长度 2~4 字；zh/ch/sh 双字母声母占 2 字符天然覆盖），
  // 子区间子串直接查 index_（词库已登记全拼/简拼/混拼的逐字组合 key，"我们"有 wm/
  // women/wmen/wom），命中词库真实收录的词才入池。
  // 只取开头锚定、不取中间任意子串（如 zss）：简拼缩写歧义远大于全拼，中间子串会
  // 捞出「至少是(zss)」「在宿舍(zss)」这类跟用户意图无关的词，让"我们"排不上首。
  // 中间段（再/试试）是用户确认"我们"后 m_left 推进成新的开头时再匹配的。
  if (abbrMode) {
    const size_t n = code.size();
    for (size_t len = 2; len <= 4 && len <= n; ++len)
      pushWord(code.substr(0, len), len);
  }
  // 审查 🟡5：这里不再排序。每个候选的 type / boost / score / 覆盖率标签已在
  // pushCandidate 里打好（「只打标签不排序」）；最终顺序由 convert 末尾的唯一
  // 比较器决定。下面的 cap 截断也用同一比较器做 nth_element「按标签取前 N」，
  // 不是第二套排序规则，不会出现「中间排一次、末尾又推翻」。

  // 3. 单字池 / 单字母：code 拆开后每个音节对应的每个汉字按频率列出
  std::vector<Candidate> charsPool;
  std::unordered_map<std::string, int> seenChars;
  if (code.size() == 1) {
    auto sl = singleLetterCandidates(code);
    for (const Candidate& c : sl)
      if (allowed(c.text)) pushCandidate(charsPool, seenChars, c.text, c.hint, 0, c.score);
  } else if (abbrMode) {
    // 简拼/混拼码（wmzss/womenss）单字池：只出活动段**第一码位**的声母字（爸爸
    // 裁定 2026-11-16：不要拆全部字母各出所有字堆进候选，只对"当前可编辑、可
    // 选择候选字编码段"的首字出声母候选）。
    //   sh    -> sh 双声母 -> 上/生/设/社…（裁定②：sh 候选含单字"上"，在词组"生活"后）
    //   wmzss -> w 声母    -> 我/无/问/文…（活动段"wmz"首字 w）
    // 第一码位声母：code 以 sh/zh/ch 开头取 2 字母（双声母占 2），否则取 1 字母。
    const std::string lead =
        (code.size() >= 2 &&
         (sw(code, "sh") || sw(code, "zh") || sw(code, "ch")))
            ? code.substr(0, 2)
            : code.substr(0, 1);
    auto sl = singleLetterCandidates(lead);
    for (const Candidate& c : sl)
      if (allowed(c.text)) pushCandidate(charsPool, seenChars, c.text, c.hint, 0, c.score);
  } else {
    for (const std::string& s : syy) {
      auto p = py2hz_.find(s);
      if (p == py2hz_.end()) continue;
      hadSource = true;
      for (const std::string& c : chars(p->second)) {
        if (!allowed(c)) continue;              // 🟡7 生成阶段按笔形预过滤
        long long rk = 0;
        auto cr = charRank_.find(c);
        if (cr != charRank_.end()) rk = cr->second;
        long long sc = 340 + (long long)(std::log10((double)rk + 1.0) * 55.0) + freqBonus(c);
        if (sc < 340) sc = 340;
        pushCandidate(charsPool, seenChars, c, s, 0, sc);
      }
    }
    // 审查 🟡5：单字池同样只打标签不排序，最终顺序由 convert 末尾统一决定。
  }

  // 4. 退路：整码无词、音节切不下去（简拼/外码如 dxk），退回单字母候选池出高频单字；
  //    退路不抢整码候选：只要词组池或单字池出来货，就不走退路，用户看到的依然是
  //    "计算机""最高人民"这类真实词，而不是被打散的声母单字。
  const bool noSource = prefilter ? !hadSource : (words.empty() && charsPool.empty());
  if (noSource && syy.empty() && code.size() > 1) {
    // 审查 🟡7：退路会对每个字母重算「全字表扫描 + 排序」，而长串里字母高度重复
    // （34 个 c / 400 个 a）。按字母缓存一次即可，候选项与顺序逐字不变，
    // 这是实测 34 个 c 从 ~20ms 降到 <1ms 的关键（splitPinyin 本身仅 0.0016ms）。
    std::unordered_map<char, std::vector<Candidate>> letterCache;
    for (char c : code) {
      auto ci = letterCache.find(c);
      if (ci == letterCache.end()) {
        std::string s(1, c);
        ci = letterCache.emplace(c, singleLetterCandidates(s)).first;
      }
      for (const Candidate& x : ci->second)
        if (allowed(x.text)) pushCandidate(out, seen, x.text, "按字母退路", 0, x.score);
    }
    if (!out.empty()) {
      // 总上限路径（如 cap=9 兜底）在退路就按 totalCap 截断；分组路径
      // （totalCap=SIZE_MAX）不在此截断，交给 applyCandidatePolicy 分组处理。
      if (policy.totalCap < SIZE_MAX && out.size() > policy.totalCap) {
        const SortMode mode = sortModeOf(code, syy.size());
        std::nth_element(out.begin(),
                         out.begin() + static_cast<std::ptrdiff_t>(policy.totalCap),
                         out.end(), CandidateCmp{mode});
        out.resize(policy.totalCap);
      }
      return out;
    }
  }

  // 5. 单音节码单字频率优先，多音节码词组优先。
  // W27：词组与单字池合并到同一个 seen 去重，先入者优先，不再依赖后置 merge 兜底。
  bool singleSyl = (code.size() == 1) || (multiSyl ? syy.size() == 1 : true);
  if (code.size() == 1) singleSyl = true;
  auto mergePool = [&](const std::vector<Candidate>& first,
                       const std::vector<Candidate>& second) {
    for (const Candidate& c : first) {
      if (seen.count(c.text)) continue;
      seen[c.text] = 1;
      out.push_back(c);
    }
    for (const Candidate& c : second) {
      if (seen.count(c.text)) continue;
      seen[c.text] = 1;
      out.push_back(c);
    }
  };
  if (!singleSyl) mergePool(words, charsPool);
  else            mergePool(charsPool, words);

  // 排序 / 截断 / 合并顺序已抽到 applyCandidatePolicy（Filter 层，吸收清风 Rime）。
  // pinyinCandidates 只负责「生成候选」，不再内嵌保留策略。策略由调用方在
  // CandidatePolicy 里显式声明：groupCap（按字数分组上限）/ totalCap（取前 N 条
  // 精简路径）/ singleSylFirst（合并顺序）/ userFirst（用户词优先）。
  return out;
}

// 单字母候选：扫描所有以该字母开头的音节，每个音节取**全部**字：
// 智能 ABC 的单字母候选本来就以丰富著称，把 `hong` 里第 9 个「红」
// 这种常用字扔掉违逆用户预期（用户说 h 下面不出 红、hty 打不到红太阳）。
// 每个音节全量入表，统一在 topK 候选中排队；字位再多也轮不到的是低频怪字。
std::vector<Candidate> Engine::singleLetterCandidates(const std::string& code) const {
  std::vector<Candidate> out;
  // 单字母（w/h）或双字母声母（sh/zh/ch）：按声母前缀匹配 py2hz_ 音节。
  // sh/zh/ch 占 2 字母（智能 ABC 惯例 sh4x=实+现），须整段匹配才算该声母；
  // 其余双字母串（如 dxk 的 dx）不是声母，拒绝、返回空（不退路乱出字）。
  const bool isLead = code.size() == 1;
  const bool isSyl = code.size() == 2 &&
                     (sw(code, "sh") || sw(code, "zh") || sw(code, "ch"));
  if (!isLead && !isSyl) return out;
  auto prefixHit = [&](const std::string& py) -> bool {
    if (py.empty()) return false;
    if (isLead) return py[0] == code[0];
    return py.size() >= 2 && py[0] == code[0] && py[1] == code[1];
  };
  struct Hit { std::string ch; long long score = 0; };
  std::vector<Hit> hits;
  for (const auto& kv : py2hz_) {
    if (!prefixHit(kv.first)) continue;
    for (const std::string& c : chars(kv.second)) {
      long long rk = 0;
      auto cr = charRank_.find(c);
      if (cr != charRank_.end()) rk = cr->second;
      // 单字母候选排序以字频表（kFreqOrder）为准，词库使用次数仅作微扰：
      // 若把 charRank 权重开得和字频一样，「大」这类在词库里反复出现的字会被
      // 撑到最前，真正的「的」反而掉到后面（用户要求 de 首位是「的」）。
      // 审查 💭11：旧注释在此残留半句英文 "Multi will"，已补全为完整中文说明。
      const long long sc = 300 - (long long)kv.first.size() * 12
                         + (long long)(std::log10((double)rk + 1.0) * 20.0)
                         + freqBonus(c);
      hits.push_back({c, sc});
    }
  }
  std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
    return a.score != b.score ? a.score > b.score : a.ch < b.ch;
  });
  std::unordered_map<std::string, int> seen;
  // 爸爸 2026-12-07：单字候选调到 180——单拼/声母列出尽可能多的该声母高频字，
  // 不再封顶 18 条。上面 hits 已扫描该字母开头的所有音节、每个音节的全部字，
  // 全量入表发生在收集阶段；这里 180 是「该字母高频字清单」的展示宽度上限
  // （20 页 x 9），与 convert 的 180 候选上限口径一致。
  constexpr size_t kSingleLetterTopK = 180;
  for (const Hit& h : hits) {
    if (out.size() >= kSingleLetterTopK) break;
    if (seen.count(h.ch)) continue;
    seen[h.ch] = 1;
    out.push_back({h.ch, code, 0, h.score});
  }
  return out;
}

// ── 方案B：简拼 + 尾部笔形补码 ──────────────────────────────────────────────
// 形如 ld7（拉动：首字「拉」首笔 7）、js7（警示：首字「警」首笔 7）。
// 走词库全量索引，不经过 pinyinCandidates 的 180 截断，把几百条同码词压到十几条；
// 首字笔形命中优先，次字/尾字命中兜底；出的仍是词库真实收录的词，不造词。
std::vector<Candidate> Engine::abbrStrokeCandidates(const std::string& abbr,
                                                    const std::string& stroke) const {
  std::vector<Candidate> exact, loose;
  std::unordered_map<std::string, int> seenExact;
  auto it = index_.find(abbr);
  if (it != index_.end()) {
    std::unordered_map<std::string, int> seenLoose;   // 只在本 if 内使用，收窄作用域
    for (size_t id : it->second) {
      if (id == SIZE_MAX || id >= lex_.size()) continue;
      const Lex& L = lex_[id];
      if (L.type != 1 && L.type != 2) continue;
      const std::vector<std::string> cs = chars(L.text);
      if (cs.empty()) continue;
      const long long base = 300 + (long long)(std::log10((double)L.w + 1.0) * 20.0);
      if (strokeHit(cs.front(), stroke))
        pushCandidate(exact, seenExact, L.text, abbr + stroke, L.type, base + 60);
      else if (cs.size() >= 2 &&
               (strokeHit(cs[1], stroke) || strokeHit(cs.back(), stroke)))
        pushCandidate(loose, seenLoose, L.text, abbr + stroke, L.type, base);
    }
  }
  std::sort(exact.begin(), exact.end(), sortCandidates);
  std::sort(loose.begin(), loose.end(), sortCandidates);
  // 智能 ABC 经典音形里补码也可能描述「次字」（cc71 -> 长城，城=71135），
  // 所以次字/尾字命中不能丢，只把它们排在首字命中之后：
  // 用首字补码时目标词仍在最前，翻页代价不增加；经典次字补码也照样命中。
  for (const Candidate& c : loose)
    if (!seenExact.count(c.text)) exact.push_back(c);
  // 补码打错时不给用户空窗：退回该简拼码的高频真词（仍不造词）
  if (exact.empty()) {
    // 「取前 9 条」精简路径：totalCap=9 让 Filter 层直接取前 9，不做字数分组。
    CandidatePolicy pol; pol.totalCap = 9;
    const std::vector<Candidate> gen = pinyinCandidates(abbr, pol);
    const SortMode mode = sortModeOf(abbr, splitPinyin(abbr).size());
    const std::vector<Candidate> fb = applyCandidatePolicy(gen, pol, mode);
    for (const Candidate& c : fb) exact.push_back(c);
  }
  if (exact.size() > 180) exact.resize(180);
  return exact;
}

std::vector<Candidate> Engine::mixedCandidates(const std::string& code,
                                               const std::vector<Segment>& segs) const {
  std::string py;
  std::vector<std::string> st;
  for (const Segment& s : segs) { py += s.py; if (!s.stroke.empty()) st.push_back(s.stroke); }
  // 方案C2 + 审查 🟡7：逐字音形码的拼音段若是简拼（js / zj，切不出完整音节），
  // 同码词动辄数百条，180 上限会把「警示 / 整洁」这类中低频真词永久埋掉。
  // 旧实现用固定 cap=20000 先把候选源无界放大，再逐条做笔形过滤和逐字 DFS。
  // 实测（本轮探针）：三段实输全部音形码的候选源全量最多 607 条、笔形命中
  // 最多 212 条，20000 全无必要。改为「生成阶段按笔形预过滤 + 预过滤后取前 N」：
  //   · strokePrefilter 让 pinyinCandidates 只放行笔形命中的文本，未命中的连
  //     候选对象都不生成，也就不会进入 convert::strict 的逐字回溯；
  //   · kPrefilterCap = 512 是预过滤后的候选源上限 N（命中上界 212，留 2 倍余量，
  //     仍比 20000 小一个数量级），最终 convert 统一截到 180。
  const std::function<bool(const std::string&)> strokePrefilter =
      [&](const std::string& text) -> bool {
    const std::vector<std::string> cs = chars(text);
    if (cs.empty()) return false;
    for (size_t i = 0; i < segs.size() && i < cs.size(); ++i) {
      if (segs[i].stroke.empty()) continue;
      if (strokeHit(cs[i], segs[i].stroke)) return true;
    }
    // 单段带笔形时兼容「整词拼音 + 尾字笔形」的用法（如 shixian1）
    if (segs.size() == 1 && !segs[0].stroke.empty() && cs.size() > 1)
      if (strokeHit(cs.back(), segs[0].stroke)) return true;
    return false;
      };
  // 原 kPrefilterCap=512 是「预过滤后的候选源上限」（≥180 → 走按字数分组截断）。
  // 映射到 Filter 层策略：分组上限 180（每组）、totalCap 无限。
  CandidatePolicy pol; pol.groupCap = 180;
  const std::vector<std::string> syy = splitPinyin(py);
  const bool multiSyl = syy.size() > 1;
  pol.singleSylFirst = (py.size() == 1) || (multiSyl ? syy.size() == 1 : true);
  std::vector<Candidate> base = applyCandidatePolicy(
      pinyinCandidates(py, pol, &strokePrefilter), pol, sortModeOf(py, syy.size()));
  std::vector<Candidate> out;
  out.reserve(base.size());
  // base 已在生成阶段按笔形预过滤（与旧版下方 for 循环的判据逐条一致），
  // 这里只统一改写 hint / type；命中项才进入后续 strict 的逐字 DFS。
  for (const Candidate& c : base) {
    Candidate x = c;
    x.hint = code;
    x.type = 5;
    out.push_back(x);
  }
  // 单段「首字拼音 + 次字笔形」的智能 ABC 词联想：dian3514 -> 电脑。
  // 用户只打首字拼音，后面用笔形码限定，需要到词库里补全完整词条。
  if (segs.size() == 1 && !segs[0].py.empty() && !segs[0].stroke.empty()) {
    const std::string& py0 = segs[0].py;
    const std::string& st0 = segs[0].stroke;
    std::unordered_map<std::string, int> seen2;
    for (const Candidate& c : out) seen2[c.text] = 1;
    // 只扫「首字读音 == py0」的词条：先由读音查到首字，再由首字查到词条，
    // 不再遍历整个词库（十万级）——原来一次转换要 40ms。
    std::vector<size_t> ids;
    auto pit = py2chars_.find(py0);
    if (pit != py2chars_.end()) {
      for (const std::string& ch : pit->second) {
        auto fit = firstIndex_.find(ch);
        if (fit == firstIndex_.end()) continue;
        ids.insert(ids.end(), fit->second.begin(), fit->second.end());
      }
    }
    for (size_t id : ids) {
      if (id >= lex_.size()) continue;
      const Lex& L = lex_[id];
      if (seen2.count(L.text)) continue;
      std::vector<std::string> cs = chars(L.text);
      if (cs.size() < 2 || cs.size() > 6) continue;
      if (!strokeHit(cs[1], st0) && !strokeHit(cs.back(), st0)) continue;
      seen2[L.text] = 1;
      // 词联想只是「单字音形没命中时的补充」，分数必须压在单字候选之下：
      // 原来用 f*1000 直接把「中不中」顶到「中」前面，音形输入等于废了。
      long long f = freq_.count(L.text) ? freq_.at(L.text) : 0;
      long long sc = 200 + (long long)(std::log10((double)f + 1.0) * 160.0);
      out.push_back({L.text, code, 5, sc});
    }
  }
  std::sort(out.begin(), out.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
  return out;
}


std::vector<Candidate> Engine::pureStroke(const std::string& digits, const char* hintPrefix) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  std::vector<Candidate> out;
  std::unordered_map<std::string, int> seen;
  const std::string prefix = hintPrefix ? hintPrefix : "u";
  for (const auto& kv : strokes_) {
    bool hit = sw(kv.second, digits);
    long long bonus = (kv.second == digits) ? 300 : 0;
    auto a = strokeAlias_.find(kv.first);
    if (a != strokeAlias_.end() && sw(a->second, digits)) {
      hit = true;
      if (a->second == digits) bonus = 300;
    }
    if (hit) pushCandidate(out, seen, kv.first, prefix + digits, 5, bonus);
  }
  // 0-diff 关键（二轮热文件 2026-12-10）：纯笔形命中可达数千条且 score 多为 0，
  // 若无 tiebreak，std::sort 对相等元素的选取顺序取决于 strokes_（unordered_map）
  // 的迭代顺序；全量回退路径 prepare() 调用两次会改变该迭代顺序，导致截断到 300
  // 时热文件快路与全量路径选出不同子集（u1/3 实测 diff=292/295）。用 text 全序做
  // tiebreak，使「按分数截断」与 strokes_ 迭代顺序无关 -> 两路径逐位 0 diff。
  std::sort(out.begin(), out.end(), [](const Candidate& a, const Candidate& b) {
    return a.score != b.score ? a.score > b.score : a.text < b.text;
  });
  if (out.size() > 300) out.resize(300);  // 与 convert 的候选上限一致，短码前缀也尽量不丢字
  return out;
}

std::vector<Candidate> Engine::symbols(const std::string& code) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  std::vector<Candidate> out;
  if (!code.empty() && code[0] >= '1' && code[0] <= '9') {
    std::string page = kPages[code[0] - '1'];
    for (const std::string& c : chars(page)) out.push_back({c, "v" + std::string(1, code[0]), 4, 0});
  } else {
    // v + 英文：直接上屏后面的字母串
    out.push_back({code, "v-英文", 4, 0});
  }
  return out;
}

// ── i / I 中文数字 ────────────────────────────────────────────────────────
// 智能 ABC 的 i 模式不是逐位念数字，而是「按数值读，可带单位/量词」：
//   i123    -> 一百二十三      i1005  -> 一千零五      i10000 -> 一万
//   i3w5q   -> 三万五千        i1g    -> 一个          i2016  -> 二千零一十六
//   i2016n  -> 二〇一六年（年按位读）                 i1.5   -> 一点五
//   i-1     -> 负一            i1+2   -> 一加二
// 大写 I 同一套规则，数字用壹贰叁、位值用拾佰仟。

// 四位以内一组的读法：1234 -> 一千二百三十四，1005 -> 一千零五
static std::string cnGroup4(long long g, const char** d, const char* zc,
                            const char* u1, const char* u2, const char* u3) {
  std::string r;
  bool zero = false;
  const int v[4] = {(int)(g / 1000), (int)((g / 100) % 10),
                    (int)((g / 10) % 10), (int)(g % 10)};
  const char* u[4] = {u1, u2, u3, ""};
  for (int i = 0; i < 4; ++i) {
    if (v[i]) {
      if (zero && !r.empty()) r += zc;   // 中间夹零：补一个「零」
      r += d[v[i]];
      r += u[i];
      zero = false;
    } else if (!r.empty()) {
      zero = true;
    }
  }
  return r;
}

// 数值读法（按 亿 / 万 / 个 三段，段内补零）
static std::string cnNumber(long long n, bool upper) {
  const char** d = upper ? kBig : kSmall;
  const char* zc = "零";
  const char* u1 = upper ? "仟" : "千";
  const char* u2 = upper ? "佰" : "百";
  const char* u3 = upper ? "拾" : "十";
  if (n == 0) return zc;
  // 十 ~ 十九按中文习惯读「十二」而不是「一十二」
  if (n > 10 && n < 20) return std::string(u3) + d[n - 10];
  if (n == 10) return u3;
  std::string s;
  const long long yi  = n / 100000000LL;
  const long long wan = (n / 10000LL) % 10000LL;
  const long long low = n % 10000LL;
  bool started = false;
  if (yi) { s += cnNumber(yi, upper); s += "亿"; started = true; }
  if (wan) {
    if (started && wan < 1000) s += zc;   // 高位有值、本组不足千 -> 补零
    s += cnGroup4(wan, d, zc, u1, u2, u3);
    s += "万";
    started = true;
  }
  if (low) {
    if (started && low < 1000) s += zc;
    s += cnGroup4(low, d, zc, u1, u2, u3);
  }
  return s;
}

// 逐位读（年份用）：2016 -> 二〇一六
static std::string cnByDigit(const std::string& digits, bool upper) {
  const char** d = upper ? kBig : kSmall;
  std::string s;
  for (char c : digits)
    if (c >= '0' && c <= '9') s += d[c - '0'];
  return s;
}

// i 后面的单位 / 量词：数值单位（s 十 b 百 q 千 w 万 y 亿）与量词（g 个 n 年 …）
static const char* cnUnitOf(char k, bool upper) {
  switch (k) {
    case 's': return upper ? "拾" : "十";
    case 'b': return upper ? "佰" : "百";
    case 'q': return upper ? "仟" : "千";
    case 'w': return "万";
    case 'y': return "亿";
    case 'g': return "个";
    case 'n': return "年";
    case 'r': return "日";
    case 't': return "吨";
    case 'k': return "克";
    case 'm': return "米";
    case 'f': return "分";
    case 'j': return "斤";
    case 'l': return "里";
    case 'h': return "时";
    default:  return nullptr;
  }
}

std::vector<Candidate> Engine::chineseNumber(const std::string& code, bool upper) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  std::vector<Candidate> out;
  if (code.empty()) return out;
  std::string s;
  bool neg = false;
  size_t i = 0;
  if (code[0] == '-') { neg = true; ++i; }   // 前导负号 = 负数；句中 '-' 仍读「减」
  bool any = false;
  while (i < code.size()) {
    const char ch = code[i];
    if (ch == ' ') { ++i; continue; }
    if (ch == '+' || ch == '*' || ch == '/' || ch == '-') {
      s += (ch == '+') ? "加" : (ch == '*') ? "乘" : (ch == '/') ? "除" : "减";
      ++i;
      continue;
    }
    // 一段数字（可带一个小数点），后面可跟一个单位/量词字母
    std::string ip, fp;
    bool dot = false;
    while (i < code.size() && (std::isdigit((unsigned char)code[i]) || code[i] == '.')) {
      if (code[i] == '.') {
        if (dot) return {};                 // 两个小数点：不认
        dot = true;
      } else {
        (dot ? fp : ip) += code[i];
      }
      ++i;
    }
    if (ip.empty() && fp.empty()) return {};   // 出现既非数字也非单位的字符
    char unit = 0;
    const char* us = nullptr;
    if (i < code.size() && std::isalpha((unsigned char)code[i])) {
      us = cnUnitOf(code[i], upper);
      if (!us) return {};
      unit = code[i];
      ++i;
    }
    std::string t;
    // 审查 🟡10：输入长度必须有界，否则外部导入的超长串会生成超长候选文本。
    // 只按「有效数字」计长：000...001 仍是合法的 1，不能因为前导零被误杀。
    const size_t nz = ip.find_first_not_of('0');
    const std::string num = (nz == std::string::npos) ? std::string("0") : ip.substr(nz);
    if (num.size() > 16 || fp.size() > 20) return {};
    if (unit == 'n') {                      // 年份按位读：二〇一六年
      if (ip.size() > 12) return {};
      t = cnByDigit(ip, upper);
    } else {
      long long v = 0;
      const long long kMax = std::numeric_limits<long long>::max();
      for (char c : num) {
        const int d = c - '0';
        // 先判再算：原来的「先 v*10 后检查」在检查前就已发生有符号溢出（UB）。
        if (v > (kMax - d) / 10) return {};
        v = v * 10 + d;
        if (v > 999999999999LL) return {};  // 业务上限：十二位以内
      }
      t = cnNumber(v, upper);
    }
    if (dot && !fp.empty()) t += "点" + cnByDigit(fp, upper);
    if (us) t += us;
    s += t;
    any = true;
  }
  if (!any) return out;
  if (neg) s = std::string("负") + s;
  out.push_back({s, upper ? "I" : "i", 6, 0});
  return out;
}

// 逐字编码匹配：为 text 中每个汉字在 code 里找出它消费的编码段。
// 每字先试各读音的全拼、再退简拼首字母，带回溯，保证整体能配上。
// 音形码铁律：字母后面紧跟的笔形数字（1-8）属于前面那个字的编码段，必须和拼音一起
// 消费，不能拆出来当「剩余字母」——拆开后编码窗会显示「我3」，空格会反复重转上不了屏。
std::vector<std::string> Engine::matchCharCodes(const std::string& code, const std::string& text) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  const std::vector<std::string> cs = chars(text);
  if (cs.empty() || code.empty()) return {};
  std::vector<std::string> out;
  // 从 p 起连续笔形数字段的末尾（笔形码只有 1-8；9/0 是选词键不算笔形）
  auto strokeEnd = [&](size_t p) {
    size_t e = p;
    while (e < code.size() && isStrokeDigit(code[e])) ++e;
    return e;
  };
  // 数字段是否真是这个字的笔形码：有笔形数据就较真，没有数据时放行（词库里有生僻字）
  auto strokeOk = [&](const std::string& ch, const std::string& seg) {
    const bool known = strokes_.count(ch) != 0 || strokeAlias_.count(ch) != 0;
    return known ? strokeHit(ch, seg) : true;
  };
  std::function<bool(size_t, size_t)> dfs = [&](size_t ci, size_t pi) -> bool {
    if (ci == cs.size()) return true;      // 字全部配上即成功，剩余编码归调用方
    if (pi >= code.size()) return false;   // 还有字却没有编码可用
    // 爸爸 2026-12-07：不带字母的编码不允许存在——纯数字段不能单独作为一个字的
    // 编码（a12 的「西」=12 会被禁，须 ax12 的「西」=x12 才允许）。笔形数字只能跟
    // 在该字拼音/声母之后一起消费（下方「拼音+数字」分支），纯数字段不再作字编码。
    // 编码到数字时落到读音分支，数字≠字母匹配失败 -> 该字配不上 -> 整串判定失败。
    std::vector<std::string> readings;
    auto it = hz2py_.find(cs[ci]);
    if (it != hz2py_.end()) readings.push_back(it->second);
    auto ia = hz2pyAlt_.find(cs[ci]);
    if (ia != hz2pyAlt_.end())
      for (const std::string& r : ia->second) readings.push_back(r);
    if (readings.empty()) return false;    // 生僻字/符号没有读音：整串判定失败
    for (const std::string& r : readings) {          // 优先：全拼整段
      if (r.empty() || pi + r.size() > code.size()) continue;
      if (code.compare(pi, r.size(), r) == 0) {
        const size_t e = strokeEnd(pi + r.size());
        // 紧跟笔形数字：拼音 + 数字算同一个字（数字必须真是这个字的笔形码）
        if (e > pi + r.size() && strokeOk(cs[ci], code.substr(pi + r.size(), e - pi - r.size()))) {
          out.push_back(code.substr(pi, e - pi));
          if (dfs(ci + 1, e)) return true;
          out.pop_back();
        }
        out.push_back(r);                // 不粘数字（数字归后面的字，词联想用法）
        if (dfs(ci + 1, pi + r.size())) return true;
        out.pop_back();
      }
    }
    // 兜底：简拼缩写。zh/ch/sh 允许两字母（智能 ABC 惯例 sh4x = 实+现），其余首字母
    std::vector<std::string> abbr;
    for (const std::string& r : readings) {
      if (r.size() >= 2 &&
          (r.compare(0, 2, "zh") == 0 || r.compare(0, 2, "ch") == 0 || r.compare(0, 2, "sh") == 0))
        abbr.push_back(r.substr(0, 2));
      if (!r.empty()) abbr.push_back(std::string(1, r[0]));
    }
    for (const std::string& a : abbr) {
      if (a.empty() || pi + a.size() > code.size()) continue;
      if (code.compare(pi, a.size(), a) == 0) {
        const size_t e = strokeEnd(pi + a.size());
        if (e > pi + a.size() && strokeOk(cs[ci], code.substr(pi + a.size(), e - pi - a.size()))) {
          out.push_back(code.substr(pi, e - pi));
          if (dfs(ci + 1, e)) return true;
          out.pop_back();
        }
        out.push_back(a);
        if (dfs(ci + 1, pi + a.size())) return true;
        out.pop_back();
      }
    }
    return false;
  };
  if (!dfs(0, 0)) out.clear();
  return out;
}

// 活动编码段长度（爸爸裁定 2026-11-16）：剩余编码开头被「当前首选词组候选」实际
// 消费的字符数。口径与词组池「开头锚定」一致——取候选的 hint（词组池命中该词组用的
// 编码 key）与编码的公共前缀长度：全拼=子区间全拼串、简拼=code.substr(0,len)、
// 音形=登记 key，都是 code 的开头段，故三种码型统一、sh/zh/ch 双声母占 2 字母也
// 天然正确（"生活"简拼 key="sh" -> 活动段 2）。不再走 matchCharCodes（按全拼逐字
// 配，对简拼码首选词组配不上、会误退成 1）。hint 不是 code 开头段（自定义中文
// hint）不取；无词组候选时返回 1（至少当前 1 字母是活动段），编码窗始终有可高亮段。
size_t Engine::activeSegLen(const std::string& code, const Options& opt) const {
  if (code.empty()) return 0;
  std::vector<Candidate> cs = convert(code, opt);
  std::string lc = lower(code);
  for (const Candidate& c : cs) {
    if (c.type != 1 && c.type != 2 && c.type != 3) continue;  // 只要词组（词/短句/自定义）
    if (c.hint.empty()) continue;
    // 口径与词组池「开头锚定」一致：hint = 词组池命中该词组用的编码 key
    // （全拼=子区间全拼串 / 简拼=code.substr(0,len) / 音形同路登记），必为
    // code 开头段。取 hint 与 code 的公共前缀长度即活动段。不再走
    // matchCharCodes（按全拼逐字配，对简拼码首选词组配不上、会误退成 1）。
    size_t used = 0;
    const size_t n = std::min(c.hint.size(), lc.size());
    for (size_t i = 0; i < n; ++i) {
      if (c.hint[i] == lc[i]) ++used;
      else break;
    }
    if (used == 0) continue;                 // hint 不是 code 开头段：不取（自定义中文 hint）
    return used;                             // 首个从头命中的词组消费长度
  }
  return 1;
}

double Engine::maxConvertLockWaitMs() {
  return g_maxConvertLockWaitMs.load(std::memory_order_relaxed);
}
void Engine::resetConvertLockWaitStats() {
  g_maxConvertLockWaitMs.store(0.0, std::memory_order_relaxed);
}

std::vector<Candidate> Engine::convert(const std::string& raw, const Options& opt) const {
  TimedLock lk(mu_);   // 锁饥饿可观测：记本次等锁耗时（后台补全期前台等待峰值）
  const bool upperI = !raw.empty() && raw[0] == 'I';
  std::string code = lower(raw);
  Options o = opt;
  if (!code.empty() && (code.back() == '[' || code.back() == ']')) {
    if (code.back() == '[') o.take_first = true; else o.take_last = true;
    code.pop_back();
  }
  if (code.empty()) return {};

  // P2：同一编码 + 同一选项 + 数据未变（gen_ 未变）时直接复用上次结果。
  // activeSegLen/编码窗刷新不再对同一编码重复跑整轮 convert。
  if (cacheGen_ == gen_ && cacheCode_ == code && cacheUpperI_ == upperI &&
      cacheSp_ == o.shuangpin && cacheTf_ == o.take_first &&
      cacheTl_ == o.take_last && cachePs_ == o.pure_stroke)
    return cacheOut_;
  auto finish = [&](std::vector<Candidate> r) {
    cacheGen_ = gen_;
    cacheCode_ = code;
    cacheUpperI_ = upperI;
    cacheSp_ = o.shuangpin;
    cacheTf_ = o.take_first;
    cacheTl_ = o.take_last;
    cachePs_ = o.pure_stroke;
    cacheOut_ = r;
    return r;
  };

  std::vector<Candidate> out;
  bool        strokeCode = false;   // 本次编码是否带音形笔形数字
  std::string strokeCheckCode;      // 校验用的编码（双打下为解码后的全拼）
  std::vector<Candidate> mixedOnly; // 只看音形解析这一路的候选（兜底用）
  std::vector<std::string> pysyy;   // P1：plain 的音节切分，最终排序复用
  // W25：plain = 解码后的等效全拼（双拼下由 decodeShuangpin 还原），
  // 最终排序的音节数也必须用它，否则双拼码按原始码切不出音节、排序模式判错。
  std::string plain = code;
  // 整串编码的模式（铁律，不逐键猜）：
  //   编码里只要出现数字（且不是纯数字）=> 整条按音形混拼，数字一律当笔形码，
  //                                       不再退回「忽略数字的简拼/拼音」；
  //   纯字母 => 全拼/简拼/混拼；
  //   纯数字 => 不是编码，原样当数字输入（返回空，由 TIP 直出数字）
  // 判据看「整条编码有没有数字」，不看数字在第几位：`women1`、`xuexi2`、`c3c7`
  // 都是音形混拼，数字在词尾也一样是笔形码，不会被当成选字键或忽略掉。
  const bool mixedMode = anyDigit(code) && !onlyDigits(code);
  if (code[0] == 'v' && code.size() > 1) {
    out = symbols(code.substr(1));
  } else if (code[0] == 'i' || code[0] == 'I') {
    out = chineseNumber(code.substr(1), upperI);
  } else if (code[0] == 'u' && code.size() > 1) {
    // 修正（2026-12-07 功能清单验证发现）：u 模式 = u + 自定义词编码。
    // addCustom 存 custom_[code]（不带 u 前缀），这里却查 custom_[code]（含 u），
    // key 不一致导致 u 模式自定义词永远查不到（实测 uzdy 返回空）。
    // 改为查 code.substr(1)，与 addCustom 的 key 对齐。
    auto it = custom_.find(code.substr(1));
    if (it != custom_.end())
      for (const std::string& w : it->second) out.push_back({w, code, 3, 900});
    if (allDigits(code.substr(1))) {
      auto s = pureStroke(code.substr(1));
      out.insert(out.end(), s.begin(), s.end());
    }
  } else if (onlyDigits(code)) {
    // 规则③：全数字＝直接当数字输入，不做笔形转换，也不是编码。
    // 爸爸 2026-12-07：不带字母的编码不允许存在——纯数字不做笔形检索；
    // 纯笔画联想须前面有特殊符号辅助（u + 数字，走上方 u 分支的 pureStroke）。
    // W28 接入（2026-12-08）：「纯笔形模式」开启时全数字即笔形码，与 u + 数字
    // 同一通路；候选提示用空前缀（显示实际敲的数字，不误导成 u 前缀）。
    // 不设 strokeCode——纯笔形不是逐字音形描述，不该套整码硬约束过滤。
    // 开关关闭（默认）时 out 保持空，与原先 return {} 完全一致。
    if (o.pure_stroke && !code.empty()) out = pureStroke(code, "");
  } else {
    plain = code;
    if (o.shuangpin) {
      auto segs = decodeShuangpin(code);
      plain.clear();
      for (const std::string& s : segs) plain += s;
    }
    // 方案B：简拼 + 尾部笔形补码。判据里还要求字母段切不出完整音节，
    // 保证 wu8 / shixian1 / dian3514 这类标准全拼音形码仍走原通路。
    std::string abbrPart, strokePart;
    const bool abbrStroke = mixedMode &&
        splitAbbrStroke(plain, abbrPart, strokePart) && splitPinyin(abbrPart).empty();
    if (abbrStroke) {
      out = abbrStrokeCandidates(abbrPart, strokePart);
      // 补码只缩小检索范围，不设 strokeCode（不套逐字整码硬约束）
    } else if (mixedMode) {
      // 规则①：整条编码按音形混拼处理——数字一律当下笔形描述，
      // 不再退回「忽略数字的简拼/拼音」候选。
      // （cppcheck 死代码清理 2026-11-15：原 pyOnly「去掉笔形数字后的纯拼音」
      //   只被赋值从不被读，是早期回退方案的残留，已删；mixed 也收窄到本分支。）
      out = mixedCandidates(plain, parseMixed(plain));
      mixedOnly = out;
      strokeCode = true;
      strokeCheckCode = plain;
    } else {
      // 规则②：纯字母 => 全拼 / 简拼 / 混拼
      // 原实现：单音节码（de/shi/sh/单字母/双声母）传 SIZE_MAX、多音节码传 180，
      // 两者都 ≥180 → 一律走「按字数分组截断」。映射到 Filter 层策略即
      // groupCap=180 + totalCap=无限，与旧行为完全等价。
      CandidatePolicy pol; pol.groupCap = 180;
      // 下列 pysyy / pymulti 完全复刻 pinyinCandidates 内部的音节切分口径
      // （code.size()>1 才切分），保证 singleSylFirst 与排序模式判定不变。
      bool pymulti = false;
      if (plain.size() > 1) { pysyy = splitPinyin(plain); pymulti = pysyy.size() > 1; }
      pol.singleSylFirst = (plain.size() == 1) || (pymulti ? pysyy.size() == 1 : true);
      out = applyCandidatePolicy(pinyinCandidates(plain, pol, nullptr, &pysyy), pol,
                                 sortModeOf(plain, pysyy.size()));
    }
  }

  // 多路来源合并后按文本去重，保留分数最高的那条
  {
    std::unordered_map<std::string, size_t> pos;
    std::vector<Candidate> merged;
    merged.reserve(out.size());
    for (const Candidate& c : out) {
      auto it = pos.find(c.text);
      if (it == pos.end()) { pos[c.text] = merged.size(); merged.push_back(c); continue; }
      Candidate& m = merged[it->second];
      if (m.boost < c.boost) m.boost = c.boost;
      if (m.score < c.score) { const int b = m.boost; m = c; m.boost = b; }
    }
    out.swap(merged);
  }
  // 音形码硬约束：整条编码按音形混拼处理时，候选必须被**整条编码完整解释掉**
  // （每个字都吃掉自己那段拼音 + 笔形，最后不剩数字）。
  // 只判「能解释一部分」是不够的：`shixian1` 会放行只吃了 `shixian` 的「事先」、
  // `c3c7` 会放行只吃 3 位就停下的「从此」，笔形数字等于白打。
  // 解释不通的一律不留；连音形那一路都不通时只保留音形候选，
  // 绝不回退成「忽略数字」的简拼候选（否则就不是音形混拼了）。
  if (strokeCode) {
    auto strict = [&](const std::vector<Candidate>& list) {
      std::vector<Candidate> keep;
      keep.reserve(list.size());
      for (const Candidate& c : list) {
        const std::vector<std::string> py = matchCharCodes(strokeCheckCode, c.text);
        if (py.empty()) continue;
        size_t used = 0, bits = 0;
        bool hasReal = false;      // 至少有一段是真拼音（≥2 字母），而不是全靠单字母硬凑
        for (const std::string& s : py) {
          used += s.size();
          if (s.size() >= 2) hasReal = true;
          for (char ch : s) if (isStrokeDigit(ch)) ++bits;   // 这笔形描述了几位
        }
        if (used != strokeCheckCode.size()) continue;        // 编码没被吃完 -> 笔形没对上
        if (!hasReal) continue;                              // 「cheng3c -> 察哈尔能够出」这类硬凑的
        if (py.size() > 4) continue;                         // 音形是逐字精确描述，四字以上不像话
        Candidate x = c;
        x.score += (long long)bits * 30;   // 笔形描述得越多越精确，排得越前
        // 同一个编码被切成越多的字，可信度越低：wu8 的「吴」应压过「五中」
        x.score -= (long long)(py.size() - 1) * 40;
        keep.push_back(x);
      }
      return keep;
    };
    std::vector<Candidate> keep = strict(out);
    if (keep.empty()) keep = strict(mixedOnly);
    if (keep.empty()) {
      // 音形解释不通（整条编码没被任何候选完整吃掉）：保持严格，
      // 不退回「忽略数字的纯拼音」、不硬凑单字母、也不做尾数字序号兜底——
      // 那都会把用户没打出来的笔形码「猜」出候选来，与音形混拼的语义相悖。
      // 直接空候选，等待用户修改编码（规则总表 8.1 / 8.3：音形无匹配即保持原状）。
      out.clear();
      return finish(std::move(out));
    }
    // 只要有一条「整条编码 = 一个字」的解释，就只留单字：
    // wu8 的本意是「吴」，不该甩出一串「五中、五串、五具」。
    bool hasSingle = false;
    for (const Candidate& c : keep)
      if (charCount(c.text) == 1) { hasSingle = true; break; }
    if (hasSingle) {
      std::vector<Candidate> only;
      only.reserve(keep.size());
      for (const Candidate& c : keep)
        if (charCount(c.text) == 1) only.push_back(c);
      keep.swap(only);
    }
    out.swap(keep);
  }
  // 审查 🟡5：排序收敛到一处 —— 全项目只有这里决定最终候选顺序，按模式选
  // 唯一比较器（candidateLess / CandidateCmp），中途不再排第二次：
  //   · 单音节码（de/di/wo/单字母）-> scoreDesc：单字频率优先，de 首位仍是「的」；
  //   · 多音节长码（>=5 音节）      -> sortWordsScoreFirst：先分后词长，全池最高分
  //     真词居首（woshiyigexuesheng 的「一个」469 压住「十一个」441）；
  //   · 其余（含全部音形混拼）      -> sortCandidates：词组优先、4>3>2>1、再按分。
  // 三段实输最长 4 音节，长码分支不落在任何已验证编码上。
  // W25：双拼下用解码后的 plain 计算音节数（raw code 不是拼音，切不出音节）
  // P1：纯字母路径已算过 pysyy，这里直接复用，不再重复 splitPinyin。
  if (pysyy.empty() && plain.size() > 1) pysyy = splitPinyin(plain);
  const size_t sylN = pysyy.empty() ? splitPinyin(plain).size() : pysyy.size();
  const SortMode mode = sortModeOf(plain, sylN);
  std::sort(out.begin(), out.end(), CandidateCmp{mode});
  // 以词定字（智能 ABC 的 [ / ]）：从最高分的那个词里取首字或尾字，
  // 只出一个单字候选——不是把每个词的首字都列出来让用户挑。
  if ((o.take_first || o.take_last) && !out.empty()) {
    const std::vector<std::string> cs = chars(out.front().text);
    if (cs.size() >= 2) {
      Candidate c = out.front();
      c.text = o.take_first ? cs.front() : cs.back();
      c.hint = o.take_first ? "首字" : "尾字";
      c.type = 0;
      out.assign(1, c);
    }
  }
  // 爸爸 2026-12-07：词组按字数分组各≤180（pinyinCandidates 已做），不再按总 180
  // 截断——原 `out.resize(180)` 会把词组/单字互相挤占、丢失词库原有词字（如 sh 的
  // 双字词组 274 条只显示一部分）。分组保证各组≤180，词库不足 180 的组全保留；
  // 总候选因此可能超 180（词库丰富时），这是「不丢词库原有词字」的代价——如需严格
  // 总上限（20 页×9）再按总收口，但会丢词，爸爸 2026-12-07 明确「不丢词」。
  return finish(std::move(out));
}

// 最长前缀匹配（自动成词）：从编码最前端开始，找最长的、能被某个候选
// 完整消费的编码前缀；整串无解时按「减一位」重试，直到单字。
// matchedLen 返回命中的前缀长度（0 = 完全无解，尾码应原样保留）。
// 说明：候选必须从码首开始消费（matchCharCodes 的段累加 = 前缀长度），
// 因此不会出现「只匹配后半段」的截断错误。
std::vector<Candidate> Engine::convertLongest(const std::string& raw, const Options& opt,
                                              size_t* matchedLen) const {
  TimedLock lk(mu_);   // 锁饥饿可观测（TIP 前台主入口之一）
  if (matchedLen) *matchedLen = 0;
  if (raw.empty()) return {};

  // 特殊前缀（v/i/u 与以词定字 [ ]、取首/取尾）保持整串语义，不截断
  const char c0 = raw[0];
  if (c0 == 'v' || c0 == 'i' || c0 == 'I' || c0 == 'u' ||
      raw.back() == '[' || raw.back() == ']' ||
      opt.take_first || opt.take_last) {
    auto v = convert(raw, opt);
    if (!v.empty() && matchedLen) *matchedLen = raw.size();
    return v;
  }

  // 方案边界：自动成词/最长匹配只用于全拼、混拼、简拼。
  // 双拼、纯笔形保持原整串语义（候选、顺序、数量都不变）；v/i/u 与以词定字
  // 等特殊输入已在上面直接返回原 convert 结果。
  if (opt.pure_stroke || opt.shuangpin) {
    auto v = convert(raw, opt);
    if (!v.empty() && matchedLen) *matchedLen = raw.size();
    return v;
  }

  // 第一步：整串候选**一个都不丢**（与原编码出词一致），只按「从码首消费长度」
  // 稳定重排：最长前缀的候选排最前，其次逐级缩短，最后是从后半段匹配的旧候选。
  // 这样既满足「最长优先」，又保留原列表里"我/们"等可继续消费余码的候选。
  {
    const auto v = convert(raw, opt);
    if (!v.empty()) {
      size_t best = 0;
      std::vector<size_t> cons(v.size(), 0);
      for (size_t i = 0; i < v.size(); ++i) {
        cons[i] = codeConsume(raw, v[i].text, opt);
        if (cons[i] > best) best = cons[i];
      }
      if (best > 0) {
        std::vector<Candidate> out;
        out.reserve(v.size());
        for (size_t L = best; L >= 1; --L)
          for (size_t i = 0; i < v.size(); ++i)
            if (cons[i] == L) out.push_back(v[i]);
        for (size_t i = 0; i < v.size(); ++i)
          if (cons[i] == 0) out.push_back(v[i]);
        if (matchedLen) *matchedLen = best;
        return out;
      }
    }
  }

  // 第二步：整串完全无候选（如音形长码 h6j7zsf3）→ 在编码单元边界上逐段缩短。
  // 缩段后仍要求「候选完整消费该前缀」，避免把音节劈开留下无解尾码。
  // 边界推导与 segmentBounds 单一来源，TIP 回退键复用同一套口径。
  const std::vector<size_t> bounds = segmentBounds(raw, opt);

  for (auto it = bounds.rbegin(); it != bounds.rend(); ++it) {
    const size_t L = *it;
    const std::string prefix = raw.substr(0, L);
    const auto v = convert(prefix, opt);
    bool full = false;
    for (const Candidate& c : v) {
      if (codeConsume(prefix, c.text, opt) == prefix.size()) { full = true; break; }
    }
    if (full) {
      if (matchedLen) *matchedLen = L;
      return v;
    }
  }
  // 兜底：任何单元都没有候选时，至少尝试单字级（需求 2 的终点）
  {
    const std::string one = raw.substr(0, 1);
    const auto v = convert(one, opt);
    for (const Candidate& c : v) {
      if (codeConsume(one, c.text, opt) == 1) {
        if (matchedLen) *matchedLen = 1;
        return v;
      }
    }
  }
  return {};
}

// 编码单元边界：拼音按完整音节、音形按「字母+紧随数字组」、纯笔形按每位数字。
// convertLongest 的截短路径与 TIP 回退键共用，保证「段长」定义全项目唯一。
std::vector<size_t> Engine::segmentBounds(const std::string& code,
                                          const Options& opt) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  std::vector<size_t> bounds;
  if (code.empty()) return bounds;
  if (opt.pure_stroke) {
    // 纯笔形：每一位数字都是独立单元
    for (size_t i = 1; i <= code.size(); ++i) bounds.push_back(i);
    return bounds;
  }
  bool allAlpha = true;
  for (char ch : code) {
    if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))) { allAlpha = false; break; }
  }
  if (allAlpha) {
    const auto syl = splitPinyin(code);
    size_t pos = 0;
    for (const std::string& s : syl) {
      pos += s.size();
      if (pos > 0 && pos <= code.size()) bounds.push_back(pos);
    }
    // splitPinyin 无法切分（如简拼 hjzsf）时退化为逐字母边界
    if (syl.size() < 2 || pos != code.size()) {
      bounds.clear();
      for (size_t i = 1; i <= code.size(); ++i) bounds.push_back(i);
    }
  } else {
    // 音形混合：字母 + 紧随数字组为一个单元
    size_t i = 0;
    while (i < code.size()) {
      const char ch = code[i];
      if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
        ++i;
        while (i < code.size() && code[i] >= '0' && code[i] <= '9') ++i;
        bounds.push_back(i);
      } else {
        ++i;
      }
    }
  }
  if (bounds.empty() || bounds.back() != code.size()) bounds.push_back(code.size());
  return bounds;
}

// 段候选：只取 code 前 segLen，仅保留完整消费该段全部编码的候选。
// 选词后余码 = code.substr(consumed)，因此段候选必须整段消费，绝不静默丢字母。
std::vector<Candidate> Engine::convertSegment(const std::string& code, size_t segLen,
                                              const Options& opt) const {
  TimedLock lk(mu_);   // 锁饥饿可观测（TIP 前台主入口之一）
  if (code.empty() || segLen == 0 || segLen > code.size()) return {};
  const std::string prefix = code.substr(0, segLen);
  const auto v = convert(prefix, opt);
  std::vector<Candidate> out;
  out.reserve(v.size());
  for (const Candidate& c : v)
    if (codeConsume(prefix, c.text, opt) == prefix.size()) out.push_back(c);
  return out;
}

// 候选从码首实际消费的编码长度（三种模式统一口径）
size_t Engine::codeConsume(const std::string& code, const std::string& text,
                           const Options& opt) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (code.empty() || text.empty()) return 0;
  if (opt.pure_stroke) {
    // 纯笔形：convert 的候选对应整串笔形序列，不做拼音段拆分
    return code.size();
  }
  if (opt.shuangpin) {
    // 双拼：先还原为等价全拼，再按音节边界折算回 2 键/音节
    const auto syl = decodeShuangpin(code);
    if (syl.empty()) return 0;
    std::string plain;
    std::vector<size_t> bounds;
    for (const std::string& s : syl) {
      plain += s;
      bounds.push_back(plain.size());
    }
    const auto segs = matchCharCodes(plain, text);
    if (segs.empty()) return 0;
    size_t consumedPlain = 0;
    for (const std::string& s : segs) consumedPlain += s.size();
    size_t nSyl = 0;
    for (size_t b : bounds) {
      if (b <= consumedPlain) ++nSyl;
      else break;
    }
    const size_t consumed = nSyl * 2;
    return consumed < code.size() ? consumed : code.size();
  }
  const auto segs = matchCharCodes(code, text);
  if (segs.empty()) return 0;
  size_t consumed = 0;
  for (const std::string& s : segs) consumed += s.size();
  return consumed < code.size() ? consumed : code.size();
}

bool Engine::addCustom(const std::string& code, const std::string& text, std::string* err) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (code.empty() || text.empty()) { if (err) *err = "编码与词条不能为空"; return false; }
  if (charCount(text) > 15) { if (err) *err = "强制记忆词条最长 15 字"; return false; }
  // 审查 🔴4：外部导入文件是不可信输入，长度必须有上界。
  if (code.size() > 64 || text.size() > 256) { if (err) *err = "编码或词条过长"; return false; }
  auto& v = custom_[lower(code)];
  if (std::find(v.begin(), v.end(), text) == v.end()) v.insert(v.begin(), text);
  ++gen_;           // P2：自造词变化 -> convert 小缓存失效
  dirty_ = true;
  return true;
}
void Engine::removeCustom(const std::string& code, const std::string& text) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  auto it = custom_.find(lower(code));
  if (it == custom_.end()) return;
  it->second.erase(std::remove(it->second.begin(), it->second.end(), text), it->second.end());
  if (it->second.empty()) custom_.erase(it);
  ++gen_;           // P2：自造词变化 -> convert 小缓存失效
  dirty_ = true;   // 删除也要落盘，否则重启后删掉的自造词会回来
}
void Engine::record(const std::string& text) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  freq_[text] += 1;
  last_ = text;
  // 方案A：维护最近上屏词窗口，给下一次同码词排序提供上下文。
  if (!text.empty()) {
    recent_.push_back(text);
    if (recent_.size() > 12) recent_.erase(recent_.begin());
    rebuildRecentMasks();   // W26：窗口变化即重建掩码
  }
  ++gen_;           // P2：词频/上下文变化 -> convert 小缓存失效
  dirty_ = true;
}
void Engine::resetFreq() {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  freq_.clear(); recent_.clear();
  rebuildRecentMasks();
  ++gen_;
  dirty_ = true;
}
void Engine::clearCustom() {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  custom_.clear();
  ++gen_;
  dirty_ = true;
}

// 审查 🔴4：用户词库是唯一跨重启的用户资产，原来的「直接截断写」在写盘中途
// 断电/失败时会留下半截文件，甚至把原有词库清空。改为：
//   ① 写 path.tmp，flush + 检查流状态；② 留一份 path.bak；
//   ③ 替换（Windows 的 rename 不能覆盖已存在文件，故先 remove）；
//   ④ 替换失败则用 .bak 回滚，绝不把用户数据凭空丢掉。
bool Engine::exportUser(const std::string& path) const {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (path.empty()) return false;
  const std::string tmp = path + ".tmp";
  const std::string bak = path + ".bak";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    for (const auto& kv : freq_)
      f << "F\t" << escapeField(kv.first) << "\t" << kv.second << "\n";
    for (const auto& kv : custom_)
      for (const std::string& w : kv.second)
        f << "C\t" << escapeField(kv.first) << "\t" << escapeField(w) << "\n";
    f.flush();
    if (!f.good()) { f.close(); std::remove(tmp.c_str()); return false; }
  }
  {
    std::ifstream old(path, std::ios::binary);
    if (old) {
      std::ofstream b(bak, std::ios::binary | std::ios::trunc);
      if (b) b << old.rdbuf();
      b.flush();
    }
  }
  std::remove(path.c_str());
  if (std::rename(tmp.c_str(), path.c_str()) != 0) {
    std::ifstream src(bak, std::ios::binary);
    if (src) {
      std::ofstream dst(path, std::ios::binary | std::ios::trunc);
      if (dst) dst << src.rdbuf();
    }
    std::remove(tmp.c_str());
    return false;
  }
  return true;
}
bool Engine::importUser(const std::string& path) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (path.empty()) return false;
  std::string buf;
  if (!readFile(path, buf)) return false;
  size_t accepted = 0;
  for (const std::string& line : linesOf(buf)) {
    std::vector<std::string> f = tsv(line);
    if (f.size() != 3) continue;          // 严格列数：损坏行整行丢弃，不让列错位
    const std::string key = unescapeField(f[1]);
    const std::string val = unescapeField(f[2]);
    if (key.empty() || key.size() > 256 || val.size() > 256) continue;
    if (f[0] == "F") {
      try {
        size_t used = 0;
        long long n = std::stoll(val, &used);
        if (used != val.size()) continue;  // "12abc" 这类半截数值不接受
        freq_[key] = n < 0 ? 0 : n;
        ++accepted;
      } catch (...) { /* 非法词频跳过；整份文件都无效时下面返回 false */ }
    } else if (f[0] == "C") {
      if (addCustom(key, val)) ++accepted;
    }
  }
  // 文件非空却一行都解析不了 = 格式不对，让设置窗口能弹出失败提示，不静默成功
  if (!buf.empty() && accepted == 0) return false;
  ++gen_;           // P2：导入改变了词频/自造词 -> convert 小缓存失效
  dirty_ = false;   // 刚从磁盘读进来的，不算改动
  return true;
}

bool Engine::flushUser() {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  if (!dirty_ || userPath_.empty()) return false;
  // 失败保留 dirty_，下次上屏时再试；调用方应检查返回值并写诊断日志
  if (!exportUser(userPath_)) return false;
  dirty_ = false;
  return true;
}

// 词频衰减：每次加载把旧频次打折并封顶，避免老词长期霸榜（低频项直接淘汰）
void Engine::decayFreq(double factor, long long cap) {
  std::lock_guard<std::recursive_mutex> lk(mu_);
  for (auto it = freq_.begin(); it != freq_.end();) {
    long long v = (long long)((double)it->second * factor);
    if (v > cap) v = cap;
    if (v <= 0) { it = freq_.erase(it); continue; }
    it->second = v;
    ++it;
  }
  ++gen_;           // P2：词频衰减改变排序 -> convert 小缓存失效
  dirty_ = true;
}

}  // namespace abc
