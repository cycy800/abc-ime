// verify_seg.cpp — 编码框「段待选 / 回退」纯引擎回归（2026-12-08）
// 覆盖：
//   1) segmentBounds 编码单元边界（全拼 / 简拼 / 音形 / 纯笔形 / 空串）
//   2) convertSegment 只返回完整消费该段编码的候选
//   3) 段链模拟：最长匹配逐段锁定后，完整编码不丢任何字符
//   4) 回退：段0按前驱边界缩短，移出字母完整并入余码
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>

static int g_pass = 0;
static int g_fail = 0;

static void check(const char* name, bool ok)
{
    if (ok) { ++g_pass; return; }
    ++g_fail;
    std::printf("FAIL %s\n", name);
}

// 编码单元边界断言
static void checkBounds(abc::Engine& e, const std::string& code,
                        const std::vector<size_t>& want,
                        const abc::Options& opt = abc::Options())
{
    const auto got = e.segmentBounds(code, opt);
    bool ok = got.size() == want.size();
    for (size_t i = 0; ok && i < got.size(); ++i) ok = (got[i] == want[i]);
    if (!ok) {
        std::printf("FAIL bounds [%s] got=", code.c_str());
        for (size_t x : got) std::printf("%zu,", x);
        std::printf("\n");
    }
    check("segmentBounds", ok);
}

// 段候选断言：非空且每条候选完整消费该段全部编码
static void checkSeg(abc::Engine& e, const std::string& code, size_t len,
                     const abc::Options& opt = abc::Options())
{
    const auto v = e.convertSegment(code, len, opt);
    check("segment non-empty", !v.empty());
    const std::string prefix = code.substr(0, len);
    for (const auto& c : v)
        check("segment full consume", e.codeConsume(prefix, c.text, opt) == prefix.size());
}

int main()
{
    abc::Engine e;
    std::string err;
    if (!e.load("../data", &err)) { std::printf("LOAD_FAIL %s\n", err.c_str()); return 1; }

    // 1) 编码单元边界
    checkBounds(e, "womenzai", {2, 5, 8});
    checkBounds(e, "women", {2, 5});
    checkBounds(e, "wo", {1, 2});                 // 单音节：退化为逐字母边界
    checkBounds(e, "", {});
    checkBounds(e, "hjzsf", {1, 2, 3, 4, 5});     // 简拼无法切音节：逐字母
    checkBounds(e, "h6j7", {2, 4});               // 音形：字母+数字单元
    abc::Options ps;
    ps.pure_stroke = true;
    checkBounds(e, "123", {1, 2, 3}, ps);         // 纯笔形：每位数字

    // 2) 段候选完整消费
    checkSeg(e, "womenzai", 5);
    checkSeg(e, "womenzai", 2);
    checkSeg(e, "women", 2);
    checkSeg(e, "zai", 3);
    checkSeg(e, "h6j7", 4);
    checkSeg(e, "123", 3, ps);
    check("segment len invalid", e.convertSegment("women", 0).empty());
    check("segment len overflow", e.convertSegment("women", 99).empty());

    // 3) 段链模拟：最长匹配逐段锁定，完整编码不丢字符
    {
        std::string code = "womenzai";
        std::string chain;
        size_t m = 0;
        auto v = e.convertLongest(code, abc::Options(), &m);
        check("longest has candidates", !v.empty() && m > 0);
        chain += code.substr(0, m);
        code = code.substr(m);
        m = 0;
        auto v2 = e.convertLongest(code, abc::Options(), &m);
        check("remain has candidates", !v2.empty() && m > 0);
        chain += code.substr(0, m);
        code = code.substr(m);
        chain += code;                       // 无解余码原样保留
        check("chain complete", chain == "womenzai");
    }

    // 4) 回退：段0从最长 5 退到前驱边界 2，余码完整 = men + zai
    {
        const auto b = e.segmentBounds("womenzai");
        size_t cur = 5, prev = 0;
        for (size_t x : b) if (x < cur) prev = x;
        check("backtrack prev boundary", prev == 2);
        check("backtrack rest complete", std::string("womenzai").substr(prev) == "menzai");
        checkSeg(e, "womenzai", prev);
    }
    // 音形回退：4 -> 2
    {
        const auto b = e.segmentBounds("h6j7");
        size_t cur = 4, prev = 0;
        for (size_t x : b) if (x < cur) prev = x;
        check("mixed backtrack", prev == 2);
    }
    // 纯笔形回退：3 -> 2
    {
        const auto b = e.segmentBounds("123", ps);
        size_t cur = 3, prev = 0;
        for (size_t x : b) if (x < cur) prev = x;
        check("stroke backtrack", prev == 2);
    }

    std::printf("PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
