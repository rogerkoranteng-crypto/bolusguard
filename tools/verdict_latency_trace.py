#!/usr/bin/env python3
"""Supervisor-side latency from a traceprinter dump: user event 100 (command received, d0=seq)
to user event 101 (verdict, d0=seq). usage: verdict_latency_trace.py dump.txt"""
import re, sys
txt = open(sys.argv[1]).read()
cps = int(re.search(r"CYCLES_PER_SEC\s*::\s*(\d+)", txt).group(1))
t100, us = {}, []
for m in re.finditer(r"t:0x([0-9a-f]+) CPU:\d+ USREVENT\s*:EVENT:(10[01])\s*, d0:0x([0-9a-f]+)", txt):
    t, ev, seq = int(m.group(1), 16), m.group(2), m.group(3)
    if ev == "100": t100[seq] = t
    elif seq in t100: us.append((t - t100.pop(seq)) * 1e6 / cps)
us.sort()
q = lambda f: us[min(len(us) - 1, int(f * len(us)))]
print(f"pairs {len(us)}  p50 {q(.5):.1f} us  p99 {q(.99):.1f} us  p99.9 {q(.999):.1f} us  max {us[-1]:.1f} us  (CYCLES_PER_SEC {cps})")
