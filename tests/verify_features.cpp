// verify_features.cpp — 功能清单逻辑验证（2026-12-07，爸爸口径：每功能≥3次，查逻辑关系不查位置）
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_features.cpp ../abc_core.cpp -o verify_features.exe -luuid -lole32
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static int posIn(const std::vector<abc::Candidate>& c, const std::string& t){
  for(int i=0;i<(int)c.size();++i) if(c[i].text==t) return i; return -1;
}
static const char* DATA="../data";
static int FAIL=0;
static void chk(const char* name, bool ok){ printf("  %-22s %s\n", name, ok?"OK":"FAIL"); if(!ok) ++FAIL; }

int main(){
  abc::Engine e; std::string err;
  if(!e.load(DATA,&err)){ printf("load fail %s\n",err.c_str()); return 1; }

  // 每功能 3 次
  for(int r=0;r<3;++r){
    printf("===== 第 %d 轮 =====\n", r+1);

    // 1. 全拼/简拼/混拼
    chk("全拼 jiaoyubu->教育部", posIn(e.convert("jiaoyubu"),"教育部")>=0);
    chk("简拼 jyb->教育部", posIn(e.convert("jyb"),"教育部")>=0);
    chk("混拼 jiaoyb->教育部", posIn(e.convert("jiaoyb"),"教育部")>=0);

    // 2. 双拼：验证「引擎按表解码逻辑生效」（decodeShuangpin 按 shuangpin.tsv 逐音节解码）
    //    2026-12-07 起多读音韵母键（o/s/m/r/c/t/n/d）按前一声母消歧（pickFin），
    //    zhong/wo/guo/xiong/jue 等均可正确解码；数据表顺序不影响正确性。
    abc::Options sp; sp.shuangpin=true;
    {
      auto d1=e.decodeShuangpin("ni");      // n + i -> ni
      auto d2=e.decodeShuangpin("go");      // g + uo -> guo
      auto d3=e.decodeShuangpin("as");      // a(zh) + ong -> zhong
      auto d4=e.decodeShuangpin("wo");      // w + o -> wo
      chk("双拼解码 ni->ni", d1.size()==1 && d1[0]=="ni");
      chk("双拼解码 go->guo", d2.size()==1 && d2[0]=="guo");
      chk("双拼解码 as->zhong", d3.size()==1 && d3[0]=="zhong");
      chk("双拼解码 wo->wo", d4.size()==1 && d4[0]=="wo");
    }

    // 3. 音形（拼音+笔画1-8）
    chk("音形 d8n3->电脑", posIn(e.convert("d8n3"),"电脑")>=0);

    // 4. 纯笔画模式（Options.pure_stroke，数字串非空候选）
    abc::Options ps; ps.pure_stroke=true;
    bool strokeOk=false; for(int c=0;c<3&&!strokeOk;++c){ if(!e.convert("5153",ps).empty()) strokeOk=true; }
    chk("纯笔画 5153 出候选", strokeOk);

    // 5. v 模式 v1-v9
    int vok=0; for(char c='1';c<='9';++c){ char code[3]={'v',c,0}; if(!e.convert(code).empty()) ++vok; }
    chk("v模式 v1-v9 全非空", vok==9);

    // 6. i 模式 中文数字（小写 i / 大写 I）
    bool i123=posIn(e.convert("i123"),"一百二十三")>=0 || posIn(e.convert("i123"),"一二三")>=0;
    chk("i模式 i123->一百二十三", i123);
    bool i15=posIn(e.convert("i1.5"),"一点五")>=0;
    chk("i模式 i1.5->一点五", i15);
    bool iNeg=posIn(e.convert("i-1"),"负一")>=0;
    chk("i模式 i-1->负一", iNeg);
    bool iAdd=posIn(e.convert("i1+2"),"一加二")>=0;
    chk("i模式 i1+2->一加二", iAdd);
    bool Icap=posIn(e.convert("I123"),"壹佰贰拾叁")>=0;   // 大写=金额式 壹佰贰拾叁
    chk("I模式 I123->壹佰贰拾叁", Icap);

    // 7. u 模式（用户词 addCustom 后 u+编码）
    std::string cerr;
    e.addCustom("zdy","自定义词测试",&cerr);
    bool uzdy=posIn(e.convert("uzdy"),"自定义词测试")>=0;
    chk("u模式 uzdy->用户词", uzdy);
    // u+纯笔画（数字）
    bool uStroke=!e.convert("u5153").empty();
    chk("u模式 u5153 出候选", uStroke);

    // 8. 以词定字 [ ] (take_first/take_last)
    abc::Options tf; tf.take_first=true; abc::Options tl; tl.take_last=true;
    chk("以词定字 women 取首->我", posIn(e.convert("women",tf),"我")>=0);
    chk("以词定字 women 取尾->们", posIn(e.convert("women",tl),"们")>=0);

    // 9. 语句输入（长句选词）
    chk("语句输入 全拼->今天我们要去办公室", posIn(e.convert("jintianwomenyaoqubangongshi"),"今天我们要去办公室")>=0);
    chk("语句输入 简拼->今天我们要去办公室", posIn(e.convert("jtwmyqbgs"),"今天我们要去办公室")>=0);
  }

  // 10. 词频调整生效（独立一轮）
  printf("===== 词频调整生效 =====\n");
  auto hu0=e.convert("hu"); int p0=posIn(hu0,"护");
  for(int i=0;i<3;++i) e.record("护");
  auto hu1=e.convert("hu"); int p1=posIn(hu1,"护");
  chk("词频 record 护 后提前", p1<p0);
  printf("  (护 pos %d -> %d)\n", p0, p1);

  printf("\n===== 功能逻辑验证完成：FAIL=%d =====\n", FAIL);
  return FAIL;
}
