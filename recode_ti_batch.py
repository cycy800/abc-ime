#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
recode_ti_batch.py — D-20261213-05 提=横批量改码（入库 / 可重放 / 幂等）

爸爸 4 项裁定里的两项"改/不改"落地：
  项1(改)   : 氵/丬旁 442x -> 412x，第2位 4->1（提当横）。488 字，清单源自
              tidi_scan.txt（项目根，行格式 `字 442x → 412x`）。"将"已在 fdf9898
              改过(现码 4123)，不在清单、不重复。撞码 4123 族最大 117 字，可接受。
  项3(不改) : 礻/衤旁 452x 族 118 字，爸爸终裁 C 方案——全跳过、实改 0。
              原始笔画坐标(Make Me a Hanzi graphics.txt + gen_strokes.classify_stroke)
              逐字核实：第4笔 45 字=点(4)、73 字=撇(3)，无一为提；字面 452x->451x
              实为把第3位「竖」改成横=错码。仅出 recode_ti2_skip.txt，不写 strokes.tsv。
  项2(不改) : 爿=6213 保持原码（提=横针对笔画非部件归一，爿/丬不同字形）。
  项4(不改) : 異=8772 保持原码（高位 51 前缀非廴起笔序列，不适用廴后缀规则）。

幂等：
  - 项1 命中条件 = 现码前三位 `442` 且字在 488 清单；改后 `412` 不再命中。二跑 changed=0。
  - 项3 skip 由当前 strokes.tsv 的 452x 前缀重算，与是否 apply 无关；二跑清单恒同。
  - 非 442x 的清单字（如已改过的）只统计不改写。

用法：
  python recode_ti_batch.py <project_root>            # dryrun（默认），不落盘
  python recode_ti_batch.py <project_root> --apply    # 落盘 strokes.tsv + skip 清单
