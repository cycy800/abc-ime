// verify_final.cpp — 验证爸爸 2026-12-07 四条规则修改后的行为
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_final.cpp ../abc_core.cpp -o verify_final.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static void one(abc::Engine&e, const char* code, abc::Options opt = abc::Options()){
  std::vector<abc::Candidate> v = e.convert(code, opt);
  std::string d;
  for(size_t i=0;i<v.size() && i<8;++i){ if(!d.empty()) d+=" | "; d+=v[i].text; }
  printf("  %-12s %-4zu %s\n", code, v.size(), d.c_str());
}
// S2 探针：候选列表里是否包含指定文本（纯笔形码走 pure_stroke 通路）
static bool contains(const abc::Engine&e, const char* code, const char* text, int posCap=400){
  abc::Options o; o.pure_stroke = true;
  std::vector<abc::Candidate> v = e.convert(code, o);
  for(size_t i=0;i<v.size();++i)
    if(v[i].text == text && i < (size_t)posCap) return true;
  return false;
}

int main(){
  abc::Engine e; std::string err;
  if(!e.load("../data",&err)){
    printf("load fail %s\n",err.c_str()); return 1; }
  printf("=== 规则1：a12应禁(次字纯数字)，ax12应允(次字带字母) ===\n");
  one(e,"a12"); one(e,"ax12");
  printf("=== 规则2：dian3514应禁(次字纯数字)，diann3514应允(次字带字母) ===\n");
  one(e,"dian3514"); one(e,"diann3514");
  printf("=== 单字音形应正常 ===\n");
  one(e,"dian3"); one(e,"dian816");
  printf("=== 规则3：纯数字123应直出(返回空=当数字输入)，u123应走纯笔画(u前缀辅助) ===\n");
  one(e,"123"); one(e,"u123");
  printf("=== 规则4：单拼/声母应出180条 ===\n");
  one(e,"d"); one(e,"w"); one(e,"h");
  printf("=== 全拼单音节应全量 ===\n");
  one(e,"shi"); one(e,"dian");

  // ── S2 笔画容错编码（多变体）探针：甸 = 3587,5387,3857,4587,3187,358 ──
  // 主码 3587 与易错变体 358（少一笔）/ 5387（点撇互混）/ 4587（横折互混）
  // 都应前缀命中甸（同一套 sw 前缀匹配，每字挂多个前缀 key）。
  int fails = 0;
  printf("=== S2 笔画容错多变体命中（甸=3587,5387,3857,4587,3187,358） ===\n");
  const char* s2cases[] = { "3587", "358", "5387", "4587", "3857", "3187" };
  for (const char* c : s2cases) {
    const bool ok = contains(e, c, "\xe7\x94\xb8");  // UTF-8 甸
    printf("  %s u%s -> 甸 %s\n", ok ? "PASS" : "FAIL", c, ok ? "命中" : "未命中");
    if (!ok) ++fails;
  }
  printf("S2 多变体命中: %d/6\n", 6 - fails);
  return fails;
}
