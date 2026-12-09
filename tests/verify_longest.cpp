// verify_longest.cpp — 自动成词/最长编码匹配单元测试（纯引擎，无 TSF 依赖）
// 覆盖范围：
//   1) 全拼/混拼/简拼：最长前缀优先、候选零丢失、音节边界、余码可行、逐段迭代
//   2) codeConsume 三模式口径（普通拼音 / 音形混合 / 纯笔形 / 双拼）
//   3) 范围边界：双拼、纯笔形、v/i/u、以词定字(取首/取尾) 与原 convert 完全一致
//   4) 边界输入：空串、单字母、纯数字、长句、重复候选
#include "abc_core.h"
#include <cstdio>
#include <string>
#include <vector>
#include <set>

static int g_pass = 0;
static int g_fail = 0;

static void check(const char* name, bool ok)
{
    if (ok) { ++g_pass; return; }
    ++g_fail;
    std::printf("FAIL %s\n", name);
}

// ---------- 基础性质：最长前缀 / 单调排序 / 无重复 / 余码保留 ----------
static void verify(abc::Engine& e, const std::string& code, size_t wantMinMatch,
                   const abc::Options& opt = abc::Options(), bool skipCoverage = false)
{
    size_t matched = 0;
    const auto v = e.convertLongest(code, opt, &matched);
    std::printf("code=[%s] matched=%zu rest=[%s] n=%zu first=%s\n",
                code.c_str(), matched, code.substr(matched).c_str(), v.size(),
                v.empty() ? "-" : v[0].text.c_str());

    check("matched in range", matched <= code.size());
    check("matched >= min", matched >= wantMinMatch);
    check("empty code -> no match", !code.empty() || (matched == 0 && v.empty()));

    if (matched > 0) {
        check("has candidates", !v.empty());
        // 最长优先：消费长度单调不增，且首个候选恰好消费 matched
        size_t prev = code.size() + 1;
        bool firstOk = false;
        for (size_t i = 0; i < v.size(); ++i) {
            const size_t c = e.codeConsume(code, v[i].text, opt);
            if (i == 0) firstOk = (c == matched);
            check("consume monotonic", c <= prev);
            prev = c;
        }
        check("first consumes matched", firstOk);

        // 无重复候选
        std::set<std::string> seen;
        for (const auto& c : v) check("no duplicate candidate", seen.insert(c.text).second);
    }

    // 余码可行性：截短后剩余编码必须仍能继续匹配（避免劈开音节留下 "ng…"）
    if (matched > 0 && matched < code.size()) {
        size_t m2 = 0;
        const auto v2 = e.convertLongest(code.substr(matched), opt, &m2);
        check("remainder viable", m2 > 0 && !v2.empty());
    }

    // 逐段迭代：取首选、余码继续匹配，最终消费完全部编码
    if (matched > 0 && !skipCoverage) {
        std::string rest = code.substr(matched);
        int guard = 0;
        size_t pos = matched;
        while (!rest.empty() && guard++ < 32) {
            size_t m2 = 0;
            auto v2 = e.convertLongest(rest, opt, &m2);
            if (m2 == 0 || v2.empty()) break;
            pos += m2;
            rest = rest.substr(m2);
        }
        check("iterative covers all", pos == code.size());
    }
}

// 全拼族：convertLongest 只能是 convert 的「同集合重排」，不允许丢任何候选
static void verifySetPreserved(abc::Engine& e, const std::string& code,
                               const abc::Options& opt = abc::Options())
{
    const auto oldv = e.convert(code, opt);
    if (oldv.empty()) return;                     // 整串无候选走截短路径，另行校验
    size_t matched = 0;
    const auto nv = e.convertLongest(code, opt, &matched);
    std::multiset<std::string> a, b;
    for (const auto& c : oldv) a.insert(c.text);
    for (const auto& c : nv) b.insert(c.text);
    check("set preserved (no word lost)", a == b);
}

// 纯字母编码：matched 必须落在拼音音节边界上（不得劈开音节）
static void verifyBoundary(abc::Engine& e, const std::string& code,
                           const abc::Options& opt = abc::Options())
{
    bool allAlpha = !code.empty();
    for (char ch : code)
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))) { allAlpha = false; break; }
    if (!allAlpha) return;
    const auto syl = e.splitPinyin(code);
    if (syl.size() < 2) return;                    // 简拼/无法切分：按逐字母边界
    size_t pos = 0;
    std::set<size_t> bounds;
    for (const auto& s : syl) { pos += s.size(); bounds.insert(pos); }
    if (pos != code.size()) return;
    size_t matched = 0;
    e.convertLongest(code, opt, &matched);
    check("matched on syllable boundary", matched == 0 || bounds.count(matched) > 0);
}

