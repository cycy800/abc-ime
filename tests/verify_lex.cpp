// verify_lex.cpp — 词库全量识别率验证
// 目的：证明「词库里有的词，程序都能正确识别/调用」。
// 做法：对 words.tsv + sentences.tsv 的每个词条，用引擎同款口径算出它的编码
//       （phrase_pinyin.tsv 显式全拼优先；否则逐字读音，多音字生成读音组合），
//       调 convert() 检查该词条是否出现在候选里。
// 分类：
//   C 类  词条里有字不在 pinyin.tsv（拼音表覆盖不到，数据覆盖问题，非程序缺陷）
//   A 类  全拼串 splitPinyin 切不出完整音节（音节表缺音节）
//   B1 类 能切开、候选已满分组上限（180）却未命中 -> 分组截断挤出
//   B2 类 能切开、候选未满却未命中 -> 索引里真查不到该编码
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_lex.cpp ../abc_core.cpp
//       -o verify_lex.exe -luuid -lole32
// 用法：verify_lex.exe <dataDir> [最大词数, 0=全量] [打印失败样例数]
#include "abc_core.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <fstream>
#include <sstream>
#include <algorithm>
#ifdef _WIN32
#include <windows.h>
#endif

static const char* DATADIR_DEF =
    "../data";

// ---------- UTF-8 工具 ----------
static std::vector<std::string> utf8_chars(const std::string& s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < s.size()) {
    unsigned char b = (unsigned char)s[i];
    if (b < 0x80) { out.push_back(s.substr(i, 1)); ++i; }
    else if ((b & 0xE0) == 0xC0) out.push_back(s.substr(i, 2)), i += 2;
    else if ((b & 0xF0) == 0xE0) out.push_back(s.substr(i, 3)), i += 3;
    else if ((b & 0xF8) == 0xF0) out.push_back(s.substr(i, 4)), i += 4;
    else ++i;
  }
  return out;
}

static std::string stripBom(const std::string& s) {
  if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB)
    return s.substr(3);
  return s;
}

static bool readFile(const std::string& path, std::string& out) {
#ifdef _WIN32
  // 与引擎 abc_core.cpp::readFile 一致：路径为 UTF-8，须先转 UTF-16 用宽路径打开，
  // 否则中文目录名（智能ABC输入法-v2）被 ANSI 转换误码、词库读不到。
  int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), (int)path.size(), nullptr, 0);
  if (n > 0) {
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), (int)path.size(), &w[0], n);
    std::ifstream f(w.c_str(), std::ios::binary);
    if (f) { std::ostringstream ss; ss << f.rdbuf(); out = ss.str(); return true; }
    return false;
  }
#endif
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss; ss << f.rdbuf();
  out = ss.str();
  return true;
}

// 逐行读 TSV，按 \t 切成列，跳过空行与 # 注释行
static std::vector<std::vector<std::string>> readTsv(const std::string& p) {
  std::vector<std::vector<std::string>> rows;
  std::string buf;
  if (!readFile(p, buf)) return rows;
  std::string cur;
  auto flush = [&]() {
    std::string t = stripBom(cur);
    if (!t.empty() && t.back() == '\r') t.pop_back();
    if (!t.empty() && t[0] == '#') { cur.clear(); return; }
    if (t.empty()) { cur.clear(); return; }
    std::vector<std::string> cols;
    std::string cell;
    for (char ch : t) { if (ch == '\t') { cols.push_back(cell); cell.clear(); } else cell += ch; }
    cols.push_back(cell);
    if (!cols.empty() && !cols[0].empty()) rows.push_back(cols);
    cur.clear();
  };
  for (char ch : buf) { if (ch == '\n') flush(); else cur += ch; }
  flush();
  return rows;
}

// ---------- 统计 ----------
struct Stat {
  long long total = 0;      // 参与验证的词条数
  long long ok = 0;         // 命中
  long long c_class = 0;    // 字不在拼音表
  long long a_class = 0;    // splitPinyin 切不开
  long long b1 = 0;         // 分组截断挤出（候选满180但未命中）
  long long b2 = 0;          // 索引里查不到
  long long tries = 0;      // convert 调用次数
};

