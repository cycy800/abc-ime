#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
probe_d20001_cand_context.py -- D-20261214-01 静态数据流探针（不注册 TIP、不碰注册表）。

目的：用源码级断言确认「鼠标点选候选」链路把「产生该批候选时的 context」
      传给 CommitByIndex，而不是让下游退回 CurrentContext() 现取焦点。

断言项：
  1. ClickCandidate 调用 CommitByIndex(idx, m_candPic)，且不再有裸 CommitByIndex(idx)。
  2. 全项目所有 CommitByIndex 调用点都传了有效 pic 实参（无 nullptr / 无省略）。
  3. m_candPic 成员存在（AddRef 持有的 ITfContext*）。
  4. 三个候选产生点（DoConvert / SyncPendingSegment / CommitByIndex 余码）都
     调 RememberCandContext(pic) 记录 context。
  5. RememberCandContext 定义里 AddRef/Release 成对（引用生命周期正确）。
  6. UninitTsf 里释放 m_candPic（Deactivate/析构必经，无泄漏）。
  7. 下游 CommitByIndex -> CommitPendingSegment -> FlushConverted -> CommitText
     -> RequestEdit 全程透传 pic，RequestEdit 仅在 pic==nullptr 才回退 CurrentContext。

用法： python tests/probe_d20001_cand_context.py
退出码 0 = 全部通过；1 = 有断言失败。
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CPP = os.path.join(ROOT, "src", "abc_tip.cpp")
HDR = os.path.join(ROOT, "src", "abc_tip.h")

with open(CPP, encoding="utf-8") as f:
    cpp = f.read()
with open(HDR, encoding="utf-8") as f:
    hdr = f.read()

results = []


def check(name, cond, detail=""):
    results.append((name, bool(cond), detail))


def func_body(src, signature):
    """提取函数体（按大括号配平），返回 None 表示未找到。"""
    m = re.search(re.escape(signature) + r"\s*\{", src)
    if not m:
        return None
    start = m.end() - 1
    depth = 0
    for i in range(start, len(src)):
        if src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
            if depth == 0:
                return src[start:i + 1]
    return None


# ---- 1. ClickCandidate 传 m_candPic ----
body = func_body(cpp, "void CTextService::ClickCandidate(int index)")
check("1a ClickCandidate 函数体可定位", body is not None)
if body:
    check("1b ClickCandidate 传 m_candPic",
          "CommitByIndex(idx, m_candPic)" in body,
          "期望 CommitByIndex(idx, m_candPic)")
    check("1c 无裸 CommitByIndex(idx) 调用",
          re.search(r"CommitByIndex\s*\(\s*idx\s*\)\s*;", body) is None,
          "不得存在不带 pic 的选字调用")

# ---- 2. 所有 CommitByIndex 调用点都带 pic ----
# 去掉函数定义与头文件声明后再看调用点
cpp_nodef = cpp.replace(
    "void CTextService::CommitByIndex(int index, ITfContext* pic, bool rememberCustom, int pick)", "")
calls = re.findall(r"CommitByIndex\s*\(([^;\n]*)\)\s*;", cpp_nodef)
bad_calls = []
for args in calls:
    a = args.strip()
    # 合法：实参里必须出现 pic / m_candPic（第 2 个实参），不能是 nullptr，
    # 也不能省略（裸 idx / 纯数字）。注意 "0, pic" 这类首参为索引的调用合法。
    has_pic = re.search(r"\bpic\b|m_candPic", a) is not None
    has_null = re.search(r"\bnullptr\b", a) is not None
    if not has_pic or has_null:
        bad_calls.append(a)
check("2 所有 CommitByIndex 调用均传有效 pic",
      not bad_calls,
      "可疑调用实参=%r" % bad_calls if bad_calls else "共 %d 处调用，均带 pic" % len(calls))

# ---- 3. m_candPic 成员声明 ----
check("3 m_candPic 成员声明存在",
      re.search(r"ITfContext\s*\*\s*m_candPic\s*=", hdr) is not None)

# ---- 4. 三个候选产生点都记录 context ----
check("4a DoConvert 记录候选 context",
      "RememberCandContext(pic)" in (func_body(cpp, "void CTextService::DoConvert(ITfContext* pic)") or ""))
check("4b SyncPendingSegment 记录候选 context",
      "RememberCandContext(pic)" in (func_body(cpp, "void CTextService::SyncPendingSegment(ITfContext* pic)") or ""))
cb = func_body(cpp, "void CTextService::CommitByIndex(int index, ITfContext* pic, bool rememberCustom, int pick)") or ""
check("4c CommitByIndex 余码分支记录候选 context",
      "RememberCandContext(pic)" in cb)

# ---- 5. RememberCandContext AddRef/Release 成对 ----
rbody = func_body(cpp, "void CTextService::RememberCandContext(ITfContext* pic)") or ""
check("5a RememberCandContext 含 AddRef", "AddRef()" in rbody)
check("5b RememberCandContext 含 Release", "Release()" in rbody)

# ---- 6. UninitTsf 释放 m_candPic ----
ubody = func_body(cpp, "void CTextService::UninitTsf()") or ""
check("6 UninitTsf 释放 m_candPic",
      "m_candPic->Release()" in ubody)

# ---- 7. 下游透传 pic ----
req = (func_body(cpp, "bool CTextService::RequestEdit(EditOp op, const std::wstring& text, ITfContext* picCtx,\n                               bool forceAsync)") or "")
check("7a RequestEdit 仅在 pic==nullptr 回退 CurrentContext",
      "if (pic == nullptr) pic = CurrentContext();" in req)
check("7b CommitByIndex 透传 pic 给 CommitPendingSegment",
      "CommitPendingSegment(index, pic" in cb)
cps = func_body(cpp, "void CTextService::CommitPendingSegment(int index, ITfContext* pic, bool rememberCustom)") or ""
check("7c CommitPendingSegment 透传 pic 给 FlushConverted",
      "FlushConverted(pic)" in cps)
fc = func_body(cpp, "bool CTextService::FlushConverted(ITfContext* pic)") or ""
check("7d FlushConverted 透传 pic 给 CommitText",
      "CommitText(text, pic)" in fc)

# ---- 输出 ----
passed = sum(1 for _, ok, _ in results if ok)
failed = len(results) - passed
for name, ok, detail in results:
    tag = "PASS" if ok else "FAIL"
    print("[%s] %s%s" % (tag, name, (" -- " + detail) if detail else ""))
print("=" * 60)
print("RESULT: %d/%d passed, %d failed" % (passed, len(results), failed))
sys.exit(1 if failed else 0)
