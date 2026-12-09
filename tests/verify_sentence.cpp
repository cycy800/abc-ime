// verify_sentence.cpp — 语句输入「选词」验证（2026-12-07，爸爸指示：检测语句输入是否能正确选词）
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_sentence.cpp ../abc_core.cpp -o verify_sentence.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static int posIn(const std::vector<abc::Candidate>& c, const std::string& t){
  for(int i=0;i<(int)c.size();++i) if(c[i].text==t) return i; return -1;
}
struct S{ const char* text; const char* full; const char* abbr; const char* mix; };
int main(){
  abc::Engine e; std::string err;
  if(!e.load("../data",&err)){
    printf("load fail %s\n",err.c_str()); return 1; }
  const S s[]={
    {"今天我们要去办公室","jintianwomenyaoqubangongshi","jtwmyqbgs","jintianwmyqbgs"},
    {"麻烦你帮我看一下","mafannibangwokanyixia","mfnbwkyx","mafannibangwokanyix"},
    {"今天他们要去学校","jintiantamenyaoquxuexiao","jttmyqxx","jintiantamenyqxx"},
  };
  int fail=0;
  printf("=== 语句输入选词验证 ===\n");
  for(const auto&x:s){
    // 全拼
    int pf=posIn(e.convert(x.full),x.text);
    // 简拼
    int pa=posIn(e.convert(x.abbr),x.text);
    // 混拼
    int pm=posIn(e.convert(x.mix),x.text);
    printf("  %-16s 全拼pos=%d 简拼pos=%d 混拼pos=%d\n", x.text, pf, pa, pm);
    if(pf<0 && pa<0 && pm<0){ printf("    !! 三种编码都未命中该语句\n"); ++fail; }
  }
  printf("\n===== 语句输入验证完成：未命中句数=%d =====\n", fail);
  return fail;
}
