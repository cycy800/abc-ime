// verify_combo.cpp — 用户 2026-12-07 15:34 反馈问题引擎级诊断：
//  1) s3x 音形码候选是否含"失效"  2) 长句语句输入候选  3) 音形对照 d8n3->电脑
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_combo.cpp ../abc_core.cpp -o verify_combo.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static int posIn(const std::vector<abc::Candidate>& c, const std::string& t){
  for(int i=0;i<(int)c.size();++i) if(c[i].text==t) return i; return -1;
}
static const char* DATA="../data";

int main(){
  abc::Engine e; std::string err;
  if(!e.load(DATA,&err)){ printf("load fail %s\n",err.c_str()); return 1; }

  printf("===== 1. s3x 音形候选 =====\n");
  {
    auto c = e.convert("s3x");
    printf("n=%zu  含失效=%s\n", c.size(), posIn(c,"失效")>=0?"YES":"NO");
    for(int i=0;i<(int)c.size() && i<12;++i) printf("  [%d] %s\n", i, c[i].text.c_str());
  }
  printf("===== 2. 长句语句输入 =====\n");
  {
    const char* codes[] = {"woshiyigexuesheng","jintiantamenyaoquxuexiao","womenmingtianyaoqugongsi"};
    const char* exps[]  = {"我是一个学生","今天他们要去学校","我们明天要去公司"};
    for(int i=0;i<3;++i){
      auto c = e.convert(codes[i]);
      printf("%s -> n=%zu 含[%s]=%s\n", codes[i], c.size(), exps[i], posIn(c,exps[i])>=0?"YES":"NO");
      for(int j=0;j<(int)c.size() && j<6;++j) printf("    [%d] %s\n", j, c[j].text.c_str());
    }
  }
  printf("===== 3. 音形对照 =====\n");
  {
    const char* codes[] = {"d8n3","c3c","j7s1","womenzai"};
    const char* exps[]  = {"电脑","长城","揭示","我们"};
    for(int i=0;i<4;++i){
      auto c = e.convert(codes[i]);
      printf("%s -> n=%zu 含[%s]=%s\n", codes[i], c.size(), exps[i], posIn(c,exps[i])>=0?"YES":"NO");
    }
  }
  return 0;
}
