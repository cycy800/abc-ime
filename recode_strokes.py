#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
recode_strokes.py — D-20261213-03 词库笔画码批量改码（智能abc / abc_tip TSF）

对 data/strokes.tsv 执行爸爸拍板的 4 条改码规则（确定性、可重跑、幂等）：
  R1 全部笔画码截断为最多前 4 位（多余位删除；允许重码，靠候选消歧）。
  R2 含"口"部件字：首位改 8（第二位=去口后编码，见文末口径说明）。
  R3 "士"字头 / "杀"字头：首位改 7（第二位=去字头后编码）。
  R4 全部宝盖头(宀)字：前 2 位改 44。

规则优先级（写在代码里、便于审查）：
  R4(宀44) -> R3(士/杀7) -> R2(口8) -> R1(截断4位，最后统一做)
  各规则作用于互不重叠的码前缀（435 / 3415 / 71 / 8 开头），按"码前缀门控"
  单次遍历即互不破坏；R1 永远最后，保证截断看到的是最终码。

幂等性（可重跑）：
  - R4 命中条件 startswith('435')：改后以 '44' 开头 -> 不再命中 435。
  - R3 命中条件 startswith('3415')：改后以 '7' 开头 -> 不再命中 3415。
  - R2 "首位改8"：只对已 8 开头者 no-op 记录；非 8 的含口候选只列审查、不自动改。
  - R1 截断：len<=4 时不变。
  => 对同一输入跑两次结果一致。

口径说明（重要，供东瑶抽检）：
  * R4「前2位改44」按字面实现：把码的前 2 位改写为 "44"，第 3 位起保留原码。
    仅对识别为宝盖头的字（码前缀 '435'）生效。
  * R3「首位改7」：把码的第 1 位改写为 "7"，其余位保留。
    门控：'3415'(杀头，第1位 3->7 生效) / '71'(士头，第1位已是 7，记录为 no-op)。
  * R2「首位改8」：对已 8 开头的"口"标记族记录 no-op；
    "非 8 开头但疑似含口"的字（和/商/高/田/台/古/句/召/吉/品/国/回/周/同/名/号/右/可/盍…）
    不自动改码，全部写入审查清单 review_kou_suspect，交东瑶人工确认。
  * "第二位=去部件后编码" 的完整重构需要 部件拆解库（本项目无），超出确定性批量
    改码范围；本次只做"标记位(首位/前2位)+截断"的确定性改动，完整重构列风险待后续。

备份与幂等：脚本不改写自身；配合 .bak 备份使用（见调用处）。
用法：python recode_strokes.py <project_root>
"""
import os
import sys

STROKES_REL = os.path.join("data", "strokes.tsv")


def recode(code: str):
    """返回 (改后码, 命中规则标签列表)。确定性、幂等。"""
    new = code
    tags = []
    # ---- R4 宝盖头(宀)：码前缀 435 -> 前2位改 44
    if new.startswith("435"):
        new = "44" + new[2:]
        tags.append("R4宀->44")
    # ---- R3 士/杀头：首位改 7
    elif new.startswith("3415"):      # 杀头：第1位 3 -> 7，其余保留
        new = "7" + new[1:]
        tags.append("R3杀->7")
    elif new.startswith("71"):        # 士头：第1位已是 7，记录 no-op
        tags.append("R3士=7(noop)")
    # ---- R2 含口：首位改 8（对已 8 开头者 no-op 记录；非 8 者走审查清单）
    if new.startswith("8") and not any(t.startswith("R4") for t in tags):
        tags.append("R2口=8(noop)")
    # ---- R1 截断为最多 4 位（永远最后）
    if len(new) > 4:
        new = new[:4]
        tags.append("R1->4")
    return new, tags


# 非 8 开头、但人工判定"疑似含口部件"的字（交东瑶抽检；不自动改码）。
# 口径：按部首/结构人工判定，误报已剔除——白(381)、百(1381)、直(7811)、
#       自(3811)、首(4313)、盍(716252 属71族) 结构均不含口部件，不在列。
# 吉/喆/嘉/壴 实为「士头+口下」(718族，已被 R3 士头7 标记)，保留供东瑶
# 确认"口下"是否也算"含口部件"；若算，则 718 族还需叠加首位8。
KOU_SUSPECT = [
    "和", "商", "古", "句", "召", "可", "台", "右", "叵", "同",
    "名", "周", "田", "吉", "喆", "嘉", "壴", "高",
]
KOU_SUSPECT = sorted(set(KOU_SUSPECT))


def main(root: str):
    path = os.path.join(root, STROKES_REL)
    with open(path, encoding="utf-8") as f:
        raw_lines = [ln.rstrip("\n") for ln in f]

    changed = []          # (字, 改前, 改后, 规则)
    kou_review = []       # (字, 现码)  非8疑似含口

    # 先一遍：应用改码（规则确定性、幂等）。
    out_lines = []
    seen_chars = set()
    applied_codes = {}    # 字 -> 应用后的码
    for ln in raw_lines:
        if not ln.strip():
            out_lines.append(ln)
            continue
        parts = ln.split("\t")
        if len(parts) < 2:
            out_lines.append(ln)
            continue
        ch, code = parts[0], parts[1]
        seen_chars.add(ch)
        new, tags = recode(code)
        if new != code:
            changed.append((ch, code, new, "+".join(tags)))
            out_lines.append(f"{ch}\t{new}")
            applied_codes[ch] = new
        else:
            out_lines.append(ln)
            applied_codes[ch] = code

    # 二遍（确定性口径）：待审名单只看 KOU_SUSPECT ∩ 词库，按「应用后码值」判 8 头，
    # 不依赖本轮 changed 数 => 第 1 跑（改码进行中）与第 2 跑（changed=0）输出恒同。
    # 二跑时 applied_codes 就是现状码值，12 字改码与否不影响该名单口径。
    for ch in KOU_SUSPECT:
        if ch not in seen_chars:
            continue
        cur = applied_codes[ch]
        if not cur.startswith("8"):
            kou_review.append((ch, cur))

    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out_lines) + ("\n" if raw_lines and raw_lines[-1] == "" else ""))

    # 审查清单统一由 gen_review.py（基于 .bak 备份 diff）生成，
    # 本脚本只管改码，避免幂等第 2 跑（changed=0）把清单覆盖成空。
    from collections import Counter
    hit = Counter()
    for ch, code, new, rule in changed:
        for p in rule.split("+"):
            hit[p] += 1

    print(f"[recode] total={len(raw_lines)} changed={len(changed)}")
    print("[recode] " + (" ".join(f"{k}命中={v}" for k, v in hit.most_common())
                       or "无命中（幂等二跑，changed=0 属正常）"))
    print(f"[recode] 非8疑似含口待审={len(kou_review)}（清单见 gen_review.py 产出）")


if __name__ == "__main__":
    root = sys.argv[1] if len(sys.argv) > 1 else os.getcwd()
    main(root)
