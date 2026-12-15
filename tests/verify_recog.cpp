// verify_recog.cpp — S2 全量识别率对比（多变体改造前后，不降即达标）
// 口径（贴近真实输入：用户打**完整**笔画码选字）：
//   · baseline（改造前）：HEAD 旧**单码**词库（无逗号行）+ 新读取端——
//     无逗号行读取端行为与改造前逐位一致（向后兼容条款本身），故等价改造前。
//   · full（改造后）：S1 定稿多变体词库（每行 主码,变体…）+ 新读取端。
// 探针集（共用）：每字 = 完整主码 + 全部完整变体码（S2 容错码）。
// 识别判定：纯笔形通路 e.pureStroke(完整码,"") 候选集（300 上限）含目标字。
// 报告：主码识别率 baseline vs full（不降 = 达标）、变体容错命中率（S2 净收益）、
//       短前缀（预输入阶段 1~3 位）池大小对照（说明 300 截断影响面）。
// 编译：g++ -std=c++17 -O2 -finput-charset=UTF-8 -fexec-charset=UTF-8 -I.. \
//       verify_recog.cpp ../src/abc_core.cpp -o _vtest/recog.exe -static -lkernel32 -luser32
// 用法：_vtest/recog.exe [dataDir] [oldSingleCodeTsv]
//       oldSingleCodeTsv 缺省 = ../build/strokes_old_single.tsv（git show HEAD:data/strokes.tsv）
#include "abc_core.h"
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>
#include <unordered_map>
#ifdef _WIN32
#include <direct.h>
#endif

namespace {
std::string mainKeyOf(const std::string& ks) {
  const size_t q = ks.find(',');
  return q == std::string::npos ? ks : ks.substr(0, q);
}
bool findCand(const std::vector<abc::Candidate>& v, const std::string& t) {
  for (const auto& c : v) if (c.text == t) return true;
  return false;
}
// 建临时 data 目录：strokes.tsv 重写为给定行，其余词库二进制拷贝（load 需 pinyin/words）
std::string makeTmpData(const std::string& dataDir, const std::string& tag,
                        const std::string& strokesBody) {
  const std::string tmpDir = dataDir + "/_recog_" + tag;
#ifdef _WIN32
  _mkdir(tmpDir.c_str());
#endif
  { std::ofstream o(tmpDir + "/strokes.tsv", std::ios::binary);
    o.write(strokesBody.data(), (std::streamsize)strokesBody.size()); }
  const char* need[] = {"pinyin.tsv","words.tsv","sentences.tsv","phrase_pinyin.tsv",
                         "rules.tsv","shuangpin.tsv","tier0_hot.tsv"};
  for (const char* n : need) {
    std::string buf;
    { std::ifstream f(dataDir + "/" + n, std::ios::binary); if (!f) continue;
      std::istreambuf_iterator<char> it(f), end; buf.assign(it, end); }
    if (buf.empty()) continue;
    std::ofstream o2(tmpDir + "/" + n, std::ios::binary);
    o2.write(buf.data(), (std::streamsize)buf.size());
  }
  return tmpDir;
}
}  // namespace

