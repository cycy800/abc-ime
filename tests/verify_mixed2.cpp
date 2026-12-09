// verify_mixed2.cpp — 深入：a12 / dian351 的预过滤 vs matchCharCodes 语义对比
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_mixed2.cpp ../abc_core.cpp -o verify_mixed2.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static void dump(const char* code, const std::vector<abc::Candidate>& v){
  printf("code=%s 候选数=%zu\n", code, v.size());
  for(size_t i=0;i<v.size() && i<12;++i){
    auto segs = abc::Engine().matchCharCodes(code, v[i].text);
    printf("   [%zu] text=%-8s type=%d hint=%-10s  matchCharCodes=", i, v[i].text.c_str(), v[i].type, v[i].hint.c_str());
    for(auto&s : segs) printf("[%s]", s.c_str());
    printf("\n");
  }
  printf("\n");
}

int main(){
  abc::Engine e; std::string err;
  if(!e.load("../data",&err)){
    printf("load fail %s\n",err.c_str()); return 1; }
  abc::Options opt;
  // a12
  dump("a12", e.convert("a12", opt));
  dump("a123", e.convert("a123", opt));
  // dian 系列
  dump("dian3", e.convert("dian3", opt));
  dump("dian35", e.convert("dian35", opt));
  dump("dian351", e.convert("dian351", opt));
  dump("dian3514", e.convert("dian3514", opt));
  // parseMixed
  for(const char* c : {"a12","a123","dian351"}){
    auto segs = e.parseMixed(c);
    printf("parseMixed(%s):", c);
    for(auto&s : segs) printf(" [py=%s stroke=%s]", s.py.c_str(), s.stroke.c_str());
    printf("\n");
  }
  return 0;
}
