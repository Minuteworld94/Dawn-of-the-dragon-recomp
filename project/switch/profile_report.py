"""Turns the Switch build's logs/profile.txt (game-thread samples, WORK_LOG 167 tests 9-10) into
function names: where the game's main thread was (self), what it was inside (inclusive, test 10),
the most common whole call stacks (test 10), and who called (lr, test 9 files).

  TOOLS\\python\\python.exe -I project\\switch\\profile_report.py <profile.txt> [elf] [report.txt]

elf defaults to project\\switch\\game\\out\\spyronx - it must be the build that made the profile
(the check line in profile.txt is compared with it; keep a copy per test, e.g. spyronx_test10.elf).
"""
import bisect
import collections
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
NM = os.path.join(ROOT, "TOOLS", "devkitpro", "devkitA64", "bin", "aarch64-none-elf-nm.exe")


def load_symbols(elf):
    out = subprocess.run([NM, "-n", "-C", "--defined-only", elf], capture_output=True, text=True,
                         errors="replace", check=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        parts = line.split(" ", 2)
        if len(parts) < 3 or parts[1] not in "TtWw":
            continue
        addrs.append(int(parts[0], 16))
        names.append(parts[2])
    return addrs, names


def load_profile(path):
    header, sections, cur = [], collections.defaultdict(list), None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if line.startswith("[") and "]" in line:
                cur = line[1:line.index("]")]
                continue
            if not line:
                continue
            if not cur:
                header.append(line)
            elif cur == "stacks":
                w = line.split()
                sections[cur].append((int(w[0]), [int(x, 16) for x in w[1:]]))
            else:
                a, c = line.split()
                sections[cur].append((int(a, 16), int(c)))
    return header, sections


def kind(name):
    if name.startswith("sub_") or name.startswith("__imp__") or name.startswith("rex_"):
        return "game code (recompiled)"
    if name.startswith("svc") or "Wait" in name or "Mutex" in name or "CondVar" in name or "Sleep" in name:
        return "waiting / system calls"
    if "plume" in name or "Plume" in name or name.startswith("dk"):
        return "renderer (plume / deko3d)"
    if name.startswith("mem") or name.startswith("str"):
        return "memcpy / memset / string"
    return "other host code (SDK, hooks, kernel stubs)"


def short(n, width=150):
    return n if len(n) <= width else n[:width] + "..."


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    prof = sys.argv[1]
    elf = sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "game", "out", "spyronx")
    report = sys.argv[3] if len(sys.argv) > 3 else os.path.splitext(prof)[0] + "_report.txt"
    addrs, names = load_symbols(elf)
    header, sec = load_profile(prof)

    lines = list(header)
    delta = 0
    total = 0
    for h in header:
        if h.startswith("samples:"):  # "samples: A at 1020 MHz, B at 1785 MHz, C failed"
            w = h.replace(",", "").split()
            total = int(w[1]) + int(w[5])
        if h.startswith("check:"):
            # The check address (WriteProfile in memory) minus nm's address = where the program was
            # loaded (must be page aligned). Test 9 subtracted libnx's __start__, which is 0.
            want = int(h.split()[-1], 16)
            got = [a for a, n in zip(addrs, names) if n.startswith("spyro::switch_stats::WriteProfile")]
            if got and (want - got[0]) % 0x1000 == 0:
                delta = want - got[0]
                lines.append("check against %s: OK (program loaded at 0x%x)" % (os.path.basename(elf), delta))
            else:
                lines.append("check against %s: MISMATCH (wrong ELF? nm says %s)" %
                             (os.path.basename(elf), [hex(g) for g in got]))

    def name_of(a):
        i = bisect.bisect_right(addrs, a - delta) - 1
        return names[i] if i >= 0 else "?"

    pcs = sec.get("pc", [])
    listed = sum(c for _, c in pcs)
    total = total or listed or 1
    lines.append("pc addresses listed cover %.1f%% of the samples" % (100.0 * listed / total))

    funcs, kinds = collections.Counter(), collections.Counter()
    for a, c in pcs:
        n = name_of(a)
        funcs[n] += c
        kinds[kind(n)] += c
    lines += ["", "== by kind, where the thread was (%d samples) ==" % total]
    for k, c in kinds.most_common():
        lines.append("%6.1f%%  %s" % (100.0 * c / total, k))
    lines += ["", "== self: functions the thread was in (top 150) =="]
    for n, c in funcs.most_common(150):
        lines.append("%6.2f%%  %7d  %s" % (100.0 * c / total, c, short(n)))

    if "inclusive" in sec:
        incl = collections.Counter()
        for a, c in sec["inclusive"]:
            incl[name_of(a)] += c
        lines += ["", "== inclusive: functions on the stack, with everything they called (top 200) ==",
                  "   (a function called from two places in one stack counts twice - rare)"]
        for n, c in incl.most_common(200):
            lines.append("%6.2f%%  %7d  %s" % (100.0 * c / total, c, short(n)))

    if "stacks" in sec:
        lines += ["", "== most common whole stacks (innermost first, repeats folded; top 120) =="]
        for count, frames in sec["stacks"][:120]:
            chain = []
            for a in frames:
                n = name_of(a)
                if not chain or chain[-1] != n:
                    chain.append(n)
            lines.append("%6.2f%%  %d" % (100.0 * count / total, count))
            for n in chain[:14]:
                lines.append("           " + short(n, 120))
        # Who waits on a lock: every stack whose innermost function is a lock / wait call.
        waits = collections.Counter()
        for count, frames in sec["stacks"]:
            chain = []
            for a in frames:
                n = name_of(a)
                if not chain or chain[-1] != n:
                    chain.append(n)
            if chain and chain[0].startswith("svc"):
                # The first caller that isn't a libnx / libc lock helper.
                who = next((n for n in chain[1:] if not (n.startswith("mutex") or n.startswith("svc") or
                                                          n.startswith("__") or n.startswith("pthread") or
                                                          n.startswith("rmutex") or n.startswith("condvar"))),
                           "?")
                waits["%s  <-  %s" % (chain[0], who)] += count
        lines += ["", "== waiting in the kernel: call -> first real caller (listed stacks only) =="]
        for k, c in waits.most_common(40):
            lines.append("%6.2f%%  %7d  %s" % (100.0 * c / total, c, short(k, 160)))

    if "lr" in sec:  # test 9 files
        callers = collections.Counter()
        for a, c in sec["lr"]:
            callers[name_of(a)] += c
        lines += ["", "== callers (lr: the function the thread returns to; top 80) =="]
        for n, c in callers.most_common(80):
            lines.append("%6.2f%%  %7d  %s" % (100.0 * c / total, c, short(n)))

    with open(report, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines[:40]))
    print("... full report: " + report)
    return 0


if __name__ == "__main__":
    sys.exit(main())
