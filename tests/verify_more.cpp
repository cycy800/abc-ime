// verify_more.cpp — 溢出词「多打一个字母」可达性抽样
#include "abc_core.h"
#include <cstdio>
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
static const std::string DIR =
    "../data";

static std::vector<std::string> uc(const std::string& s) {
  std::vector<std::string> o; size_t i = 0;
  while (i < s.size()) {
    unsigned char b = (unsigned char)s[i];
    if (b < 0x80) { o.push_back(s.substr(i, 1)); ++i; }
    else if ((b & 0xE0) == 0xC0) o.push_back(s.substr(i, 2)), i += 2;
    else if ((b & 0xF0) == 0xE0) o.push_back(s.substr(i, 3)), i += 3;
    else if ((b & 0xF8) == 0xF0) o.push_back(s.substr(i, 4)), i += 4;
    else ++i;
  }
  return o;
}
static std::string bom(const std::string& s) {
  if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB) return s.substr(3);
  return s;
}
static bool rd(const std::string& p, std::string& o) {
#ifdef _WIN32
  int n = MultiByteToWideChar(CP_UTF8, 0, p.c_str(), (int)p.size(), nullptr, 0);
  if (n > 0) {
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, p.c_str(), (int)p.size(), &w[0], n);
    std::ifstream f(w.c_str(), std::ios::binary);
    if (f) { std::ostringstream ss; ss << f.rdbuf(); o = ss.str(); return true; }
    return false;
  }
#endif
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss; ss << f.rdbuf(); o = ss.str(); return true;
}
static std::vector<std::vector<std::string>> tsv(const std::string& p) {
  std::vector<std::vector<std::string>> r;
  std::string buf; if (!rd(p, buf)) return r;
  std::string cur;
  auto fl = [&]() {
    std::string t = bom(cur);
    if (!t.empty() && t.back() == '\r') t.pop_back();
    if (t.empty() || t[0] == '#') { cur.clear(); return; }
    std::vector<std::string> c; std::string ce;
    for (char ch : t) { if (ch == '\t') { c.push_back(ce); ce.clear(); } else ce += ch; }
    c.push_back(ce);
    if (!c.empty() && !c[0].empty()) r.push_back(c);
    cur.clear();
  };
  for (char ch : buf) { if (ch == '\n') fl(); else cur += ch; }
  fl();
  return r;
}

int main() {
  std::map<std::string, std::vector<std::string>> hz;
  for (const auto& row : tsv(DIR + "/pinyin.tsv"))
    for (const auto& c : uc(row[1]))
      if (std::find(hz[c].begin(), hz[c].end(), row[0]) == hz[c].end()) hz[c].push_back(row[0]);
  std::vector<std::string> ws;
  for (const auto& row : tsv(DIR + "/words.tsv")) ws.push_back(row[0]);
  for (const auto& row : tsv(DIR + "/sentences.tsv")) ws.push_back(row[0]);
  auto letter = [&](const std::string& ch) -> std::string {
    const auto& v = hz[ch];
    if (v.empty()) return "";
    const auto& p = v.front();
    if (p.size() >= 2 && (p.compare(0, 2, "zh") == 0 || p.compare(0, 2, "ch") == 0 ||
                         p.compare(0, 2, "sh") == 0)) return p.substr(0, 2);
    return p.substr(0, 1);
  };
  auto py = [&](const std::string& ch) -> std::string {
    const auto& v = hz[ch]; return v.empty() ? "" : v.front();
  };
  // 按 (简拼码, 字数) 分组，收集溢出样本（组内第181名之后；words.tsv 按词频降序≈分数降序）
  std::unordered_map<std::string, std::vector<std::string>> g;
  for (const auto& w : ws) {
    const auto cs = uc(w); std::string a; bool ok = true;
    for (const auto& c : cs) { std::string l = letter(c); if (l.empty()) { ok = false; break; } a += l; }
    if (!ok || a.empty()) continue;
    g[a + "#" + std::to_string(cs.size())].push_back(w);
  }
  std::vector<std::string> overflow;
  for (const auto& kv : g)
    if (kv.second.size() > 180)
      for (size_t i = 180; i < kv.second.size(); ++i) overflow.push_back(kv.second[i]);

  abc::Engine e; std::string err;
  if (!e.load(DIR, &err)) { printf("[ERR] %s\n", err.c_str()); return 1; }
  printf("溢出词总数=%zu   抽样30个，验证「多打字母」可达性\n\n", overflow.size());
  printf("%-12s %-22s %-20s %-20s %s\n", "词条", "全拼", "首字全拼+余首字母", "余首字母+尾字全拼", "结论");
  size_t samp = 0, hitAll = 0, hitAny = 0;
  for (const auto& w : overflow) {
    if (samp >= 30) break;
    const auto cs = uc(w);
    if (cs.size() < 2) continue;
    ++samp;
    std::string full, m1, m2;
    for (size_t i = 0; i < cs.size(); ++i) full += py(cs[i]);
    for (size_t i = 0; i < cs.size(); ++i) m1 += (i < 2 ? py(cs[i]) : letter(cs[i]));
    for (size_t i = 0; i < cs.size(); ++i) m2 += (i >= cs.size() - 1 ? py(cs[i]) : letter(cs[i]));
    auto hit = [&](const std::string& code) -> bool {
      auto v = e.convert(code);
      for (const auto& c : v) if (c.text == w) return true;
      return false;
    };
    bool a = hit(full), b = hit(m1), c = hit(m2);
    if (a) ++hitAll;
    if (a || b || c) ++hitAny;
    printf("%-12s %-22s %-20s %-20s %s\n", w.c_str(), full.c_str(), m1.c_str(), m2.c_str(),
           a ? "全拼OK" : (b ? "+字母OK" : (c ? "+字母OK" : "不可达!")));
  }
  printf("\n抽样 %zu 个：全拼直接命中 %zu，任一编码命中 %zu\n", samp, hitAll, hitAny);
  return 0;
}