"""
import os
import sys
import re

STROKES_REL = os.path.join("data", "strokes.tsv")
SCAN_REL = "tidi_scan.txt"
SKIP_REL = "recode_ti2_skip.txt"
RECODE_REL = "recode_ti_batch.txt"

# 项3 逐字原始笔画证据：字 -> (第4笔类型, dx, dy)。来源见模块 docstring。
# t4='4'=点/捺（右上短点），t4='3'=撇（左下），均非提；第3位码恒为 2=竖。
TI3_EVIDENCE = {}
_TI3_ROWS = """\
初\t3\t-42/-73
礻\t4\t106/-93
礼\t4\t80/-84
社\t4\t66/-74
祀\t4\t70/-69
祁\t4\t79/-78
祆\t4\t67/-71
祇\t4\t65/-65
祈\t4\t66/-59
祉\t4\t64/-70
祎\t4\t69/-66
祓\t4\t78/-72
祕\t4\t58/-58
祖\t4\t86/-66
祗\t4\t60/-67
祚\t4\t66/-64
祛\t4\t57/-55
祜\t4\t64/-72
祝\t4\t70/-69
神\t4\t86/-80
祠\t4\t77/-74
祢\t4\t66/-59
祥\t4\t91/-65
祧\t4\t71/-73
祯\t4\t69/-52
祷\t4\t65/-60
祸\t4\t74/-74
祺\t4\t66/-51
祿\t4\t62/-63
禄\t4\t69/-65
禅\t4\t54/-62
禊\t4\t73/-70
禍\t4\t50/-48
禎\t4\t69/-52
福\t4\t51/-60
禕\t4\t85/-69
禚\t4\t78/-71
禛\t4\t63/-62
禧\t4\t68/-57
禪\t4\t62/-62
禮\t4\t58/-62
禰\t4\t75/-71
禱\t4\t69/-66
禳\t4\t82/-69
衤\t3\t-46/-79
补\t3\t-32/-89
衩\t3\t-41/-72
衫\t3\t-48/-95
衬\t3\t-45/-69
衲\t3\t-18/-75
衹\t3\t-37/-77
衽\t3\t-38/-80
衿\t3\t-24/-80
袂\t3\t-31/-80
袄\t3\t-34/-76
袍\t3\t-66/-55
袒\t3\t-30/-70
袖\t3\t-61/-43
袜\t3\t-35/-78
袟\t3\t-23/-63
袢\t3\t-26/-76
被\t3\t-31/-79
袮\t3\t-68/-49
袯\t3\t-77/-52
袱\t3\t-53/-58
袴\t3\t-75/-59
袷\t3\t-63/-41
袼\t3\t-30/-72
裆\t3\t-30/-74
裇\t3\t-18/-80
裉\t3\t-27/-82
裎\t3\t-83/-38
裕\t3\t-35/-72
裙\t3\t-23/-87
補\t3\t-70/-46
裡\t3\t-33/-76
裢\t3\t-59/-42
裣\t3\t-59/-50
裤\t3\t-36/-77
裥\t3\t-52/-43
裨\t3\t-63/-40
裰\t3\t-30/-72
裱\t3\t-85/-48
裸\t3\t-41/-78
裼\t3\t-36/-87
裾\t3\t-92/-49
褂\t3\t-23/-65
複\t3\t-33/-72
褊\t3\t-73/-50
褐\t3\t-78/-57
褓\t3\t-47/-37
褙\t3\t-42/-74
褚\t3\t-55/-37
褛\t3\t-63/-41
褟\t3\t-31/-78
褡\t3\t-65/-59
褥\t3\t-68/-60
褪\t3\t-29/-88
褫\t3\t-15/-76
褲\t3\t-18/-66
褳\t3\t-66/-42
褴\t3\t-59/-53
褵\t3\t-59/-44
褶\t3\t-34/-72
褸\t3\t-14/-76
襁\t3\t-59/-47
襖\t3\t-58/-50
襟\t3\t-71/-43
襠\t3\t-58/-43
襢\t3\t-29/-77
襤\t3\t-64/-59
襦\t3\t-53/-45
襪\t3\t-28/-73
襫\t3\t-55/-50
襯\t3\t-53/-56
襻\t3\t-16/-58
視\t4\t68/-72
视\t4\t64/-72\
"""
for _ln in _TI3_ROWS.splitlines():
    _c, _t, _dd = _ln.split("\t")
    TI3_EVIDENCE[_c] = (_t, _dd)

SCAN_ITEM = re.compile(r"^\s*(\S)\s+(\d{4})\s*→\s*(\d{4})\s*$")
PROTECT = {"爿": "6213", "異": "8772", "将": "4123"}


def load_scan(root):
    """从 tidi_scan.txt 解析项1清单：字 -> (旧码442x, 新码412x)。"""
    items = {}
    with open(os.path.join(root, SCAN_REL), encoding="utf-8") as f:
        for ln in f:
            m = SCAN_ITEM.match(ln)
            if not m:
                continue
            ch, old, new = m.group(1), m.group(2), m.group(3)
            if old.startswith("442") and new == old[:1] + "1" + old[2:]:
                items[ch] = (old, new)
    return items


def main(root, apply=False):
    path = os.path.join(root, STROKES_REL)
    with open(path, encoding="utf-8") as f:
        content = f.read()
    had_final_newline = content.endswith("\n")
    raw = content.split("\n")
    if had_final_newline:
        raw = raw[:-1]  # 去掉末尾空串

    scan = load_scan(root)

    # ---- 项1：442x -> 412x（第2位 4->1），仅清单内字 ----
    changed, already, missing = [], [], []
    out_lines = []
    cur_codes = {}
    for ln in raw:
        p = ln.split("\t")
        if len(p) < 2:
            out_lines.append(ln)
            continue
        ch, code = p[0], p[1]
        cur_codes[ch] = code
        if ch in scan and code.startswith("442") and len(code) == 4:
            old, new = scan[ch]
            if code == old:
                changed.append((ch, old, new))
                out_lines.append(f"{ch}\t{new}")
            else:
                # 码值非清单旧码，疑似已改或漂移，只记录不强改
                already.append((ch, code, old, new))
                out_lines.append(ln)
        else:
            out_lines.append(ln)

    for ch in scan:
        if ch not in cur_codes:
            missing.append(ch)

    # ---- 项3：452x 族 118 字，C 方案全跳过，出 skip 清单 ----
    ti3 = [(ch, code) for ch, code in cur_codes.items()
           if len(code) == 4 and code.startswith("452")]
    ti3.sort(key=lambda x: x[1] + x[0])  # 按码再按字稳定排序

    skip_lines = [
        "# D-20261213-05 项3 礻/衤旁 452x 族 C 方案跳过清单（爸爸终裁，实改 0）",
        "# 裁定：原“第4笔提”分类经原始笔画坐标(Make Me a Hanzi graphics.txt +",
        "#       gen_strokes.classify_stroke)逐字核实为误判——第4笔 45 字=点(4)、73 字=撇(3)，",
        "#       无一为提；字面 452x→451x 实为把第3位「竖」改成横=错码。故全跳过、不写活码。",
        "# 依据列：字 旧码 新码(=旧码,不改) 第4笔类型(dx/dy) 跳过理由",
        f"# 命中 {len(ti3)} 字；证据表覆盖 {len(TI3_EVIDENCE)} 字",
        "字\t旧码\t新码\t第4笔类型(dx/dy)\t跳过理由",
    ]
    ev_miss = []
    for ch, code in ti3:
        t4, dd = TI3_EVIDENCE.get(ch, ("?", "?"))
        if t4 == "?":
            ev_miss.append(ch)
        t4name = {"4": "点/捺(非提)", "3": "撇(非提)", "1": "横/提"}.get(t4, "未知")
        reason = f"第4笔={t4name}({dd})非提；第3位=竖非提；C方案全跳过"
        skip_lines.append(f"{ch}\t{code}\t{code}\t{t4}({dd})\t{reason}")

    # 保护字：确认未进入改码集合
    protect_violation = [(ch, v, cur_codes.get(ch)) for ch, v in PROTECT.items()
                         if cur_codes.get(ch) != v]
    changed_chars = {c for c, _, _ in changed}

    if apply:
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(out_lines) + ("\n" if had_final_newline else ""))
        with open(os.path.join(root, SKIP_REL), "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(skip_lines) + "\n")
        with open(os.path.join(root, RECODE_REL), "w", encoding="utf-8", newline="\n") as f:
            f.write("# D-20261213-05 项1改码清单：字 旧码 新码\n")
            for ch, old, new in changed:
                f.write(f"{ch}\t{old}\t{new}\n")

    print(f"[{'APPLY' if apply else 'DRYRUN'}] strokes={len(raw)} 项1改动={len(changed)} "
          f"项1已改no-op={len(already)} 项1清单缺字={len(missing)} "
          f"项3skip={len(ti3)}(证据缺{len(ev_miss)})")
    if changed:
        print("  项1样例(前12):", changed[:12])
    if already:
        print("  项1 no-op(前12):", already[:12])
    if missing:
        print("  [WARN] 清单字不在表:", missing[:20])
    if ev_miss:
        print("  [WARN] 项3证据缺字:", ev_miss[:20])
    if protect_violation:
        print("  [WARN] 保护字码值异常:", protect_violation)
    else:
        print("  保护字(爿6213/異8772/将4123): 均保持原码 OK")


if __name__ == "__main__":
    root = sys.argv[1] if len(sys.argv) > 1 else os.getcwd()
    main(root, apply="--apply" in sys.argv)
