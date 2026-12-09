// verify_cand.cpp — 候选完整性：全拼/单拼是否列出所有符合编码的字
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_cand.cpp ../abc_core.cpp -o verify_cand.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static void one(abc::Engine&e, const char* code){
  std::vector<abc::Candidate> v = e.convert(code);
  // 统计单字/词组
  int chars=0, words=0;
  for(auto&c : v){ if(c.type==0) ++chars; else ++words; }
  std::string d;
  for(size_t i=0;i<v.size() && i<12;++i){ if(!d.empty()) d+=" | "; d+=v[i].text; }
  printf("  %-8s 候选=%-4zu (单字=%d 词组=%d)  %s\n", code, v.size(), chars, words, d.c_str());
}

int main(){
  abc::Engine e; std::string err;
  if(!e.load("../data",&err)){
    printf("load fail %s\n",err.c_str()); return 1; }
  printf("=== 全拼单音节（应列出所有该音节字，不截180）===\n");
  one(e,"de"); one(e,"shi"); one(e,"dian"); one(e,"zhong");
  printf("\n=== 单拼/声母（singleLetterCandidates 固定18条）===\n");
  one(e,"d"); one(e,"w"); one(e,"h"); one(e,"zh");
  printf("\n=== 双声母 sh/zh/ch（词组优先+单字保底18）===\n");
  one(e,"sh"); one(e,"zh");
  printf("\n=== 多音节全拼（默认cap=180截断）===\n");
  one(e,"women"); one(e,"jisuanji");
  return 0;
}
