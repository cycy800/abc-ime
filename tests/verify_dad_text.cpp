// verify_dad_text.cpp — 爸爸 2026-12-07 指定文本 + 四字词组识别验证
// 目的：验证词库能否识别 a) 四字及以上词组/成语 b) 爸爸给定文字里的关键词
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_dad_text.cpp ../abc_core.cpp -o verify_dad_text.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static int posIn(const std::vector<abc::Candidate>& c, const std::string& t){
  for(int i=0;i<(int)c.size();++i) if(c[i].text==t) return i; return -1;
}

struct S{ const char* name; const char* text; const char* full; const char* abbr; };

int main(){
  abc::Engine e; std::string err;
  // 用最终版 deploy10 词库（部署版即运行时词库）
  if(!e.load("../data",&err)){
    printf("load fail %s\n",err.c_str()); return 1; }

  const S s[]={
    // --- 四字词组/成语 ---
    {"成语-一帆风顺","一帆风顺","yifanfengshun","yffs"},
    {"成语-马到成功","马到成功","madaochenggong","mdcg"},
    {"成语-实事求是","实事求是","shishiqiushi","ssqs"},
    {"成语-车水马龙","车水马龙","cheshuimalong","csml"},
    {"成语-精益求精","精益求精","jingyiqiujing","jyqj"},
    {"成语-乘风破浪","乘风破浪","chengfengpolang","cfpl"},
    {"四字-中华人民共和国","中华人民共和国","zhonghuarenmingongheguo","zhrnmghe"},
    {"四字-中央军事委员会","中央军事委员会","zhongyangjunshiweiyuanhui","zyjswyh"},
    // --- 爸爸给定文字里的关键词（2026-12-07） ---
    {"文本-乘联分会","乘联分会","chenglianfenghui","clfh"},
    {"文本-崔东树","崔东树","cuidongshu","cds"},
    {"文本-中国车市","中国车市","zhongguocheshi","zgcs"},
    {"文本-深度调整","深度调整","shendutiaozheng","sdtz"},
    {"文本-终端零售","终端零售","zhongduanlingshou","zdls"},
    {"文本-价格战","价格战","jiagezhan","jgz"},
    {"文本-白热化","白热化","bairehua","brh"},
    {"文本-体感冰冷","体感冰冷","tiganbingleng","tgbl"},
    {"文本-底层逻辑","底层逻辑","dicenglouji","dclj"},
    {"文本-剧烈重构","剧烈重构","juliechonggou","jlchonggou"},
  };

  int fail=0;
  printf("=== 爸爸指定文本 + 四字词组识别验证（deploy10/data）===\n");
  printf("%-22s %-18s %-6s %-6s\n","词组","","全拼pos","简拼pos");
  printf("----------------------------------------------------------------\n");
  for(const auto&x:s){
    int pf=posIn(e.convert(x.full),x.text);
    int pa=posIn(e.convert(x.abbr),x.text);
    // 候选总数
    int n=(int)e.convert(x.full).size();
    bool hit = (pf>=0) || (pa>=0);
    printf("%-22s %-18s %-6d %-6d %s\n", x.name, x.text, pf, pa, hit?"":"  !! 未命中");
    if(!hit){ ++fail; }
  }
  printf("\n===== 验证完成：未命中词组数=%d =====\n", fail);
  return fail;
}
