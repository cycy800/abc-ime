// verify_remaining.cpp — 逐段选字「余码续输」可重跑验收（2026-12-07 重新复刻）
// 验收目标：候选上屏后，引擎 matchCharCodes 必须算出它实际消费的编码长度；
// 余码必须能继续 convert 出候选，绝不静默丢弃。
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_remaining.cpp ../abc_core.cpp -o verify_remaining.exe
#include <cstdio>
#include <string>
#include <vector>
#include "abc_core.h"

static int failures = 0;
static void check(bool ok, const char* label) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}

int main() {
    abc::Engine e;
    std::string err;
    const char* dataDir =
        "../data";
    const bool loaded = e.load(dataDir, &err);
    check(loaded, "词库加载");
    if (!loaded) { std::printf("err=[%s]\n", err.c_str()); return 1; }

    // 逐段选字的典型场景：显式指定「用户选中的候选」，验证它消费的编码长度与余码。
    // 注意：不能拿 convert 首选当上屏对象——引擎排序会因词频把「好嘛」排在 nihaoma
    // 首位，而它的实际编码是 haoma，与 nihaoma 前缀不符，matchCharCodes 会返回空
    // （此时保守整串消费是正确的，不存在「余码」概念）。
    struct Case { const char* code; const char* picked; const char* expectRemain; };
    const Case cases[] = {
        { "womenzai",   "我们",     "zai"      },  // 选「我们」-> 余码 zai
        { "nihaoma",    "你好",     "ma"       },  // 选「你好」-> 余码 ma
        { "wodemingzi", "我的",     "mingzi"   },  // 选「我的」-> 余码 mingzi
        { "zhongguo",   "中国",     ""          },  // 整词消费完，回空态
        { "nihao",      "你好",     ""          },  // 整词消费完，回空态
        { "xianzai",    "现在",     ""          },  // 整词消费完，回空态
    };

    for (const auto& c : cases) {
        const std::string code(c.code);

        // 算这条候选消费的编码长度
        const std::string picked(c.picked);
        auto segs = e.matchCharCodes(code, picked);
        size_t used = 0;
        for (const auto& s : segs) used += s.size();
        if (used > code.size()) used = code.size();
        const std::string remain = (used > 0 && used < code.size())
                                 ? code.substr(used) : std::string();

        std::printf("code=%-12s picked=%-8s used=%zu remain=[%s]\n",
                    code.c_str(), picked.c_str(), used, remain.c_str());
        check(remain == c.expectRemain, c.code);

        // 余码必须能继续出候选（否则等于丢字）
        if (!remain.empty()) {
            auto next = e.convert(remain);
            check(!next.empty(), c.code);
        }
    }

    std::printf("\n=== %d failure(s) ===\n", failures);
    return failures ? 1 : 0;
}
