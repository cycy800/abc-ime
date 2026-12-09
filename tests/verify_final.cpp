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
  return 0;
}
