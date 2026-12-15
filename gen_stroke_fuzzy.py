#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_stroke_fuzzy.py — S1 笔画容错编码：变体码生成（智能abc / abc_tip TSF）

P-20261215-01 / D-20261215-01（T2 已获爸爸放行；10:04 爸爸指示改按
「只对易错笔画生成变体」的收窄口径重跑，全量版结果另存 data/strokes.tsv.full 留对照）。
数据侧任务，不碰 C++ 引擎。

基准：以 data/strokes.tsv.bak-pre-P01 里的原始主码为准（重跑前由调用方
还原 strokes.tsv 为单码行，本脚本幂等支持多码行）。

对 data/strokes.tsv 中每个字的主码，生成「用户把笔顺打错时仍应命中该字」
的替代码（容错变体码），写回新格式：字<TAB>主码,变体1,变体2,…（主码最前；
无变体时只有主码，保持向后兼容单码行）。

收窄变体规则（全部变体一律截断到 ≤4 位；同一字变体去重；与主码相同者剔除；
只对"易错笔画位"生成，正常笔画位 2竖/6弯/7/8 单独出现时不做变体）：
  V1  记反相邻笔（收窄）：相邻两位对调，仅当这对相邻笔画中至少一位属于
      易混集 {1,3,4,5}；相邻两位都是正常笔画（2/6/7/8）时不生成。
      例 3587 -> 5387,3857（87 对两位均正常，不生成）。
  V2  点撇写反：逐位 4<->3（仅该位=3 或 4 时生成）。
  V2b 横折写反：逐位 1<->5（仅该位=1 或 5 时生成；横=1 折=5）。
  V4  拆笔画多/少一笔（收窄）：
      ① 少一笔 = 去掉末位数字（len-1 前缀码，本身已是前缀，仍显式生成留痕；
         主码只有 1 位时不产生）。
      ② 多一笔 = 只在末位后追加"主码自身已出现的笔画数字"
         （例 816 -> 8161/8166/8168 允许；816 -> 8163 不允许，主码没出现过 3），
         不引入主码没有的正常新笔画；截断 ≤4 位（4 位主码追加后截断回自身，
         按去重规则自然剔除，即 4 位码 V4② 不产生变体）。

幂等性（同一输入跑两次结果一致，第二次 changed=0）：
  变体集合是主码的确定性函数（固定生成顺序 + 保序去重），与是否已含变体无关。
  解析时只取逗号前第一段作为主码 => 二跑重算出同一变体集，行内容不变。

备份（保留 15 天规则，勿删）：
  首跑前自动备份 data/strokes.tsv -> data/strokes.tsv.bak-pre-P01；
  若备份已存在则不覆盖（二跑幂等，不破坏原始备份）。

