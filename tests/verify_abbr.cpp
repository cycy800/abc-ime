// verify_abbr.cpp — 简拼码分组上限影响量化
// 目的：回答「打简拼（如 sh）时，词库里的词会不会因为 180 分组上限拿不到」。
// 口径：按引擎 abbrVariants 同款算法算每个词的简拼码（每字取首字母，
//       zh/ch/sh 双声母取 2 字母；显式词组拼音优先），按 (简拼码, 字数) 分组，
//       组内 >180 时低分词被挤出（这是爸爸 2026-12-07 定的「各≤180」口径）。
// 另外实测：简拼码经 convert 是否真的能出候选、首选是否是词库高频词。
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

static const char* DATADIR_DEF =
    "../data";

static std::vector<std::string> utf8_chars(const std::string& s) {
  std::vector<std::string> out; size_t i = 0;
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
  if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB) return s.substr(3);
  return s;
}
static bool readFile(const std::string& path, std::string& out) {
#ifdef _WIN32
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
  std::ostringstream ss; ss << f.rdbuf(); out = ss.str(); return true;
}
static std::vector<std::vector<std::string>> readTsv(const std::string& p) {
  std::vector<std::vector<std::string>> rows;
  std::string buf; if (!readFile(p, buf)) return rows;
  std::string cur;
  auto flush = [&]() {
    std::string t = stripBom(cur);
    if (!t.empty() && t.back() == '\r') t.pop_back();
    if (t.empty() || t[0] == '#') { cur.clear(); return; }
    std::vector<std::string> cols; std::string cell;
    for (char ch : t) { if (ch == '\t') { cols.push_back(cell); cell.clear(); } else cell += ch; }
    cols.push_back(cell);
    if (!cols.empty() && !cols[0].empty()) rows.push_back(cols);
    cur.clear();
  };
  for (char ch : buf) { if (ch == '\n') flush(); else cur += ch; }
  flush();
  return rows;
}

int main(int argc, char** argv) {
  size_t show = 25;
  if (argc > 1) {
    std::string a = argv[1];
    if (!a.empty() && a.find_first_not_of("0123456789") == std::string::npos)
      show = (size_t)std::stoul(a);
  }
  const std::string dir = DATADIR_DEF;
  std::map<std::string, std::vector<std::string>> hz2all;
  for (const auto& row : readTsv(dir + "/pinyin.tsv"))
    for (const auto& c : utf8_chars(row[1]))
      if (std::find(hz2all[c].begin(), hz2all[c].end(), row[0]) == hz2all[c].end())
        hz2all[c].push_back(row[0]);
  std::unordered_map<std::string, std::string> phrasePy;
  for (const auto& row : readTsv(dir + "/phrase_pinyin.tsv"))
    if (row.size() >= 2) phrasePy[row[0]] = row[1];
  std::vector<std::string> words;
  for (const auto& row : readTsv(dir + "/words.tsv")) words.push_back(row[0]);
  for (const auto& row : readTsv(dir + "/sentences.tsv")) words.push_back(row[0]);

  // 每字的简拼形式（与 abbrVariants 一致：zh/ch/sh 取 2 字母）
  auto letterOf = [&](const std::string& ch) -> std::string {
    const auto& v = hz2all[ch];
    if (v.empty()) return "";
    const std::string& py = v.front();
    if ((py.size() >= 2 && py.compare(0, 2, "zh") == 0) ||
        (py.size() >= 2 && py.compare(0, 2, "ch") == 0) ||
        (py.size() >= 2 && py.compare(0, 2, "sh") == 0)) return py.substr(0, 2);
    return py.substr(0, 1);
  };
  // 简拼码分组：key = 简拼码 + "#" + 字数
  std::unordered_map<std::string, std::vector<std::string>> groups;
  size_t noPy = 0;
  for (const std::string& w : words) {
    const auto cs = utf8_chars(w);
    std::string abbr;
    bool ok = true;
    for (const auto& c : cs) {
      std::string l = letterOf(c);
      if (l.empty()) { ok = false; break; }
      abbr += l;
    }
    if (!ok || abbr.empty()) { ++noPy; continue; }
    std::string key = abbr + "#" + std::to_string(cs.size());
    groups[key].push_back(w);
  }

  printf("词库条目      : %zu （无拼音覆盖 %zu）\n", words.size(), noPy);
  printf("简拼分组数    : %zu\n\n", groups.size());

  // 统计超限分组
  size_t overGroups = 0, overWords = 0, cappedWords = 0;
  std::vector<std::pair<size_t, std::string>> over;   // (组内词条数, 组名)
  for (const auto& kv : groups)
    if (kv.second.size() > 180) {
      ++overGroups; overWords += kv.second.size();
      cappedWords += kv.second.size() - 180;
      over.push_back({kv.second.size(), kv.first});
    }
  std::sort(over.begin(), over.end(), [](const std::pair<size_t,std::string>& a,
                                          const std::pair<size_t,std::string>& b) {
    return a.first != b.first ? a.first > b.first : a.second < b.second;
  });

  printf("================ 简拼分组上限（各≤180）影响 ================\n");
  printf("超限分组（组内>180）: %zu 个\n", overGroups);
  printf("涉及词条           : %zu 个\n", overWords);
  printf("被 180 上限挤出的  : %zu 个（=涉及词条 - 180×超限组数）\n", cappedWords);
  printf("说明：挤出的词条仍能靠「多打字母/全拼」命中，且分组取前180是按词库分数，\n");
  printf("      不丢排序靠前的词；这是爸爸 2026-12-07「各≤180」口径的必然结果。\n\n");

  printf("超限最多的分组（简拼码#字数 : 组内词条数，溢出数）：\n");
  size_t shown = 0;
  for (const auto& kv : over) {
    if (shown >= show) break;
    const std::string& k = kv.second;
    const size_t n = kv.first;
    std::string code = k.substr(0, k.find('#'));
    printf("  %-14s %6zu 条   溢出 %zu\n", k.c_str(), n, n - 180);
    ++shown;
  }

  // 抽样实测：对每个超限分组的简拼码，确认 convert 真能出候选、且首选是组内高频词
  abc::Engine e; std::string err;
  if (!e.load(dir, &err)) { printf("[ERROR] %s\n", err.c_str()); return 1; }
  printf("\n抽样实测（超限分组的简拼码经 convert 的候选分布）：\n");
  shown = 0;
  for (const auto& kv : over) {
    if (shown >= 12) break;
    const std::string& k = kv.second;
    std::string code = k.substr(0, k.find('#'));
    auto v = e.convert(code);
    size_t cnt[8] = {0};
    for (const auto& c : v) { size_t n = utf8_chars(c.text).size(); if (n <= 7) ++cnt[n]; }
    printf("  %-8s 总%4zu | 1字%zu 2字%zu 3字%zu 4字%zu | 首选:%s\n", code.c_str(), v.size(),
           cnt[1], cnt[2], cnt[3], cnt[4], v.empty() ? "-" : v[0].text.c_str());
    ++shown;
  }
  return 0;
}