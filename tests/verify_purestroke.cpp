// verify_purestroke.cpp — 验证「纯笔形模式」接入（W28）
// 编译：g++ -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8
//         -I. abc_core.cpp tools/verify_purestroke.cpp -o tools/verify_purestroke.exe -lkernel32 -luser32
//
// 验证矩阵：
//   关（默认）：全数字一律空候选（规则③：全数字＝原样数字输入，不进编码）
//   开：        全数字即笔形码，与 u + 数字同一通路，且前缀码（3 / 12）也能出候选
//   兼容性：    u 前缀通路、音形混拼、i/v 模式、纯字母全拼/简拼均不受开关影响
//   提示词：    纯笔形候选的 hint 是实际敲的数字（"5153"），不是 u 前缀（"u5153"）
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0;

static void chk(const char* name, bool ok) {
  printf("  %-46s %s\n", name, ok ? "PASS" : "FAIL");
  if (!ok) ++g_fail;
}

static void show(const char* tag, const std::vector<abc::Candidate>& v, int n = 6) {
  std::string d;
  int i = 0;
  for (const auto& c : v) {
    if (i++ >= n) break;
    if (!d.empty()) d += " | ";
    d += c.text;
    d += "("; d += c.hint; d += ")";
  }
  printf("      %-6s n=%-4zu %s\n", tag, v.size(), d.c_str());
}

int main() {
  abc::Engine e;
  std::string err;
  const char* dir =
      "../data";
  if (!e.load(dir, &err)) { printf("load fail %s\n", err.c_str()); return 1; }
  printf("引擎 lexSize=%zu  笔形表覆盖(u1)=%zu 条\n\n",
         e.lexSize(), e.convert("u1").size());

  abc::Options off;                            // 默认：纯笔形关
  abc::Options on;  on.pure_stroke = true;     // 纯笔形开

  printf("=== 1. 关闭态：规则③ 全数字不进编码（必须保持空）===\n");
  const char* offs[] = {"3", "12", "123", "5153", "34521"};
  for (const char* c : offs) chk(c, e.convert(c, off).empty());
  show("123", e.convert("123", off));
  show("5153", e.convert("5153", off));

  printf("\n=== 2. 开启态：全数字即笔形码 ===\n");
  const char* ons[] = {"3", "12", "123", "5153", "3164", "71135"};
  for (const char* c : ons) chk(c, !e.convert(c, on).empty());
  show("123", e.convert("123", on));
  show("5153", e.convert("5153", on));
  show("3164", e.convert("3164", on));
  show("71135", e.convert("71135", on));
  show("3", e.convert("3", on));
  chk("候选数不超上限 300", e.convert("1", on).size() <= 300);
  chk("精确码 3164 首位是「长」",
      !e.convert("3164", on).empty() && e.convert("3164", on)[0].text == "长");
  chk("精确码 71135 首位是「城」",
      !e.convert("71135", on).empty() && e.convert("71135", on)[0].text == "城");

  printf("\n=== 2b. 前缀逐级收窄（前缀匹配，候选只减不增）===\n");
  size_t n3 = e.convert("3", on).size();
  size_t n31 = e.convert("31", on).size();
  size_t n316 = e.convert("316", on).size();
  size_t n3164 = e.convert("3164", on).size();
  printf("      3->31->316->3164 = %zu,%zu,%zu,%zu\n", n3, n31, n316, n3164);
  chk("31 <= 3", n31 <= n3);
  chk("316 <= 31", n316 <= n31);
  chk("3164 <= 316", n3164 <= n316);
  chk("3164 强收敛（<=2 条）且首位「长」",
      n3164 <= 2 && e.convert("3164", on)[0].text == "长");

  printf("\n=== 3. 提示词：纯笔形不带 u 前缀 ===\n");
  {
    const auto v = e.convert("5153", on);
    bool ok = !v.empty();
    for (const auto& c : v) if (c.hint != "5153") { ok = false; break; }
    chk("纯笔形 hint == 实际编码 5153", ok);
  }
  {
    const auto v = e.convert("u5153");
    bool ok = !v.empty();
    for (const auto& c : v) if (c.hint != "u5153") { ok = false; break; }
    chk("u 模式 hint == u5153（不回归）", ok);
  }

  printf("\n=== 4. 兼容性：开关不影响其它模式 ===\n");
  chk("u 前缀纯笔形（u5153）两态一致",
      e.convert("u5153", off).size() == e.convert("u5153", on).size());
  chk("音形混拼 d8n3 -> 电脑",
      !e.convert("d8n3", on).empty());
  {
    auto a = e.convert("d8n3", off);
    auto b = e.convert("d8n3", on);
    bool same = (a.size() == b.size());
    for (size_t i = 0; same && i < a.size(); ++i) if (a[i].text != b[i].text) same = false;
    chk("音形混拼候选集两态完全一致", same);
  }
  chk("v 模式 v1（开启态）", !e.convert("v1", on).empty());
  chk("i 模式 i123（开启态）", !e.convert("i123", on).empty());
  chk("全拼 zhongguo（开启态）", !e.convert("zhongguo", on).empty());
  {
    auto a = e.convert("zhongguo", off);
    auto b = e.convert("zhongguo", on);
    bool same = (a.size() == b.size());
    for (size_t i = 0; same && i < a.size(); ++i) if (a[i].text != b[i].text) same = false;
    chk("全拼候选集两态完全一致", same);
  }
  {
    auto a = e.convert("sh", off);
    auto b = e.convert("sh", on);
    bool same = (a.size() == b.size());
    for (size_t i = 0; same && i < a.size(); ++i) if (a[i].text != b[i].text) same = false;
    chk("简拼 sh 候选集两态完全一致", same);
  }

  printf("\n=== 5. 空编码与非法输入 ===\n");
  chk("空编码（开启态）返回空", e.convert("", on).empty());
  chk("纯字母+数字混合不受影响 wx4（开启态）",
      e.convert("wx4", off).size() == e.convert("wx4", on).size());

  printf("\n=== 结果：%s（失败 %d 项）===\n", g_fail == 0 ? "全部通过" : "有失败", g_fail);
  return g_fail == 0 ? 0 : 1;
}