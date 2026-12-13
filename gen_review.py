#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_review.py — 由备份(.bak)与改后 strokes.tsv 生成完整改动清单
供东瑶抽检：字 / 改前码 / 改后码 / 规则来源。
用法：python gen_review.py <project_root>
"""
import os
import sys
import importlib.util

# 复用 recode_strokes.recode 判定每个字命中的规则
def load_recode(root):
    spec = importlib.util.spec_from_file_location(
        "rs", os.path.join(root, "recode_strokes.py"))
    rs = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(rs)
    return rs


def read_map(path):
    d = {}
    with open(path, encoding="utf-8") as f:
        for ln in f:
            ln = ln.rstrip("\n")
            if not ln.strip():
                continue
            parts = ln.split("\t")
            if len(parts) >= 2 and parts[1].isdigit():
                d[parts[0]] = parts[1]
    return d


def main(root):
    rs = load_recode(root)
    bak = os.path.join(root, "data", "strokes.tsv.bak-D20261213-03")
    cur = os.path.join(root, "data", "strokes.tsv")
    old = read_map(bak)
    new = read_map(cur)

    # 逐字判定规则（基于"改前码"跑 recode，得到命中标签）
    changed = []
    for ch, oc in old.items():
        nc = new.get(ch)
        if nc is None or nc == oc:
            continue
        _, tags = rs.recode(oc)
        # 归并主规则标签（按优先级 宀44 / 杀7 / 士7 / 口8 / 截断4）
        prio = []
        if any(t.startswith("R4") for t in tags):
            prio.append("R4宀44")
        if any(t == "R3杀->7" for t in tags):
            prio.append("R3杀头7")
        if any(t.startswith("R3士") for t in tags):
            prio.append("R3士头7(原已7)")
        if any(t.startswith("R2") for t in tags):
            prio.append("R2口8(原已8)")
        if any(t.startswith("R1") for t in tags):
            prio.append("R1截断4位")
        # 若 recode(oc) 已 != oc，说明该字确被改
        changed.append((ch, oc, nc, "+".join(prio) if prio else "R1截断4位"))

    # 统计
    from collections import Counter
    stat = Counter()
    for ch, oc, nc, rule in changed:
        for p in rule.split("+"):
            stat[p] += 1

    out = os.path.join(root, "recode_review_D-20261213-03.txt")
    with open(out, "w", encoding="utf-8") as f:
        f.write("# D-20261213-03 改码清单（供东瑶抽检：字 / 改前码 / 改后码 / 规则来源）\n")
        f.write(f"# 总改动 {len(changed)} 行 / 词库共 {len(old)} 字\n")
        f.write("# 规则命中统计：" + "  ".join(f"{k}={v}" for k, v in stat.most_common()) + "\n\n")
        f.write("字\t改前码\t改后码\t规则来源\n")
        for ch, oc, nc, rule in sorted(changed, key=lambda x: (x[0])):
            f.write(f"{ch}\t{oc}\t{nc}\t{rule}\n")
        # 尾部名单：非8疑似含口 18 字（verdict_D-20261213-03 声称的「recode_review
        # 尾部名单」——nit 修复：此前文件尾部实际无此名单，此处补齐）。
        # 口径与 recode_strokes.py 二遍一致：KOU_SUSPECT ∩ 词库、按现状码值判非 8 头。
        cur8 = {c: v for c, v in new.items()}
        tail = [c for c in sorted(rs.KOU_SUSPECT)
                if c in cur8 and not cur8[c].startswith("8")]
        f.write("\n# 尾部名单：非 8 头疑似含口待审（recode_strokes.KOU_SUSPECT ∩ 词库，按现状码值）\n")
        f.write("# 字\t现码\n")
        for c in tail:
            f.write(f"{c}\t{cur8[c]}\n")

    print(f"[review] changed={len(changed)} tail_list={len(tail)} -> {out}")
    for k, v in stat.most_common():
        print(f"   {k}={v}")
    # 抽样打印 20 条样例
    print("=== 样例 20 条 ===")
    for ch, oc, nc, rule in changed[:20]:
        print(f"   {ch}\t{oc}\t->\t{nc}\t[{rule}]")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else os.getcwd())
