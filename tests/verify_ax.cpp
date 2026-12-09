// verify_ax.cpp — 确认爸爸规则：a12 禁(次字纯数字)，ax12 允(次字带字母)
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_ax.cpp ../abc_core.cpp -o verify_ax.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static void one(abc::Engine&e, const char* code){
  std::vector<abc::Candidate> v = e.convert(code);
  std::string d;
  for(size_t i=0;i<v.size() && i<8;++i){ if(!d.empty()) d+=" | "; d+=v[i].text; }
  printf("  %-12s %-4zu %s\n", code, v.size(), d.c_str());
}

int main(){
  abc::Engine e; std::string err;
  if(!e.load("../data",&err)){
    printf("load fail %s\n",err.c_str()); return 1; }
  printf("=== 爸爸规则验证（当前未改代码）===\n");
  printf("-- a12 应禁(次字纯数字)，ax12 应允(次字带字母) --\n");
  one(e,"a12"); one(e,"ax12");
  printf("-- 单字音形应正常 --\n");
  one(e,"dian3"); one(e,"dian816");
  printf("-- dian3514(次字纯数字)应禁，diann3514(次字带字母)应允 --\n");
  one(e,"dian3514"); one(e,"diann3514");
  return 0;
}
