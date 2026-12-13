#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
recode_chn.py — D-20261213-04 规则B：辶/廴 后缀重排
口径（爸爸指示）：辶（3笔：点/提/捺）与廴（2笔）作后缀组件，编码时排末位，
内部笔画排前。本表约定：辶=451（3笔），之=451，廴=51（2笔）。
4位码命中形态：
  - 451X（X=内部1笔）→ X451（内部笔画前置，辶3笔整体挪到末3位）
  - 51XX（X X=内部2笔）→ XX51（内部笔画前置，廴2笔整体挪到末2位）
候选甄别（防越规则误改）：
  - 451X：字必须真含辶部件。辶字区块(行7787-7918)内者全部命中；
    区块外命中者须人工确认含辶（目前仅 巡=4512，余27字如良/房/扁/户/扁
    的 451 前缀是笔画巧合而非辶部件，一律跳过）。
  - 51XX：字必须真含廴部件。全表 51 头约150字绝大多数是笔画巧合
    （壁/居/展/异 等），仅 廷(5137)、建(5151) 可确认 51 前缀=廴部件；
    异(5167) 的 51 无法确认为廴（巳部笔画可能混入），不命中，待爸爸定夺。
用法：
  python recode_chn.py            # dryrun，输出 recode_chn_dryrun.txt
  python recode_chn.py --apply    # 落盘改码
"""
import sys

TSV = 'data/strokes.tsv'

# 人工确认的区块外含辶字（451前缀但不在辶字区块内）
EXTRA_CHU = {'巡'}

# 人工确认可 51 前缀=廴 部件的字
YIN_SET = {'廷', '建'}

def main():
    apply = '--apply' in sys.argv
    lines = open(TSV, encoding='utf-8').read().split('\n')
    # 辶字区块：从「辶 451」行到「邏」行（含），行号定位
    lo = hi = None
    for i, l in enumerate(lines, 1):
        if '\t' in l:
            c = l.split('\t', 1)[0]
            if c == '辶' and lo is None:
                lo = i
            if c == '邏':
                hi = i
    if lo is None or hi is None:
        raise SystemExit('未定位辶区块(辶/邏行缺失)，停！')
    zone = set(l.split('\t', 1)[0] for l in lines[lo - 1:hi] if '\t' in l)
    hits = []
    for i, l in enumerate(lines, 1):
        if '\t' not in l:
            continue
        c, code = l.split('\t', 1)
        new = None; why = None
        if len(code) == 4 and code.startswith('451'):
            if c in zone or c in EXTRA_CHU:
                new = code[3] + '451'
                why = '辶3笔(451)前缀→内部1笔[%s]前置+451后置' % code[3]
            else:
                why = '跳过:451前缀但无辶部件(笔画巧合)'
        elif len(code) == 4 and code.startswith('51') and c in YIN_SET:
            new = code[2:] + '51'
            why = '廴2笔(51)前缀→内部2笔[%s]前置+51后置' % code[2:4]
        if new:
            hits.append((i, c, code, new, why))
        elif why:
            pass
    out = ['# D-20261213-04 规则B：辶/廴 后缀重排 dryrun（命中 %d 字，区间 5..200 才 apply）' % len(hits),
           '# 字\t旧码\t新码\t命中依据']
    for i, c, old, new, why in hits:
        out.append('%s\t%s\t%s\t%s' % (c, old, new, why))
    open('recode_chn_dryrun.txt', 'w', encoding='utf-8', newline='\n').write('\n'.join(out) + '\n')
    print('命中 %d 字（需 5..200 才 apply）' % len(hits))
    for i, c, old, new, why in hits:
        print('%s  %s -> %s   [%s]  行%d' % (c, old, new, why, i))
    if 5 <= len(hits) <= 200 and apply:
        for i, c, old, new, why in hits:
            lines[i - 1] = c + '\t' + new
        open(TSV, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines))
        print('--apply 完成，落盘 %d 字' % len(hits))
    elif not apply:
        print('dryrun 完成，未落盘。确认样例无误后加 --apply。')
    else:
        print('命中数异常（<5 或 >200），停！出报告问爸爸，不 apply。')

if __name__ == '__main__':
    main()
