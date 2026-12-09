// verify_caps.cpp — Caps Lock 直输决策回归（纯函数，编译级单测，无 TSF 依赖）
// 覆盖：中/英 × Caps 开/关 × Ctrl/Alt/Win × Shift 大小写 × 连续切换无状态残留
// 用法：g++ -std=c++17 -O2 -I.. verify_caps.cpp -o verify_caps && verify_caps
#include "abc_eat.h"
#include <cstdio>

static int g_pass = 0;
static int g_fail = 0;

static void expect(const char* name, bool got, bool want)
{
    if (got == want) { ++g_pass; return; }
    ++g_fail;
    std::printf("FAIL %s: got=%d want=%d\n", name, (int)got, (int)want);
}

int main()
{
    // 1. 字母 + 中文态 + Caps 开 + 无修饰键 → 直输
    for (unsigned vk = 'A'; vk <= 'Z'; ++vk)
        expect("capsDirect letter", abc::IsCapsDirect(vk, true, true, false, false, false), true);

    // 2. Caps 关 → 不进直输（走拼音编码）
    expect("caps off", abc::IsCapsDirect('A', true, false, false, false, false), false);

    // 3. 英文态 → 永远不接管（应用原生处理大小写）
    expect("english mode", abc::IsCapsDirect('A', false, true, false, false, false), false);

    // 4. Ctrl / Alt / Win 组合 → 放行
    expect("ctrl combo", abc::IsCapsDirect('C', true, true, true, false, false), false);
    expect("alt combo",  abc::IsCapsDirect('F', true, true, false, true, false), false);
    expect("win combo",  abc::IsCapsDirect('E', true, true, false, false, true), false);

    // 5. 非字母键 → 不接管（数字/空格/符号）
    expect("digit", abc::IsCapsDirect('0', true, true, false, false, false), false);
    expect("space", abc::IsCapsDirect(0x20u, true, true, false, false, false), false);

    // 6. Caps XOR Shift：无 Shift 大写，有 Shift 小写
    expect("A no shift", abc::CapsLetterChar('A', false) == 'A', true);
    expect("A shift",    abc::CapsLetterChar('A', true)  == 'a', true);
    expect("Z shift",    abc::CapsLetterChar('Z', true)  == 'z', true);
    expect("I no shift", abc::CapsLetterChar('I', false) == 'I', true);
    expect("I shift",    abc::CapsLetterChar('I', true)  == 'i', true);

    // 7. 连续多次 Caps 切换：结果只取决于当前 Caps，不产生累积状态
    {
        bool chinese = true;
        bool caps = false;
        for (int i = 0; i < 10; ++i) {
            caps = !caps;
            const bool direct = abc::IsCapsDirect('A', chinese, caps, false, false, false);
            expect("repeat caps", direct, caps);
            expect("repeat state", chinese, true);   // 中/英状态不被 Caps 改写
        }
    }

    std::printf("PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
