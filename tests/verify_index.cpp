// verify_index.cpp — 索引一致性验证器（改动4A 验收）
// 同一进程内两条数据路径逐项对比候选：
//   A) tsv 路径：Engine.setPreferIndex(false) -> load() 走 words.tsv 全量重建
//   B) idx 路径：Engine 默认 -> load() 走 data/abc.idx（readFile 反序列化）
// 若任一编码在两路径下 text/hint/type/score/boost 有差异，报告 FAIL。
// 同时校验：idx 必须存在且 lastLoadUsedIndex()==true；lexSize() 相等。
// 编译（爸爸本机前台 CMD）：
//   %TC64%\bin\g++.exe -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 ^
//     -fexec-charset=UTF-8 -I.. ..\abc_core.cpp verify_index.cpp -o verify_index.exe
// 运行：从 tools\ 目录执行（数据目录 ..\data）。
#include "abc_core.h"
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_fail = 0;

void chk(const char* name, bool ok) {
  std::printf("  %-52s %s\n", name, ok ? "PASS" : "FAIL");
  if (!ok) ++g_fail;
}

// 候选逐字段严格一致（顺序也一致）。
bool sameCandidates(const std::vector<abc::Candidate>& a,
                    const std::vector<abc::Candidate>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].text != b[i].text || a[i].hint != b[i].hint ||
        a[i].type != b[i].type || a[i].score != b[i].score ||
        a[i].boost != b[i].boost) return false;
  }
  return true;
}

}  // namespace

int main() {
  const std::string dir = "..\\data";

  // A) tsv 路径
  abc::Engine eTsv;
  eTsv.setPreferIndex(false);
  eTsv.clearIndexView();
  std::string errTsv;
  const auto ta = std::chrono::steady_clock::now();
  if (!eTsv.load(dir, &errTsv)) {
    std::printf("[ERROR] tsv load failed: %s\n", errTsv.c_str());
    return 1;
  }
  const auto tb = std::chrono::steady_clock::now();

  // B) idx 路径
  abc::Engine eIdx;
  std::string errIdx;
  if (!eIdx.load(dir, &errIdx)) {
    std::printf("[ERROR] idx load failed: %s\n", errIdx.c_str());
    return 1;
  }
  const auto tc = std::chrono::steady_clock::now();

  std::printf("=== 载入信息 ===\n");
  std::printf("  tsv load = %.0f ms, idx load = %.0f ms\n",
              std::chrono::duration<double, std::milli>(tb - ta).count(),
              std::chrono::duration<double, std::milli>(tc - tb).count());
  std::printf("  lexSize  tsv=%zu idx=%zu\n", eTsv.lexSize(), eIdx.lexSize());
  std::printf("  idx 路径生效 = %d (lastLoadUsedIndex)\n",
              eIdx.lastLoadUsedIndex() ? 1 : 0);

  std::printf("\n=== 结构一致性 ===\n");
  chk("data/abc.idx 存在且被 idx 路径采用", eIdx.lastLoadUsedIndex());
  chk("lexSize 两路径相等", eTsv.lexSize() == eIdx.lexSize());

  // 覆盖全拼/简拼/笔形/音形混拼/v/i/u/单字母/多音字/长词等模式。
  struct Case { const char* code; abc::Options opt; };
  std::vector<Case> cases;
  auto add = [&](const char* c) { cases.push_back({c, abc::Options()}); };
  add("a"); add("de"); add("shi"); add("zhongguo"); add("womenzai");
  add("sh"); add("zh"); add("ch"); add("bende"); add("yinhang");
  add("xian"); add("wang"); add("lv"); add("n"); add("q"); add("w");
  add("u5153"); add("u1"); add("u123"); add("d8n3"); add("ld7");
  add("wx4"); add("s2"); add("z4"); add("wu8"); add("i123"); add("v1");
  {
    abc::Options o; o.shuangpin = true; cases.push_back({"nlxm", o});
  }
  {
    abc::Options o; o.pure_stroke = true;
    cases.push_back({"3", o}); cases.push_back({"12", o});
    cases.push_back({"3164", o}); cases.push_back({"71135", o});
    cases.push_back({"5153", o});
  }
  {
    abc::Options o; o.take_first = true; cases.push_back({"zhongguo", o});
  }
  {
    abc::Options o; o.take_last = true; cases.push_back({"zhongguo", o});
  }

  std::printf("\n=== 候选逐项对比（%zu 编码 × 三入口）===\n", cases.size());
  for (const Case& c : cases) {
    const auto a1 = eTsv.convert(c.code, c.opt);
    const auto b1 = eIdx.convert(c.code, c.opt);
    const bool ok = sameCandidates(a1, b1);
    std::printf("  %-12s tsv=%-4zu idx=%-4zu %s\n",
                c.code, a1.size(), b1.size(), ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;

    // 最长前缀 / 段候选入口也对比（段长取 1 与整串）。
    size_t mL = 0, mR = 0;
    const auto a2 = eTsv.convertLongest(c.code, c.opt, &mL);
    const auto b2 = eIdx.convertLongest(c.code, c.opt, &mR);
    chk((std::string(c.code) + " convertLongest").c_str(),
        mL == mR && sameCandidates(a2, b2));

    if (!c.code[0] || c.opt.pure_stroke) continue;
    const size_t seg = 1;
    const auto a3 = eTsv.convertSegment(c.code, seg, c.opt);
    const auto b3 = eIdx.convertSegment(c.code, seg, c.opt);
    chk((std::string(c.code) + " convertSegment(1)").c_str(),
        sameCandidates(a3, b3));
  }

  std::printf("\n=== 结果：%s（失败 %d 项）===\n",
              g_fail == 0 ? "两路径逐项一致" : "存在差异", g_fail);
  return g_fail == 0 ? 0 : 1;
}