// 双拼 / 纯笔形 / 特殊输入：必须与原 convert 完全一致（数量、顺序、文本）
static void verifyUnchanged(abc::Engine& e, const std::string& code, const abc::Options& opt)
{
    const auto a = e.convert(code, opt);
    size_t matched = 99;
    const auto b = e.convertLongest(code, opt, &matched);
    check("unchanged count", a.size() == b.size());
    for (size_t i = 0; i < a.size() && i < b.size(); ++i)
        check("unchanged text/order", a[i].text == b[i].text);
    check("unchanged matched", matched == (a.empty() ? 0 : code.size()));
    std::printf("unchanged [%s] n=%zu first=%s\n", code.c_str(), b.size(),
                b.empty() ? "-" : b[0].text.c_str());
}

static void verifyConsume(abc::Engine& e, const std::string& code, const std::string& text,
                          size_t want, const abc::Options& opt = abc::Options())
{
    const size_t got = e.codeConsume(code, text, opt);
    if (got != want) std::printf("FAIL consume [%s] [%s] got=%zu want=%zu\n",
                                 code.c_str(), text.c_str(), got, want);
    check("codeConsume", got == want);
}

int main()
{
    abc::Engine e;
    std::string err;
    if (!e.load("../data", &err)) { std::printf("LOAD_FAIL %s\n", err.c_str()); return 1; }

    // ---------- 1. 全拼 / 混拼 / 简拼 ----------
    verify(e, "h6j7zsf3", 1);            // 音形混合长码：必须截短后才出候选
    verify(e, "h6j7", 4);                // 字母+数字单元完整命中
    verify(e, "h6", 2);
    verify(e, "f3", 2);
    verify(e, "h6j7zsf", 1);             // 截短边界：不得劈开 "f3"
    verify(e, "hongjingzuishufu", 1);    // 纯拼音长码：最长前缀
    verify(e, "jintiantianqihenhao", 1); // 长句逐段
    verify(e, "womenzai", 5);            // 我们 + 余码 zai
    verify(e, "womenzaizheli", 1);
    verify(e, "hjzsf", 1);               // 简拼
    verify(e, "zgrm", 1);
    verify(e, "shufu", 5);
    verify(e, "zuishufu", 8);
    verify(e, "wo", 2);
    verify(e, "wm", 1);
    verify(e, "zss", 1);
    verify(e, "s2", 1);
    verify(e, "wu8", 1);
    verify(e, "999999", 0);              // 纯数字不是编码：无解、整串保留
    verify(e, "", 0);                    // 空串

    // 候选集合零丢失 + 音节边界
    const char* pinyinCodes[] = {"women", "womenzai", "hongjingzuishufu", "jintiantianqihenhao",
                                 "shufu", "zuishufu", "hjzsf", "zgrm", "zss"};
    for (const char* c : pinyinCodes) {
        verifySetPreserved(e, c);
        verifyBoundary(e, c);
    }

    // ---------- 2. codeConsume 口径 ----------
    verifyConsume(e, "women", "我们", 5);
    verifyConsume(e, "women", "我", 2);          // 部分消费：余码 men 必须保留
    verifyConsume(e, "women", "们", 0);          // 只匹配后半段：不允许当码首
    verifyConsume(e, "womenzai", "我们", 5);
    verifyConsume(e, "womenzai", "在", 0);
    verifyConsume(e, "h6j7", "幻境", 4);         // 音形混合逐字对照
    verifyConsume(e, "h6", "红", 2);

    abc::Options ps;
    ps.pure_stroke = true;
    verifyConsume(e, "123", "机", 3, ps);

    abc::Options sp;
    sp.shuangpin = true;
    verifyConsume(e, "wo", "我", 2, sp);         // 双拼按 2 键/音节折算

    // ---------- 3. 范围边界：双拼 / 纯笔形 / 特殊输入不变 ----------
    verifyUnchanged(e, "1", ps);
    verifyUnchanged(e, "123", ps);
    verifyUnchanged(e, "5678", ps);

    verifyUnchanged(e, "wo", sp);
    verifyUnchanged(e, "nihc", sp);
    verifyUnchanged(e, "zguo", sp);

    verifyUnchanged(e, "v1", abc::Options());
    verifyUnchanged(e, "i1.5", abc::Options());
    verifyUnchanged(e, "women[", abc::Options());

    abc::Options tf;                              // 以词定字：取首 / 取尾
    tf.take_first = true;
    verifyUnchanged(e, "women", tf);
    abc::Options tl;
    tl.take_last = true;
    verifyUnchanged(e, "women", tl);

    std::printf("PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
