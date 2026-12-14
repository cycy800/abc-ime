// probe_s8_alias.cpp — D-20261213-06 只读探针：s8 兼容码（alias）实测
// 编译：export PATH="/c/msys64/mingw64/bin:$PATH"; cd src && \
//   g++ -static -Os -std=c++17 -DNDEBUG -DABC_NO_TS -DABC_NO_TIP -DABC_NO_WIN \
//   -I . ../src/abc_core.cpp tests/probe_s8_alias.cpp -o /tmp/probe_s8_alias.exe \
//   -lgdi32 -luser32 -lshlwapi
// 运行（cwd 需在 src 使 ../data 命中）：/tmp/probe_s8_alias.exe
// 只读：只 Engine.load("../data") + convert，不写任何数据文件。
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static int pos(const std::vector<abc::Candidate>& v, const std::string& text) {
  for (size_t i = 0; i < v.size(); ++i) if (v[i].text == text) return (int)i + 1;
  return -1;
}
static void dump(const char* label, const std::vector<abc::Candidate>& v) {
  std::string d; int i = 0;
  for (const auto& c : v) { if (i++ >= 12) break; if (!d.empty()) d += " | "; d += c.text; }
  printf("  %s %s\n", label, d.c_str());
}

int main() {
  abc::Engine e;
  std::string err;
  if (!e.load("../data", &err)) { printf("load fail: %s\n", err.c_str()); return 2; }
  abc::Options opt;
  printf("lexSize=%zu\n\n", e.lexSize());

  auto s8  = e.convert("s8", opt);
  auto s2  = e.convert("s2", opt);
  auto u2211 = e.convert("u2211", opt);
  auto s   = e.convert("s", opt);
  auto u812 = e.convert("u812", opt);       // 时/時 alias=812 精确命中验证
  auto u2217 = e.convert("u2217", opt);     // 時 主码 2217 精确命中（主码未动验证）

  printf("=== 位置实测（1-based，-1=未出现）===\n");
  printf("s8     时pos=%-4d 時pos=%-4d n=%zu\n", pos(s8,"时"),  pos(s8,"時"),  s8.size());
  printf("s2     时pos=%-4d 時pos=%-4d n=%zu\n", pos(s2,"时"),  pos(s2,"時"),  s2.size());
  printf("u2211  时pos=%-4d 時pos=%-4d n=%zu\n", pos(u2211,"时"),pos(u2211,"時"),u2211.size());
  printf("s      时pos=%-4d 時pos=%-4d n=%zu\n", pos(s,"时"),   pos(s,"時"),   s.size());
  printf("u812   时pos=%-4d 時pos=%-4d n=%zu\n", pos(u812,"时"), pos(u812,"時"), u812.size());
  printf("u2217  時pos=%-4d n=%zu\n", pos(u2217,"時"), u2217.size());
  printf("\n=== top12 候选 ===\n");
  dump("s8:", s8); dump("s2:", s2); dump("u2211:", u2211);
  dump("s:", s); dump("u812:", u812); dump("u2217:", u2217);

  // D-20261213-06 验收判据
  bool ok_s8_has_shi   = pos(s8,"时") > 0;
  bool ok_s2_first     = pos(s2,"时") == 1;
  bool ok_u2211_first  = pos(u2211,"时") == 1;
  bool ok_s_second     = pos(s,"时") == 2;
  bool ok_trad_alias   = pos(u812,"時") > 0;    // alias=812 生效（時主码2217≠812）
  bool ok_trad_main    = pos(u2217,"時") > 0;   // 主码 2217 未动（基线 pos=2，alias 812 不影响 2217 命中）

  printf("\n=== 判据 ===\n");
  printf("[%s] s8 含时\n",    ok_s8_has_shi  ? "PASS":"FAIL");
  printf("[%s] s2 首位时\n",  ok_s2_first    ? "PASS":"FAIL");
  printf("[%s] u2211 首位时\n",ok_u2211_first ? "PASS":"FAIL");
  printf("[%s] s 简拼第2时\n", ok_s_second    ? "PASS":"FAIL");
  printf("[%s] 時 alias(u812)生效\n", ok_trad_alias ? "PASS":"FAIL");
  printf("[%s] 時主码2217未动\n", ok_trad_main ? "PASS":"FAIL");
  bool all = ok_s8_has_shi && ok_s2_first && ok_u2211_first && ok_s_second &&
             ok_trad_alias && ok_trad_main;
  printf("\nOVERALL=%s\n", all ? "PASS":"FAIL");
  return all ? 0 : 1;
}
