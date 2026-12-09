// verify_shuangpin.cpp — 双拼「按声母消歧」现状验证（2026-12-07）
// 目的：查明 decodeShuangpin 对多读音韵母键（o/s/m/r/c/t/n/d）是否按声母消歧。
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_shuangpin.cpp ../abc_core.cpp -o verify_shuangpin.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static const char* DATA="../data";

// 期望解码表：码(双拼) -> 期望拼音
struct Case { const char* code; const char* expect; const char* note; };
static int FAIL=0;
static void chk(const char* name, const std::string& got, const std::string& exp){
  bool ok = (got==exp);
  printf("  %-16s got=%-8s exp=%-8s %s\n", name, got.c_str(), exp.c_str(), ok?"OK":"FAIL");
  if(!ok) ++FAIL;
}

int main(){
  abc::Engine e; std::string err;
  if(!e.load(DATA,&err)){ printf("load fail %s\n",err.c_str()); return 1; }

  printf("=== 南大双拼多读音韵母键：按声母消歧现状 ===\n");
  printf("(o键=uo/o, s键=ong/iong, m键=ui/ve, r键=iu/er, c键=in/uai, t键=iang/uang, n键=un/vn, d键=ia/ua)\n\n");

  // 声母键：普通声母=同名；zh->a, ch->e, sh->v（见 kIni）
  struct C { const char* code; const char* exp; const char* note; };
  std::vector<C> cs = {
    // o 键 uo/o：b/p/m/f/w 后 = o；其余声母后 = uo
    {"wo","wo","w+o:我(取o)"},
    {"bo","bo","b+o:波(取o)"},
    {"go","guo","g+o:国(取uo)"},
    {"do","duo","d+o:多(取uo)"},
    {"lo","luo","l+o:落(取uo)"},
    // s 键 ong/iong：j/q/x 后 = iong；其余 = ong
    {"as","zhong","a(zh)+s:中(取ong)"},
    {"ds","dong","d+s:东(取ong)"},
    {"xs","xiong","x+s:雄(取iong)"},
    {"js","jiong","j+s:窘(取iong)"},
    // m 键 ui/ve：j/q/x/y 后 = ue(正词法 ü->u)；n/l 后 = ve；其余 = ui
    {"gm","gui","g+m:贵(取ui)"},
    {"nm","nve","n+m:虐(取ve)"},
    {"jm","jue","j+m:决(取ue)"},
    {"qm","que","q+m:缺(取ue)"},
    {"xm","xue","x+m:学(取ue)"},
    {"ym","yue","y+m:月(取ue)"},
    // r 键 iu/er：零声母 = er；其余 = iu
    {"or","er","o键(零声母)+r:儿(取er)"},
    {"lr","liu","l+r:六(取iu)"},
    // c 键 in/uai：g/k/h/zh/ch/sh 后 = uai；其余 = in
    {"gc","guai","g+c:怪(取uai)"},
    {"hc","huai","h+c:坏(取uai)"},
    {"nc","nin","n+c:您(取in)"},
    // t 键 iang/uang：g/k/h/zh/ch/sh 后 = uang；n/l/j/q/x 后 = iang
    {"gt","guang","g+t:光(取uang)"},
    {"lt","liang","l+t:亮(取iang)"},
    // n 键 un/vn：n/l/j/q/x/y 后 = vn；其余 = un
    {"gn","gun","g+n:滚(取un)"},
    {"yn","yun","y+n:云(取vn)"},
    {"xn","xun","x+n:训(取vn)"},
    // d 键 ia/ua：g/k/h/zh/ch/sh 后 = ua；j/q/x 后 = ia
    {"gd","gua","g+d:瓜(取ua)"},
    {"jd","jia","j+d:家(取ia)"},
  };
  for (auto& c : cs) {
    std::vector<std::string> r = e.decodeShuangpin(c.code);
    std::string got = r.empty() ? "<empty>" : r[0];
    chk(c.code, got, c.exp);
    printf("           (%s)\n", c.note);
  }

  printf("\n===== 双拼声母消歧验证：FAIL=%d =====\n", FAIL);
  return FAIL;
}
