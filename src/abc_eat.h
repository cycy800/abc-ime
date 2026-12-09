// abc_eat.h — 中文态字母键「吞 / 放行」决策纯函数（无 TSF 依赖，可被 verify 工具编译级单测）
// 2026-12-07 抽自 abc_tip.cpp HandleKey：把 letterEat 判定独立成纯函数，
// 使 verify_ctrlcombo 能以编译级绑定测试所有组合（防镜像漂移）。
//
// 判定规则（中文态 g_ui.chinese 为 true 时）：
//   1. Ctrl / Alt + 字母（编辑/系统/菜单组合，如 Ctrl+A/C/V/X/S/B/I/U、Alt+F/E/V）
//      → 放行给应用（不吞）。输入法自身组合（Ctrl+. 切标点、候选态 Ctrl+数字 选字）
//      不走本函数，由 HandleKey 各自分支处理。
//   2. v / i 模式关闭时，起始的 V / Shift+I → 放行给应用（设置例外）。
//   3. 其余字母 → 吞掉（进拼音编码 / 编码区）。
#pragma once

namespace abc {

// 判定中文态字母键是否被本 TIP 吞掉。
//   vk: 虚拟键码；ctrl/alt: 对应修饰键当前是否按下；
//   shift: Shift 是否按下（用 m_shiftDown，与编码期 Shift+I 大写数字判定一致）；
//   codeEmpty: 编码是否为空；candShown: 候选窗是否显示；
//   vMode/iMode: v/i 数字模式设置开关。
inline bool EatLetter(unsigned vk, bool ctrl, bool alt, bool shift,
                      bool codeEmpty, bool candShown, bool vMode, bool iMode)
{
    const bool letter = (vk >= 'A' && vk <= 'Z');
    if (!letter) return false;
    if (ctrl || alt) return false;                 // 规则1：编辑/系统/菜单组合放行
    if (codeEmpty && !candShown) {                 // 规则2：v/i 模式关闭的起始例外
        if (vk == 'V' && !vMode) return false;
        if (vk == 'I' && shift && !iMode) return false;
    }
    return true;                                   // 规则3：默认吞（进编码）
}

// Caps Lock 直输判定（2026-12-08）：
//   中文态 + Caps Lock 开启 + 无 Ctrl/Alt/Win 时，字母键不再进拼音编码，
//   直接按「Caps XOR Shift」上屏（Caps+Shift = 小写，符合 Windows 标准）。
//   英文态一律返回 false：字母放行给应用，由系统按原生键盘状态输出大小写。
//   本函数不改任何输入法状态，因此退出 Caps 后天然回到触发前的原始状态。
inline bool IsCapsDirect(unsigned vk, bool chinese, bool caps, bool ctrl, bool alt, bool win)
{
    if (!chinese || !caps) return false;
    if (ctrl || alt || win) return false;          // 编辑/系统快捷键不接管
    return vk >= 'A' && vk <= 'Z';
}

// Caps 直输字符：未按 Shift 输出大写，按住 Shift 输出小写（Caps XOR Shift）。
inline char CapsLetterChar(unsigned vk, bool shift)
{
    return shift ? (char)(vk - 'A' + 'a') : (char)vk;
}

} // namespace abc