int main(int argc, char** argv) {
  const std::string dataDir = argc > 1 ? argv[1] : "../data";
  const std::string oldTsvPath = argc > 2 ? argv[2] : "../build/strokes_old_single.tsv";

  // 1) 新词库（多变体）与旧词库（单码）原文
  auto slurp = [](const std::string& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::istreambuf_iterator<char> it(f), end; out.assign(it, end);
    return true;
  };
  std::string newTsv, oldTsvBuf;
  if (!slurp(dataDir + "/strokes.tsv", newTsv) || !slurp(oldTsvPath, oldTsvBuf)) {
    printf("recog: 读不到词库（dataDir=%s oldTsv=%s）\n", dataDir.c_str(), oldTsvPath.c_str());
    return 1;
  }

  // 2) 解析新词库：字 -> 「主码,变体…」
  std::vector<std::string> charsList;
  std::unordered_map<std::string, std::string> keysOf;
  {
    std::string buf = newTsv;
    if (buf.size() >= 3 && (unsigned char)buf[0]==0xEF && (unsigned char)buf[1]==0xBB &&
        (unsigned char)buf[2]==0xBF) buf.erase(0, 3);
    size_t p = 0;
    while (p < buf.size()) {
      const size_t nl = buf.find('\n', p);
      std::string line = buf.substr(p, nl == std::string::npos ? std::string::npos : nl - p);
      p = (nl == std::string::npos) ? buf.size() : nl + 1;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      const size_t tab = line.find('\t');
      if (tab == std::string::npos || line.empty()) continue;
      const std::string ch = line.substr(0, tab);
      const std::string keys = line.substr(tab + 1);
      if (ch.empty() || keys.empty()) continue;
      keysOf[ch] = keys;
      charsList.push_back(ch);
    }
  }
  printf("recog: 新词库 %zu 字（多变体）；旧单码词库 %s\n",
         charsList.size(), oldTsvPath.c_str());

  // 3) 两个临时词库目录（baseline=旧单码 / full=新多变体），各载一个引擎
  const std::string baseDir = makeTmpData(dataDir, "base", oldTsvBuf);
  const std::string fullDir = makeTmpData(dataDir, "full2", newTsv);
  abc::Engine eb, ef; std::string err;
  if (!eb.load(baseDir, &err)) { printf("recog: baseline load 失败 %s\n", err.c_str()); return 1; }
  if (!ef.load(fullDir, &err)) { printf("recog: full load 失败 %s\n", err.c_str()); return 1; }

  // 4) 探针：每字完整主码 + 全部完整变体
  struct Stat { long long probes = 0, hit = 0; };
  Stat baseMain, fullMain, baseVar, fullVar;
  for (const auto& ch : charsList) {
    const std::string mk = mainKeyOf(keysOf[ch]);
    baseMain.probes++; fullMain.probes++;
    if (findCand(eb.pureStroke(mk, ""), ch)) baseMain.hit++;
    if (findCand(ef.pureStroke(mk, ""), ch)) fullMain.hit++;
    size_t p = 0;
    for (;;) {
      const size_t q = keysOf[ch].find(',', p);
      const size_t e2 = (q == std::string::npos) ? keysOf[ch].size() : q;
      if (q != std::string::npos) {
        const std::string v = keysOf[ch].substr(p + 1, e2 - p - 1);
        baseVar.probes++; fullVar.probes++;
        if (findCand(eb.pureStroke(v, ""), ch)) baseVar.hit++;
        if (findCand(ef.pureStroke(v, ""), ch)) fullVar.hit++;
      }
      if (q == std::string::npos) break;
      p = q + 1;
    }
  }
  auto pct = [](const Stat& s) { return s.probes ? (double)s.hit / s.probes * 100.0 : 0.0; };
  printf("主码识别率（打正确完整码能选到该字）：baseline %.4f%% (%lld/%lld) -> full %.4f%% (%lld/%lld)  %s\n",
         pct(baseMain), baseMain.hit, baseMain.probes,
         pct(fullMain), fullMain.hit, fullMain.probes,
         (pct(fullMain) >= pct(baseMain) - 1e-9) ? "[不降 PASS]" : "[下降 FAIL]");
  printf("变体容错命中率（打易错码也能选到该字，S2 净收益）：baseline %.4f%% (%lld/%lld) -> full %.4f%% (%lld/%lld)\n",
         pct(baseVar), baseVar.hit, baseVar.probes,
         pct(fullVar), fullVar.hit, fullVar.probes);

  // 5) 短前缀（预输入阶段）池大小对照：300 截断影响面（信息项，非判据）
  printf("短前缀候选池（纯笔形 300 上限）baseline vs full：\n");
  for (const char* pre : {"3", "35", "358"}) {
    const size_t bs = eb.pureStroke(pre, "").size(), fs = ef.pureStroke(pre, "").size();
    printf("  %s : base=%zu  full=%zu  %s\n", pre, bs, fs,
           fs > 300 ? "(full 触顶300，预输入截断面增大)" : "");
  }

  // 6) 总判定：主码识别率不降
  const bool ok = (pct(fullMain) >= pct(baseMain) - 1e-9);
  printf("判定：%s（主码识别率 %s；变体容错 full %.4f%%）\n",
         ok ? "PASS 全量识别率不降" : "FAIL 主码识别率下降",
         ok ? ">=基线" : "<基线", pct(fullVar));
  return ok ? 0 : 2;
}
