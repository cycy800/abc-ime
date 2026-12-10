// extract_tier0_hot.cpp — 构建期 Tier0 热文件抽取器（照老方案，2026-12-10 二轮）
//
// 目的：把 words.tsv / sentences.tsv 中「词频 w >= 阈值」的热行抽成一份小文件
//       data/tier0_hot.tsv（~1.6MB，12,676 行 @ 默认 5000/5000）。运行时 load()
//       优先读它做同步 Tier0 索引（首键几十 ms），全量冷行交给后台线程补（0-diff）。
// 本工具独立于 abc_core（纯文件过滤），无明文密钥、无硬编码绝对路径（走参数）。
//
// 热文件格式（TAB 分隔，UTF-8）：
//   首行文件头（运行时据此校验阈值是否匹配，不匹配则回退全量 tsv 解析）：
//     #abc-tier0-hot\twordMin=<W>\tsentMin=<S>\twords=<Nw>\tsents=<Ns>
//   数据行（words 与 sentences 合并，保留来源 type 以支持 (text,type) 去重）：
//     <text>\t<type>\t<w>          type: 1=words(词)  2=sentences(短句)
//
// 编译（爸爸本机前台 CMD，工具链解析同 build_ime.bat）：
//   set TC64=C:\msys64\mingw64
//   %TC64%\bin\g++.exe -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 ^
//     -fexec-charset=UTF-8 -static extract_tier0_hot.cpp -o extract_tier0_hot.exe
// 运行（在 tools\ 目录）：
//   extract_tier0_hot.exe --data ..\data [--wordmin 5000] [--sentmin 5000]
//     -> 写 ..\data\tier0_hot.tsv，打印行数与字节数；退出码 0=成功。
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {
std::string readFile(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return "";
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
std::string stripBom(std::string s) {
  if (s.size() >= 3 && (unsigned char)s[0] == 0xEF &&
      (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
    s.erase(0, 3);
  return s;
}
long long stollSafe(const std::string& s, long long def) {
  try { return std::stoll(s); } catch (...) { return def; }
}

struct TsvLine { std::string text; long long w; };

// 读一份「text\tw」tsv，返回所有 w>=min 的热行（跳过空 text / 空行，与运行时 readTsv 口径一致）。
std::vector<TsvLine> filterHot(const std::string& file, long long min) {
  std::vector<TsvLine> out;
  std::string buf = stripBom(readFile(file));
  if (buf.empty()) return out;
  std::istringstream is(buf);
  std::string line;
  while (std::getline(is, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    // 按 TAB 切前两列；text 为空或列不足跳过（运行时 readTsv 同口径）。
    std::string text = line, wcol;
    size_t tab = line.find('\t');
    if (tab != std::string::npos) { text = line.substr(0, tab); wcol = line.substr(tab + 1); }
    else continue;
    if (text.empty()) continue;
    long long w = stollSafe(wcol, 100);
    if (w >= min) out.push_back({text, w});
  }
  return out;
}
}  // namespace

int main(int argc, char** argv) {
  std::string dataDir = "..\\data";
  long long wordMin = 5000, sentMin = 5000;
  std::string outFile;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&](const char* what) -> std::string {
      if (i + 1 >= argc) { std::printf("[ERROR] missing value for %s\n", what); return ""; }
      return argv[++i];
    };
    if (a == "--data") dataDir = next("--data");
    else if (a == "--wordmin") wordMin = stollSafe(next("--wordmin"), 5000);
    else if (a == "--sentmin") sentMin = stollSafe(next("--sentmin"), 5000);
    else if (a == "--out") outFile = next("--out");
    else if (a == "--help" || a == "-h") {
      std::printf("usage: extract_tier0_hot.exe [--data DIR] [--wordmin N] "
                  "[--sentmin N] [--out FILE]\n");
      return 0;
    }
  }
  if (outFile.empty()) outFile = dataDir + "\\tier0_hot.tsv";

  std::vector<TsvLine> words = filterHot(dataDir + "\\words.tsv", wordMin);
  std::vector<TsvLine> sents = filterHot(dataDir + "\\sentences.tsv", sentMin);

  std::ofstream f(outFile, std::ios::binary | std::ios::trunc);
  if (!f) { std::printf("[ERROR] cannot write %s\n", outFile.c_str()); return 1; }
  // 文件头：阈值 + 各行数，运行时据此校验（阈值不匹配 -> 回退全量 tsv）。
  f << "#abc-tier0-hot\twordMin=" << wordMin << "\tsentMin=" << sentMin
    << "\twords=" << words.size() << "\tsents=" << sents.size() << "\n";
  auto emit = [&](const std::vector<TsvLine>& v, int type) {
    for (const auto& r : v) {
      // text 本身含 TAB 不可能（tsv 字段分隔）；原样写 text + type + w。
      f << r.text << "\t" << type << "\t" << r.w << "\n";
    }
  };
  emit(words, 1);
  emit(sents, 2);
  f.flush();
  const bool ok = f.good();
  if (!ok) { std::printf("[ERROR] write failed for %s\n", outFile.c_str()); return 1; }

  std::printf("[OK] tier0_hot extracted -> %s\n", outFile.c_str());
  std::printf("     wordMin=%lld sentMin=%lld  words_hot=%zu sents_hot=%zu total=%zu rows\n",
              wordMin, sentMin, words.size(), sents.size(), words.size() + sents.size());
  std::printf("     file bytes = %zu\n", std::filesystem::exists(outFile) ?
              (size_t)std::filesystem::file_size(outFile) : (size_t)0);
  return ok ? 0 : 1;
}
