// verify_mixed.cpp — 验证音形混拼单字候选逻辑（2026-12-08）
// 编译：export PATH="/c/msys64/mingw64/bin:$PATH"; cd "<src-root>" && \
//   g++ -static -Os -s -std=c++17 -DNDEBUG -DABC_NO_TS -DABC_NO_TIP -DABC_NO_WIN \
//   -I . abc_core.cpp tools/verify_mixed.cpp -o tools/verify_mixed.exe \
//   -lgdi32 -luser32 -lshlwapi
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

int main() {
  abc::Engine e;
  std::string err;
  if (!e.load("../data", &err)) { printf("load fail %s\n", err.c_str()); return 1; }
  printf("引擎 lexSize=%zu\n\n", e.lexSize());

  abc::Options opt;

  struct T { const char* code; };
  const T cases[] = {
    {"wong1"}, {"w1"}, {"wang1"}, {"weng1"}, {"wu8"}, {"s2"}, {"z4"},
    {"diann35"}, {"dian3514"}, {"cc71"}, {"shixian1"}, {"xuexi2"},
  };
  for (const auto& t : cases) {
    std::vector<abc::Candidate> v = e.convert(t.code, opt);
    std::string d; int i = 0;
    for (const auto& c : v) {
      if (i++ >= 8) break;
      if (!d.empty()) d += " | ";
      d += c.text;
    }
    printf("%-12s n=%-4zu %s\n", t.code, v.size(), d.c_str());
  }
  return 0;
}
