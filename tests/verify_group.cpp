// verify_group.cpp — 验证词组按字数分组各≤180、不丢词库原有词字
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_group.cpp ../abc_core.cpp -o verify_group.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>
#include <map>

static size_t chars_count(const std::string& s);  // 前向声明

static void dump(abc::Engine&e, const char* code){
  std::vector<abc::Candidate> v = e.convert(code);
  std::map<size_t,size_t> byLen;
  for(auto&c : v) byLen[chars_count(c.text)]++;
  printf("code=%-10s 总=%zu  分组=", code, v.size());
  for(auto&kv : byLen) printf("%zu字:%zu ", kv.first, kv.second);
  printf("\n");
}
// 简单 UTF-8 汉字数
static size_t chars_count(const std::string& s){
  size_t n=0;
  for(size_t i=0;i<s.size();){
    unsigned char b=(unsigned char)s[i];
    if(b<0x80){++i;continue;}
    else if((b&0xF0)==0xE0){++n;i+=3;}
    else if((b&0xE0)==0xC0){++n;i+=2;}
    else if((b&0xF8)==0xF0){++n;i+=4;}
    else ++i;
  }
  return n;
}
static bool in(const std::vector<abc::Candidate>& v, const char* t){
  for(auto&c:v) if(c.text==t) return true; return false;
}

int main(){
  abc::Engine e; std::string err;
  if(!e.load("../data",&err)){
    printf("load fail %s\n",err.c_str()); return 1; }
  printf("=== 词组按字数分组验证 ===\n");
  dump(e,"sh"); dump(e,"zh"); dump(e,"d"); dump(e,"women"); dump(e,"jisuanji"); dump(e,"de");
  printf("\n=== 不丢词库词验证（sh/zh 常用词应都在）===\n");
  auto sh = e.convert("sh");
  const char* mustSh[] = {"生活","社会","时候","上海","说话","似乎","上海"};
  for(const char* t : mustSh) printf("  sh含[%s]=%s\n", t, in(sh,t)?"Y":"N");
  auto zh = e.convert("zh");
  const char* mustZh[] = {"转换","之后","最后","综合","指挥","只好","中国"};
  for(const char* t : mustZh) printf("  zh含[%s]=%s\n", t, in(zh,t)?"Y":"N");
  return 0;
}
