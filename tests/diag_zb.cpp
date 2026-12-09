#include "abc_core.h"
#include <cstdio>
int main(){
  abc::Engine e; std::string err;
  if(!e.load("../data",&err)){printf("load fail %s\n",err.c_str());return 1;}
  const char* codes[]={"zb","zhib","jingc","zxx","hx","xwfbh","gajg"};
  for(const char* c: codes){
    auto v=e.convert(c); printf("%s: ",c);
    for(int i=0;i<(int)v.size()&&i<15;++i) printf("%s ",v[i].text.c_str());
    printf("  [%s?=%d]\n", c, 1);
  }
  // 找值班在 zb 的位置
  auto zb=e.convert("zb");
  for(int i=0;i<(int)zb.size();++i) if(zb[i].text=="值班") printf("zb 值班 pos=%d\n",i);
  auto zh=e.convert("zhib");
  for(int i=0;i<(int)zh.size();++i) if(zh[i].text=="值班") printf("zhib 值班 pos=%d\n",i);
  return 0;
}
