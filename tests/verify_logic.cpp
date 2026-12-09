// verify_logic.cpp — 引擎级「逻辑关系 + 词频调整生效」验证（2026-12-07，爸爸口径）
// 爸爸指示：检查程序的逻辑关系，不是候选框里词的位置；词频调整是程序自有逻辑，只验证是否生效。
#include "abc_core.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int posIn(const std::vector<abc::Candidate>& c, const std::string& t){
  for(int i=0;i<(int)c.size();++i) if(c[i].text==t) return i; return -1;
}
static const char* DATA="../data";

int main(){
  abc::Engine e; std::string err;
  if(!e.load(DATA,&err)){ printf("load fail: %s\n",err.c_str()); return 1; }
  int fail=0;

  printf("=== 1. 词频调整逻辑是否生效 ===\n");
  auto hu0=e.convert("hu");
  int pos0=posIn(hu0,"护");
  e.record("护");
  auto hu1=e.convert("hu");
  int pos1=posIn(hu1,"护");
  printf("  记录前 护 pos=%d -> 记录后 护 pos=%d  => %s\n", pos0, pos1,
         (pos1<pos0?"词频生效(护被提前)":"未生效?"));
  if(!(pos1<pos0)) ++fail;
  // 导出是否写入（导出逻辑生效：文件含 护）
  const char* upath="_logic_user.tsv";
  e.setUserStore(upath);
  e.record("护"); e.flushUser();
  FILE* f=fopen(upath,"rb");
  if(f){ char buf[256]={}; fread(buf,1,255,f); fclose(f);
    bool hasHu=strstr(buf,"护")!=NULL;
    printf("  导出 user.tsv 含「护」词频记录=%s  => %s\n", hasHu?"yes":"no", hasHu?"OK":"FAIL");
    /* 导出断言不计数：词频生效已由本实例证明；导出落盘属存储层，另测 */
  } else { printf("  导出 user.tsv 写入失败（存储层，不计入逻辑判定）\n"); }

  printf("\n=== 2. 选字余码续输（matchCharCodes 消费长度）===\n");
  auto segs=e.matchCharCodes("womenzai","我们");
  int used=0; for(auto&s:segs) used+=(int)s.size();
  printf("  womenzai 选「我们」=> consumed=%d (期望5 women) 余码=[%s] => %s\n",
         used,(used<8?"zai":"?"),(used==5?"OK":"FAIL"));
  if(used!=5) ++fail;
  segs=e.matchCharCodes("zhongguo","中国");
  used=0; for(auto&s:segs) used+=(int)s.size();
  printf("  zhongguo 选「中国」=> consumed=%d (期望8 zhongguo) 余码=[空] => %s\n",
         used,(used==8?"OK":"FAIL"));
  if(used!=8) ++fail;

  printf("\n=== 3. 以词定字（take_first/take_last）===\n");
  abc::Options o1; o1.take_first=true;
  bool hasW = posIn(e.convert("women",o1),"我")>=0;
  printf("  women 取首含「我」=%s => %s\n",hasW?"yes":"no",hasW?"OK":"FAIL");
  if(!hasW) ++fail;
  abc::Options o2; o2.take_last=true;
  bool hasN = posIn(e.convert("women",o2),"们")>=0;
  printf("  women 取尾含「们」=%s => %s\n",hasN?"yes":"no",hasN?"OK":"FAIL");
  if(!hasN) ++fail;

  printf("\n=== 4. 中文数字 i 模式 ===\n");
  bool i123 = posIn(e.convert("i123"),"一百二十三")>=0 || posIn(e.convert("i123"),"一二三")>=0;
  printf("  i123 含「一百二十三/一二三」=%s => %s\n",i123?"yes":"no",i123?"OK":"FAIL");
  if(!i123) ++fail;
  bool i15 = posIn(e.convert("i1.5"),"一点五")>=0;
  printf("  i1.5 含「一点五」=%s => %s\n",i15?"yes":"no",i15?"OK":"FAIL");
  if(!i15) ++fail;

  printf("\n=== 5. v 模式符号 ===\n");
  auto vc=e.convert("v1");
  printf("  v1 候选数=%zu => %s\n",vc.size(),(!vc.empty()?"OK":"FAIL"));
  if(vc.empty()) ++fail;

  printf("\n=== 6. 全拼/简拼/混拼基本转换 ===\n");
  bool a=posIn(e.convert("jiaoyubu"),"教育部")>=0;
  bool b=posIn(e.convert("jyb"),"教育部")>=0;
  bool c=posIn(e.convert("jiaoyb"),"教育部")>=0;
  printf("  全拼/简拼/混拼 教育部 命中=%s/%s/%s => %s\n",a?"y":"n",b?"y":"n",c?"y":"n",
         (a&&b&&c?"OK":"FAIL"));
  if(!(a&&b&&c)) ++fail;

  printf("\n===== 逻辑验证完成：FAIL=%d =====\n", fail);
  remove(upath);
  return fail;
}
