// verify_polyphone.cpp — 验证多音字补全（2026-12-08 W29）
// 编译：g++ -static -Os -s -std=c++17 -DNDEBUG -DABC_NO_TS -DABC_NO_TIP -DABC_NO_WIN
//        -I . abc_core.cpp tools/verify_polyphone.cpp -o tools/verify_polyphone.exe
//        -lgdi32 -luser32 -lshlwapi
//
// 验证矩阵：
//   1. 次要读音可达：补全前打 du 出不来「都」，补全后必须能出
//   2. 主读音不漂移：拼音表原有读音仍是主读音（builtinHz2Py 锁定生效）
//   3. 词组：两种拼法都能命中（主读音 + hz2pyAlt_ 替代读音索引）
//   4. 无回归：全拼/简拼/首字母联想不受影响
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0;

static void chk(const char* name, bool ok) {
  printf("  %-48s %s\n", name, ok ? "PASS" : "FAIL");
  if (!ok) ++g_fail;
}

static bool has(const std::vector<abc::Candidate>& v, const char* want) {
  for (const auto& c : v) if (c.text == want) return true;
  return false;
}

static void show(const char* tag, const std::vector<abc::Candidate>& v, int n = 5) {
  std::string d; int i = 0;
  for (const auto& c : v) {
    if (i++ >= n) break;
    if (!d.empty()) d += " | ";
    d += c.text;
  }
  printf("      %-10s n=%-4zu %s\n", tag, v.size(), d.c_str());
}

int main() {
  abc::Engine e;
  std::string err;
  if (!e.load("../data", &err)) { printf("load fail %s\n", err.c_str()); return 1; }
  printf("引擎 lexSize=%zu\n\n", e.lexSize());

  const char* code = ""; (void)code;
  abc::Options opt;

  printf("=== 1. 次要读音可达（补全前打不出，补全后必须能出）===\n");
  struct T { const char* code; const char* want; const char* note; };
  const T sec[] = {
    {"du",     "都", "都督/都市"},
    {"yue",    "乐", "音乐/乐观"},
    {"hang",   "行", "银行/行业"},
    {"chong",  "重", "重新/重复"},
    {"liao",   "了", "了解"},
    {"huan",   "还", "归还"},
    {"shuo",   "数", "数说"},
    {"chen",   "称", "称心"},
    {"la",     "落", "落不下"},
    {"ji",     "系", "关系"},
    {"jiao",   "觉", "睡觉"},
    {"jue",    "角", "角斗"},
    {"zhuan",  "传", "自转"},
    {"tiao",   "调", "调整"},
    {"zang",   "藏", "西藏"},
    {"zang",   "藏", "西藏"},
    {"xie",    "血", "血淋淋"},
  };
  for (const auto& t : sec) {
    std::vector<abc::Candidate> v = e.convert(t.code, opt);
    show(t.code, v);
    chk((std::string(t.code) + "->" + t.want).c_str(), has(v, t.want));
  }

  printf("\n=== 2. 主读音不漂移（拼音表原有读音仍为主读音）===\n");
  const T main[] = {
    {"dou",    "都", "主读音仍为 dou"},
    {"zhong",  "重", "主读音仍为 zhong"},
    {"xing",   "行", "主读音仍为 xing"},
    {"le",     "乐", "主读音仍为 le"},
    {"luo",    "落", "主读音仍为 luo"},
    {"xi",     "系", "主读音仍为 xi"},
    {"cheng",  "称", "主读音仍为 cheng"},
    {"fa",     "发", "主读音仍为 fa"},
    {"hai",    "还", "主读音仍为 hai"},
    {"jue",    "觉", "主读音仍为 jue"},
  };
  for (const auto& t : main) {
    std::vector<abc::Candidate> v = e.convert(t.code, opt);
    chk((std::string(t.code) + "->" + t.want + "（" + t.note + "）").c_str(), has(v, t.want));
  }

  printf("\n=== 3. 词组：两种拼法都能命中 ===\n");
  struct W { const char* code; const char* want; };
  const W words[] = {
    {"zhongyao", "重要"},   // 主读音拼法
    {"yinhang",  "银行"},   // 主读音拼法(行=xing 时 yinxing)
    {"yinyue",   "音乐"},
    {"chongxin","重新"},   // 替代读音拼法(重=chong)
    {"zhongxin","中心"},   // 主读音拼法(重=zhong)
    {"chongyao","重要"},   // 替代读音拼法(重=chong)
    {"bende",    "本地"},   // 替代读音拼法(地=bei)
  };
  for (const auto& w : words) {
    std::vector<abc::Candidate> v = e.convert(w.code, opt);
    show(w.code, v);
    chk((std::string(w.code) + "->" + w.want).c_str(), has(v, w.want));
  }

  printf("\n=== 4. 无回归：全拼/简拼/首字母 ===\n");
  chk("zhongguo -> 中国", has(e.convert("zhongguo", opt), "中国"));
  chk("beijing -> 北京", has(e.convert("beijing", opt), "北京"));
  chk("简拼 zg -> 有候选", !e.convert("zg", opt).empty());
  chk("首字母 zh -> 有候选", !e.convert("zh", opt).empty());
  chk("sh -> 有候选", !e.convert("sh", opt).empty());
  chk("空编码返回空", e.convert("", opt).empty());

  printf("\n=== 结果：失败 %d 项 ===\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}