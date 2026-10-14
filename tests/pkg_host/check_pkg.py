"""Compare the C PKG packaging against python-dashio's make_packages().

usage: check_pkg.py <harness> <python-dashio/dashio/package.py>
"""
import importlib.util, json, subprocess, sys

spec = importlib.util.spec_from_file_location("package", sys.argv[2])
package = importlib.util.module_from_spec(spec); spec.loader.exec_module(package)
HARNESS = sys.argv[1]
DEV = "DEV123456789"

def run(msgs):
    out = subprocess.run([HARNESS, DEV], input="".join(msgs).encode(), capture_output=True, check=True)
    return out.stdout.decode()

def strip(m):
    return m.split("\t", 2)[2].rstrip("\n")

ok = True
def check(name, cond):
    global ok
    print(("PASS " if cond else "FAIL ") + name)
    ok &= cond

# 1. A few controls: one package, byte for byte the same as python-dashio
msgs = [
    f"\t{DEV}\tDIAL\tD01\t12.5\n",
    f"\t{DEV}\tTEXT\tT01\tHe said \"hi\" \\ back\\slash\t0\n",
    f"\t{DEV}\tSLCTR\tS01\t1\tOne\tTwo\tThree\n",
    f"\t{DEV}\tTEXT\tT02\tCafé °C ✓\t0\n",
    f"\t{DEV}\tBTTN\tB01\ton\tbulb\tLight\n",
]
check("single package matches make_packages()", run(msgs) == package.make_packages(DEV, "".join(msgs)))

# 2. Many controls: valid JSON, each within 1024 bytes, every message once and in order
many = [f"\t{DEV}\tTEXT\tT{i:02}\tLine {i} with \"quotes\" and a tab\there\t0\n" for i in range(80)]
out = run(many)
items, sizes, parsed = [], [], True
for line in out.splitlines(keepends=True):
    sizes.append(len(line.encode()))
    head = f"\t{DEV}\tPKG\tJAOS\t"
    if not line.startswith(head) or not line.endswith("\n"):
        parsed = False; continue
    items += json.loads(line[len(head):-1])
check(f"many controls -> {len(sizes)} packages, all valid PKG JSON", parsed)
check(f"largest package {max(sizes)} bytes <= 1024", max(sizes) <= 1024)
check("all 80 states present, in order", items == [strip(m) for m in many])

# 3. A state too long for any package is sent as it is, between packages
big = f"\t{DEV}\tTEXT\tBIG\t" + "x" * 1100 + "\t0\n"
out = run([msgs[0], big, msgs[1]])
lines = out.splitlines(keepends=True)
check("oversize state sent plain", big in lines)
pk = [l for l in lines if "\tPKG\t" in l]
got = [i for l in pk for i in json.loads(l.split("\t", 4)[4])]
check("other states still packaged", got == [strip(msgs[0]), strip(msgs[1])])
sys.exit(0 if ok else 1)
