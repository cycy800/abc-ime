#include "abc_core.h"
#include <cstdio>
#include <string>
static const char* DATA="../data";
static void dump(const char* label, const std::vector<abc::Candidate>& c, int n=12){
  printf("%s(%zu): ", label, c.size());
  for(int i=0;i<(int)c.size()&&i<n;++i) printf("%s ", c[i].text.c_str());
  printf("\n");
}
int main(){
  abc::Engine e; std::string err;
  if(!e.load(DATA,&err)){printf("load fail %s\n",err.c_str());return 1;}
  abc::Options sp; sp.shuangpin=true;
  dump("双拼 asgo", e.convert("asgo",sp));
  dump("双拼 womf", e.convert("womf",sp));
  dump("双拼 ni(你)", e.convert("ni",sp));
  dump("双拼 wo(我)", e.convert("wo",sp));
  dump("I123", e.convert("I123"));
  dump("i123", e.convert("i123"));
  std::string ce; bool ac=e.addCustom("zdy","自定义词测试",&ce);
  printf("addCustom ret=%d err=%s\n", (int)ac, ce.c_str());
  dump("uzdy", e.convert("uzdy"));
  dump("u5153", e.convert("u5153"));
  return 0;
}
