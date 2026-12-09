// verify_mixed3.cpp — 决定性：单字笔形前缀序列是否逐步精确
// 测 甸(35821) 的前缀序列 dian3/35/358/3582/35821，以及 电(816)、西(125261) 等。
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_mixed3.cpp ../abc_core.cpp -o verify_mixed3.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static void one(abc::Engine&e, const char* code){
  std::vector<abc::Candidate> v = e.convert(code);
  std::string d;
  for(size_t i=0;i<v.size() && i<8;++i){ if(!d.empty()) d+=" | "; d+=v[i].text; }
  printf("  %-14s %-4zu %s\n", code, v.size(), d.c_str());
}

int main(){
  abc::Engine e; std::string err;
  if(!e.load("../data",&err)){
    printf("load fail %s\n",err.c_str()); return 1; }
  printf("=== 单字笔形前缀序列（甸=35821 应逐步收敛到甸）===\n");
  one(e,"dian3"); one(e,"dian35"); one(e,"dian358"); one(e,"dian3582"); one(e,"dian35821");
  printf("\n=== 电=816 ===\n");
  one(e,"dian8"); one(e,"dian81"); one(e,"dian816");
  printf("\n=== 西=125261 ===\n");
  one(e,"xi1"); one(e,"xi12"); one(e,"xi125"); one(e,"xi1252"); one(e,"xi12526");
  printf("\n=== a 音 + 笔形前缀（案=135631）===\n");
  one(e,"a1"); one(e,"a13"); one(e,"a135"); one(e,"a1356");
  printf("\n=== 对照：a 音单字表前 20（看有无笔形12开头）===\n");
  one(e,"a");
  return 0;
}
