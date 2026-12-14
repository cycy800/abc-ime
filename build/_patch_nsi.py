import io

p = "installer_local.nsi"
with io.open(p, encoding="utf-8-sig") as f:
    lines = f.read().splitlines()

out = []
for L in lines:
    if L.startswith("OutFile"):
        out.append(
            'OutFile "D:\\WB-Portable\\workspace\\Claw\\2026-12-09-17-14-57\\abc-ime\\dist\\abc-ime-installer-v2.0.3.exe"'
        )
    else:
        out.append(L)

with io.open(p, "w", encoding="utf-8-sig") as f:
    f.write("\n".join(out) + "\n")

# verify
for L in io.open(p, encoding="utf-8-sig").read().splitlines():
    if L.startswith("OutFile"):
        print(repr(L))
