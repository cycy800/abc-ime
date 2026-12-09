// build_index.cpp — 构建期二进制索引生成器（改动4A）
// 独立控制台程序：强制走 tsv 全量重建（含改动3 cs 缓存），再序列化为 data/abc.idx。
// 编译（爸爸本机前台 CMD）：
//   set TC64=C:\msys64\mingw64
//   %TC64%\bin\g++.exe -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 ^
//     -fexec-charset=UTF-8 -I.. ..\abc_core.cpp build_index.cpp -o build_index.exe
//   （也可用 tools\build_index.bat 一键完成）
// 运行时从 tools\ 目录执行，数据目录为 ..\data。
#include "abc_core.h"
#include <chrono>
#include <cstdio>
#include <string>

int main() {
  abc::Engine e;
  // 构建期必须强制走 tsv：避免把已存在的旧 idx 当成源，导致指纹永远"自洽"。
  e.setPreferIndex(false);
  e.clearIndexView();

  std::string err;
  const auto t0 = std::chrono::steady_clock::now();
  if (!e.load("..\\data", &err)) {
    std::printf("[ERROR] load tsv failed: %s\n", err.c_str());
    return 1;
  }
  const auto t1 = std::chrono::steady_clock::now();
  const double loadMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

  if (!e.saveIndex("..\\data\\abc.idx", &err)) {
    std::printf("[ERROR] saveIndex failed: %s\n", err.c_str());
    return 1;
  }
  const auto t2 = std::chrono::steady_clock::now();
  const double saveMs = std::chrono::duration<double, std::milli>(t2 - t1).count();

  std::printf("[OK] abc.idx built from tsv.\n");
  std::printf("     lexSize      = %zu\n", e.lexSize());
  std::printf("     load(tsv)    = %.0f ms\n", loadMs);
  std::printf("     saveIndex    = %.0f ms\n", saveMs);
  std::printf("     usedIndex    = %d (expected 0)\n", e.lastLoadUsedIndex() ? 1 : 0);
  return 0;
}
