// verify_rules.cpp — 验证 data/rules.tsv 规则表驱动简码/模糊音（S2）
// 用法：verify_rules.exe [模式]  模式 1 = 期望已配置 fuzzy an->ang
// 验证点：
//   1) 无规则时 angquan 出不了「安全」（ang 不是 安 的读音），anquan 正常；
//   2) 配了 fuzzy an->ang 后，angquan 能出「安全」（双向等价）；
//   3) abbr2 内置规则不丢：sh / zh 双字母简码仍可用。
#include "abc_core.h"
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>

// 模式 0 需要“无规则表”的真实环境：把词库复制到 %TEMP% 且不复制 rules.tsv。
// 旧实现只改打印标题、照旧加载 ../data（含 rules.tsv），结论不成立。
static bool PrepareNoRules(const char* src, std::string& out) {
  char tmp[MAX_PATH * 2] = {};
  if (GetTempPathA((DWORD)sizeof(tmp), tmp) == 0) return false;
  out = std::string(tmp) + "abc_verify_norules";
  CreateDirectoryA(out.c_str(), nullptr);
  static const char* kFiles[] = { "pinyin.tsv", "words.tsv", "phrase_pinyin.tsv",
                                  "sentences.tsv", "shuangpin.tsv", "strokes.tsv" };
  for (const char* n : kFiles) {
    const std::string s = std::string(src) + "/" + n;
    const std::string d = out + "/" + n;
    CopyFileA(s.c_str(), d.c_str(), FALSE);
  }
  return true;
}

static void CleanupNoRules(const std::string& dir) {
  static const char* kFiles[] = { "pinyin.tsv", "words.tsv", "phrase_pinyin.tsv",
                                  "sentences.tsv", "shuangpin.tsv", "strokes.tsv" };
  for (const char* n : kFiles) DeleteFileA((dir + "/" + n).c_str());
  RemoveDirectoryA(dir.c_str());
}

static void one(abc::Engine& e, const char* code) {
  std::vector<abc::Candidate> v = e.convert(code);
  std::string d;
  for (size_t i = 0; i < v.size() && i < 8; ++i) { if (!d.empty()) d += " | "; d += v[i].text; }
  printf("  %-12s %-5zu %s\n", code, v.size(), d.c_str());
}

int main(int argc, char** argv) {
  abc::Engine e;
  std::string err;
  const bool withRules = (argc > 1 && argv[1][0] == '1');
  const char* base = "../data";
  std::string noRulesDir;
  const char* dir = base;
  if (!withRules && PrepareNoRules(base, noRulesDir)) dir = noRulesDir.c_str();
  if (!e.load(dir, &err)) { printf("load fail %s\n", err.c_str()); return 1; }
  printf("=== 模式: %s（数据目录: %s）===\n",
         withRules ? "已配 fuzzy an->ang" : "无规则表", dir);
  printf("--- 模糊音：ang 与 an 互换 ---\n");
  one(e, "anquan");
  one(e, "angquan");
  one(e, "an");
  one(e, "ang");
  printf("--- 简码：abbr2 内置规则不丢 ---\n");
  one(e, "sh");
  one(e, "zh");
  one(e, "sheng");
  if (!noRulesDir.empty()) CleanupNoRules(noRulesDir);
  return 0;
}