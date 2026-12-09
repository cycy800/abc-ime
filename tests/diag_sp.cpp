#include "abc_core.h"
#include <cstdio>
int main(){
  abc::Engine e; std::string err;
  if(!e.load("../data",&err)){printf("load fail %s\n",err.c_str());return 1;}
  for(const char* c:{"asgo","womf","wo","ni","as"}){
    auto s=e.decodeShuangpin(c);
    printf("decode(%s)=",c); for(auto&x:s) printf("[%s]",x.c_str()); printf("\n");
  }
  return 0;
}
