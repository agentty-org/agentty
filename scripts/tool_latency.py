#!/usr/bin/env python3
"""Time agentty's native tools through `agentty mcp-serve` (the real path:
dispatcher, sandbox, gate). Usage: tool_latency.py [AGENTTY_BIN] [N] [--assert]

--assert fails (exit 1) when a tool's median blows its ceiling. Ceilings are
~5-10x today's numbers on a 12-core box: they catch an algorithm or a cache
going missing (an O(n*m) diff, a per-spawn walk or fork coming back), not
runner jitter. Tighten them when a tool gets faster for good."""
import json, subprocess, sys, time, statistics, os

ASSERT = "--assert" in sys.argv
argv = [a for a in sys.argv[1:] if a != "--assert"]
BIN = argv[0] if len(argv) > 0 else "./build/agentty"
N = int(argv[1]) if len(argv) > 1 else 30
ROOT = os.getcwd()
# p50 ceilings in ms (today, release, 12 cores: shell 12, edit 0.4, grep 20).
CEILING = {
    "shell: true": 120, "shell: ls": 120, "shell: git status": 250,
    "read: 250-line window": 10, "read: whole small file": 10,
    "grep: literal, tree": 200, "grep: regex, glob": 200, "glob: *.hpp": 40,
    "list_dir": 10, "outline": 40, "edit: 1 line, 2k-line file": 10,
    "write: small": 10,
}
failed = []

p = subprocess.Popen([BIN, "mcp-serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                     stderr=subprocess.DEVNULL, text=True, bufsize=1)
nid = 0
def rpc(method, params=None):
    global nid
    nid += 1
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": nid, "method": method,
                              "params": params or {}}) + "\n")
    p.stdin.flush()
    while True:
        line = p.stdout.readline()
        if not line:
            raise SystemExit("server exited")
        m = json.loads(line)
        if m.get("id") == nid:
            return m

rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                   "clientInfo": {"name": "bench", "version": "0"}})
p.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
p.stdin.flush()
tools = {t["name"] for t in rpc("tools/list")["result"]["tools"]}

big = "src/tool/util/sandbox.cpp"
cases = [
    ("shell: true", "shell", {"command": "true"}),
    ("shell: ls", "shell", {"command": "ls"}),
    ("shell: git status", "shell", {"command": "git status --short"}),
    ("read: 250-line window", "read", {"path": big, "offset": 400}),
    ("read: whole small file", "read", {"path": "scripts/build.sh"}),
    ("grep: literal, tree", "grep", {"pattern": "box_env_keeps"}),
    ("grep: regex, glob", "grep", {"pattern": "env_allowed\\(", "glob": "*.cpp"}),
    ("glob: *.hpp", "glob", {"pattern": "*.hpp"}),
    ("list_dir", "list_dir", {"path": "src"}),
    ("outline", "outline", {"path": big}),
    ("edit: 1 line, 2k-line file", "edit", {}),
    ("write: small", "write", {"file_path": os.path.join(ROOT, ".agentty_bench_w.txt"), "content": "x\n" * 50}),
]
EDIT = os.path.join(ROOT, ".agentty_bench_edit.txt")
open(EDIT, "w").write("".join(f"line {i} of a typical source file\n" for i in range(2000)))

# A fresh checkout (CI's) leaves every index entry "racily clean": its mtime is
# not older than the index, so every `git status` re-hashes the file, and plain
# status never writes the result back. On the nightly runner that made `git
# status --short` cost ~260 ms on EVERY call -- git's state, not agentty's.
# Refresh the indexes once (submodules too: status visits each) so the case
# times the tool on a working copy like a user's.
for cmd in (["git", "update-index", "-q", "--refresh"],
            ["git", "submodule", "foreach", "--quiet", "--recursive",
             "git update-index -q --refresh || true"]):
    subprocess.run(cmd, cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

print(f"{'case':26s} {'p50 ms':>8s} {'p90 ms':>8s} {'min':>7s}")
for label, tool, args in cases:
    if tool not in tools:
        print(f"{label:26s}  (tool not served)"); continue
    ts = []
    for i in range(N):
        if tool == "edit":   # alternate so each call is a real change
            a, b = ("line 1000 of a", "LINE 1000 of a") if i % 2 == 0 else ("LINE 1000 of a", "line 1000 of a")
            args = {"path": EDIT, "edits": [{"old_text": a, "new_text": b}]}
        t = time.perf_counter()
        r = rpc("tools/call", {"name": tool, "arguments": args})
        ts.append((time.perf_counter() - t) * 1000)
        if i == 0 and (r.get("error") or r.get("result", {}).get("isError")):
            print(f"  {label}: ERROR {json.dumps(r)[:200]}")
    ts.sort()
    p50 = statistics.median(ts)
    print(f"{label:26s} {p50:8.1f} {ts[int(.9*len(ts))-1]:8.1f} {ts[0]:7.1f}")
    if ASSERT and label in CEILING and p50 > CEILING[label]:
        failed.append(f"{label}: p50 {p50:.1f} ms > ceiling {CEILING[label]} ms")
p.terminate()
for f in (EDIT, os.path.join(ROOT, ".agentty_bench_w.txt")):
    try: os.remove(f)
    except OSError: pass
if failed:
    print("\nLATENCY REGRESSION:\n  " + "\n  ".join(failed))
    sys.exit(1)
