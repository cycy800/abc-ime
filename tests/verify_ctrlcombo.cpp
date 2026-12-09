// verify_ctrlcombo.cpp — 中文态字母键吞/放行决策矩阵验证（编译级绑定 abc_eat.h）
// 2026-12-07 #6 快捷键冲突：验证 Ctrl/Alt 组合放行、无修饰吞、v/i 例外。
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_ctrlcombo.cpp -o verify_ctrlcombo.exe
#include <cstdio>
#include "abc_eat.h"

static int g_fail = 0, g_pass = 0;

// 断言：EatLetter 应返回 expect
static void chk(const char* name, unsigned vk, bool ctrl, bool alt, bool shift,
                bool codeEmpty, bool candShown, bool vMode, bool iMode, bool expect)
{
    bool got = abc::EatLetter(vk, ctrl, alt, shift, codeEmpty, candShown, vMode, iMode);
    if (got != expect) {
        ++g_fail;
        std::printf("FAIL %-34s vk=%u ctrl=%d alt=%d shift=%d code=%d cand=%d v=%d i=%d -> got=%d want=%d\n",
                    name, vk, (int)ctrl, (int)alt, (int)shift, (int)codeEmpty,
                    (int)candShown, (int)vMode, (int)iMode, (int)got, (int)expect);
    } else {
        ++g_pass;
        std::printf("ok   %s\n", name);
    }
}

int main()
{
    const unsigned A='A', C='C', V='V', S='S', X='X', B='B', I='I', U='U', F='F', E='E', Y='Y', N='N', O='O', W='W';

    // ---- 规则1：Ctrl/Alt 组合放行给应用（本次修复核心） ----
    chk("Ctrl+A 全选",      A, true,false,false, true,false, true,true, false);
    chk("Ctrl+C 复制",      C, true,false,false, true,false, true,true, false);
    chk("Ctrl+V 粘贴",      V, true,false,false, true,false, true,true, false);
    chk("Ctrl+X 剪切",      X, true,false,false, true,false, true,true, false);
    chk("Ctrl+S 保存",      S, true,false,false, true,false, true,true, false);
    chk("Ctrl+B 加粗",      B, true,false,false, true,false, true,true, false);
    chk("Ctrl+I 斜体",      I, true,false,false, true,false, true,true, false);
    chk("Ctrl+U 下划线",    U, true,false,false, true,false, true,true, false);
    chk("Ctrl+Y 重做",      Y, true,false,false, true,false, true,true, false);
    chk("Ctrl+N 新建",      N, true,false,false, true,false, true,true, false);
    chk("Ctrl+O 打开",      O, true,false,false, true,false, true,true, false);
    chk("Ctrl+W 关闭",      W, true,false,false, true,false, true,true, false);
    chk("Alt+F 文件菜单",   F, false,true,false, true,false, true,true, false);
    chk("Alt+E 编辑菜单",   E, false,true,false, true,false, true,true, false);
    chk("Alt+V 视图菜单",   V, false,true,false, true,false, true,true, false);
    chk("Alt+A 窗口菜单",   A, false,true,false, true,false, true,true, false);
    chk("Ctrl+Alt+Del 组合",C, true,true,false,  true,false, true,true, false);
    chk("Ctrl+Shift+A",     A, true,false,true,  true,false, true,true, false);
    chk("Ctrl+Shift+C",     C, true,false,true,  true,false, true,true, false);

    // ---- Ctrl 组合在编码态/候选态也放行（输入法无用途，交应用） ----
    chk("编码态 Ctrl+C",    C, true,false,false, false,false, true,true, false);
    chk("候选态 Ctrl+C",    C, true,false,false, false,true,  true,true, false);

    // ---- 规则3：无修饰字母默认吞（进编码） ----
    chk("空态 A 进编码",    A, false,false,false, true,false, true,true, true);
    chk("空态 C 进编码",    C, false,false,false, true,false, true,true, true);
    chk("空态 V 进编码",    V, false,false,false, true,false, true,true, true);
    chk("编码态 A 追加",    A, false,false,false, false,false,true,true, true);
    chk("候选态 A 追加",    A, false,false,false, false,true, true,true, true);

    // ---- Shift+字母：产品设计（进编码转小写，Shift+I 大写数字）----
    chk("Shift+A 进编码",   A, false,false,true,  true,false, true,true, true);
    chk("Shift+C 进编码",   C, false,false,true,  true,false, true,true, true);

    // ---- 规则2：v/i 模式关闭的起始例外 ----
    chk("v 关 起始 V 放行", V, false,false,false, true,false, false,true, false);
    chk("v 开 起始 V 吞",   V, false,false,false, true,false, true, true, true);
    chk("i 关 Shift+I 放行",I, false,false,true,  true,false, true, false, false);
    chk("i 开 Shift+I 吞",  I, false,false,true,  true,false, true, true, true);
    chk("v 关 编码态 V 吞", V, false,false,false, false,false,false,true, true);  // 例外仅在起始
    chk("i 关 候选态 Shift+I 吞", I, false,false,true, false,true, true,false, true);

    // ---- 非字母：不适用（返回 false，数字/标点/空格走各自分支） ----
    chk("数字 1 非字母",    '1', false,false,false, true,false, true,true, false);
    chk("空格 非字母",      0x20,false,false,false, true,false, true,true, false);
    chk("逗号 非字母",      0xBC,false,false,false, true,false, true,true, false);
    chk("Ctrl+数字 非字母", '1', true,false,false, true,false, true,true, false);

    std::printf("\n==== verify_ctrlcombo: PASS=%d FAIL=%d ====\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