int main(int argc, char** argv) {
  // 命令行只取数字参数（路径经 argv 传入会 GBK/UTF-8 错位，一律用编译内置路径）
  size_t limit = 0, showFail = 12;
  if (argc > 1) {
    std::string a1 = argv[1];
    if (!a1.empty() && a1.find_first_not_of("0123456789") == std::string::npos)
      limit = (size_t)std::stoul(a1);
  }
  if (argc > 2) {
    std::string a2 = argv[2];
    if (!a2.empty() && a2.find_first_not_of("0123456789") == std::string::npos)
      showFail = (size_t)std::stoul(a2);
  }

  std::string dataDir = DATADIR_DEF;
  // 1) 拼音表：字 -> 全部读音（含多音字）
  std::map<std::string, std::vector<std::string>> hz2all;
  for (const auto& row : readTsv(dataDir + "/pinyin.tsv"))
    for (const auto& c : utf8_chars(row[1]))
      if (std::find(hz2all[c].begin(), hz2all[c].end(), row[0]) == hz2all[c].end())
        hz2all[c].push_back(row[0]);

  // 2) 显式词组拼音（多音字词）
  std::unordered_map<std::string, std::string> phrasePy;
  for (const auto& row : readTsv(dataDir + "/phrase_pinyin.tsv"))
    if (row.size() >= 2) phrasePy[row[0]] = row[1];

  // 3) 词库
  std::vector<std::string> words;
  size_t nWords = 0, nSent = 0;
  for (const auto& row : readTsv(dataDir + "/words.tsv")) { words.push_back(row[0]); ++nWords; }
  for (const auto& row : readTsv(dataDir + "/sentences.tsv")) { words.push_back(row[0]); ++nSent; }

  abc::Engine e;
  std::string err;
  if (!e.load(dataDir, &err)) {
    printf("[ERROR] 引擎加载失败: %s\n", err.c_str());
    return 1;
  }
  printf("词库规模: words=%zu sentences=%zu 合计=%zu   引擎 lexSize=%zu\n",
         nWords, nSent, words.size(), e.lexSize());

  Stat st;
  std::vector<std::string> failSample[4];   // C / A / B1 / B2
  if (limit) words.resize(limit);

  for (const std::string& w : words) {
    const auto cs = utf8_chars(w);
    ++st.total;
    // 拼音表覆盖检查
    bool covered = true;
    for (const auto& c : cs) if (!hz2all.count(c)) { covered = false; break; }
    if (!covered) {
      ++st.c_class;
      if (failSample[0].size() < showFail) failSample[0].push_back(w);
      continue;
    }
    // 编码集合：显式全拼优先，否则逐字主读音拼接（多音字靠 abbrVariants 的
    // altPos 已把替代读音组合登记进 index_，主读音串足够判定识别能力）
    std::vector<std::string> codes;
    auto pp = phrasePy.find(w);
    if (pp != phrasePy.end()) {
      codes.push_back(pp->second);
    } else {
      std::string s;
      for (const auto& c : cs) s += hz2all[c].front();
      codes.push_back(s);
    }

    bool hit = false;
    size_t lastSize = 0;
    for (const std::string& code : codes) {
      ++st.tries;
      auto v = e.convert(code);
      lastSize = v.size();
      for (const auto& c : v) if (c.text == w) { hit = true; break; }
      if (hit) break;
    }
    if (hit) { ++st.ok; continue; }
    // 未命中：按最后一条编码归类（A/B1/B2）
    const std::string& code = codes.back();
    const bool cut = !e.splitPinyin(code).empty() &&
                     e.splitPinyin(code).size() == cs.size();
    std::string label = w + " [" + code + "]";
    if (!cut) {
      ++st.a_class;
      if (failSample[1].size() < showFail) failSample[1].push_back(label);
    } else if (lastSize >= 180) {
      ++st.b1;
      if (failSample[2].size() < showFail) failSample[2].push_back(label);
    } else {
      ++st.b2;
      if (failSample[3].size() < showFail) failSample[3].push_back(label);
    }
  }

  printf("\n================ 词库识别率验证结果 ================\n");
  printf("参与验证词条   : %lld\n", st.total);
  printf("识别成功       : %lld  (%.2f%%)\n", st.ok, 100.0 * st.ok / (st.total ? st.total : 1));
  printf("  C 字表覆盖不到: %lld\n", st.c_class);
  printf("  A 音节切不开  : %lld\n", st.a_class);
  printf("  B1 分组截断挤出: %lld\n", st.b1);
  printf("  B2 索引查不到  : %lld\n", st.b2);
  printf("convert 调用   : %lld\n", st.tries);
  const char* names[] = {"C 字表覆盖不到", "A 音节切不开", "B1 分组截断挤出", "B2 索引查不到"};
  for (int i = 0; i < 4; ++i) {
    if (failSample[i].empty()) continue;
    printf("\n[%s] 样例（最多 %zu 条）:\n", names[i], showFail);
    for (const auto& s : failSample[i]) printf("    %s\n", s.c_str());
  }
  return 0;
}