用法：python gen_stroke_fuzzy.py <project_root>
"""
import os
import sys
from collections import Counter

STROKES_REL = os.path.join("data", "strokes.tsv")
BAK_NAME = "strokes.tsv.bak-pre-P01"
REVIEW_REL = os.path.join("data", "review_stroke_fuzzy.txt")

MAXLEN = 4        # 所有码一律 ≤4 位（对齐 recode_strokes.py R1 口径）
EASY_CONFUSE = set("1345")  # 易混笔画集：横1 撇3 点4 折5；2竖/6弯/7/8 为正常笔画


def _trunc(s: str) -> str:
    return s[:MAXLEN]


def gen_variants(main: str):
    """主码 -> 收窄版变体码列表（确定性顺序、已截断≤4位、去重、剔除主码本身）。

    只对"容易错的笔画"生成变体：
      V1  相邻对调，仅当该对至少一位 ∈ {1,3,4,5}；
      V2  逐位 3<->4；V2b 逐位 1<->5；
      V4  少一笔=去末位（保留）；多一笔=仅追加主码自身已出现的笔画数字。
    """
    main = main.strip()
    out = []
    seen = set()

    def add(v):
        v = _trunc(v)
        if len(v) == 0 or v == main:
            return
        if v not in seen:
            seen.add(v)
            out.append(v)

    # ---- V1（收窄）记反相邻笔：仅该对至少一位属易混集 {1,3,4,5}
    for i in range(len(main) - 1):
        if main[i] in EASY_CONFUSE or main[i + 1] in EASY_CONFUSE:
            add(main[:i] + main[i + 1] + main[i] + main[i + 2:])
    # ---- V2 点撇写反：逐位 4<->3（仅该位=3 或 4）
    for i, d in enumerate(main):
        if d in "34":
            add(main[:i] + ("4" if d == "3" else "3") + main[i + 1:])
    # ---- V2b 横折写反：逐位 1<->5（仅该位=1 或 5）
    for i, d in enumerate(main):
        if d in "15":
            add(main[:i] + ("5" if d == "1" else "1") + main[i + 1:])
    # ---- V4① 少一笔：去末位（前缀码；1 位主码不产生）
    if len(main) > 1:
        add(main[:-1])
    # ---- V4②（收窄）多一笔：仅追加主码自身已出现的笔画数字（去重、按码序），
    # 4 位主码追加后截断回自身 => 被去重剔除，自然不产生变体
    for extra in sorted(set(main)):
        add(main + extra)
    return out


def main(root: str):
    path = os.path.join(root, STROKES_REL)
    bak = os.path.join(root, "data", BAK_NAME)
    review_path = os.path.join(root, REVIEW_REL)

    with open(path, encoding="utf-8") as f:
        raw_lines = [ln.rstrip("\n") for ln in f]

    # 备份：仅首跑创建（不覆盖既有备份，保留15天规则，勿删）
    if not os.path.exists(bak):
        with open(bak, "w", encoding="utf-8", newline="\n") as bf:
            bf.write("\n".join(raw_lines) + ("\n" if raw_lines and raw_lines[-1] == "" else ""))
        print(f"[fuzzy] backup -> data/{BAK_NAME}")

    out_lines = []
    changed = 0
    total_chars = 0
    variants_total = 0
    main_counter = Counter()
    all_code_counter = Counter()
    per_char = []      # (字, [变体…]) 供审查清单

    for ln in raw_lines:
        if not ln.strip():
            out_lines.append(ln)
            continue
        parts = ln.split("\t")
        if len(parts) < 2:
            out_lines.append(ln)
            continue
        ch = parts[0]
        # 主码 = 逗号前第一段（二跑幂等：已含变体时仍只看主码重算）
        main = parts[1].split(",")[0].strip()
        total_chars += 1
        vts = gen_variants(main)
        variants_total += len(vts)
        per_char.append((ch, main, vts))
        main_counter[main] += 1
        all_code_counter[main] += 1
        for v in vts:
            all_code_counter[v] += 1
        new_line = f"{ch}\t{main}" + ("," + ",".join(vts) if vts else "")
        if new_line != ln:
            changed += 1
        out_lines.append(new_line)

    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out_lines) + ("\n" if raw_lines and raw_lines[-1] == "" else ""))

    # ---- 重码统计
    main_coll = {c: n for c, n in main_counter.items() if n > 1}
    all_coll = {c: n for c, n in all_code_counter.items() if n > 1}
    main_rate = len(main_coll) / len(main_counter) * 100 if main_counter else 0
    all_rate = len(all_coll) / len(all_code_counter) * 100 if all_code_counter else 0

    # ---- 甸 样例（实际主码以词库为准）
    sample = next(((ch, m, v) for ch, m, v in per_char if ch == "甸"), None)

    # ---- 待人工查证清单（主码撞码字；供 S3 用 Androws『笔顺笔画大全』查证）
    collide_chars = sorted(ch for ch, m, v in per_char
                           if main_counter[m] > 1)

    with open(review_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("S1 笔画容错变体码 审查清单（gen_stroke_fuzzy.py 产出，供东瑶/爸爸抽检）\n")
        f.write(f"总字数: {total_chars}\n")
        f.write(f"生成变体总数: {variants_total}\n")
        f.write(f"主码重码率: {len(main_coll)}/{len(main_counter)} = {main_rate:.1f}%（主码维度，>1字同码 {len(main_coll)} 组）\n")
        f.write(f"全码重码率: {len(all_coll)}/{len(all_code_counter)} = {all_rate:.1f}%（主码+变体维度，>1字同码 {len(all_coll)} 组）\n")
        if sample:
            ch, m, v = sample
            f.write(f"\n样例 甸 主码={m}\n")
            f.write("变体列表: " + (",".join(v) if v else "(无)") + "\n")
        else:
            f.write("\n样例 甸：词库中未找到该字\n")
        f.write(f"\n主码撞码待人工查证清单（{len(collide_chars)} 字，S3 用 Androws『笔顺笔画大全』GUI 查证）:\n")
        code_of = {cc: mm for cc, mm, _vv in per_char}
        for ch in collide_chars:
            f.write(f"{ch}\t{code_of[ch]}（{main_counter[code_of[ch]]}字同码）\n")
        f.write("\n注意: V4 为保守实现（追加位仅 1-5、少一笔仅去末位），不覆盖 7/8，"
                "可能不完美，请抽检；主码撞码组见上，需人工定夺取舍。\n")

    print(f"[fuzzy] total_chars={total_chars} changed={changed} "
          f"variants={variants_total} main_coll={len(main_coll)} all_coll={len(all_coll)}")
    if sample:
        ch, m, v = sample
        print(f"[fuzzy] 样例 {ch} 主码={m} 变体={','.join(v) if v else '(无)'}")
    print(f"[fuzzy] review -> data/{os.path.basename(REVIEW_REL)}")
    print(f"[fuzzy] 主码撞码待查证字数={len(collide_chars)}（清单见审查文件）")


if __name__ == "__main__":
    root = sys.argv[1] if len(sys.argv) > 1 else os.getcwd()
    main(root)
