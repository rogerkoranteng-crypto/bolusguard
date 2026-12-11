#!/usr/bin/env python3
"""Write one clinician profile per replay recording (data/profiles/<rec>.prof).

Patient factors come from the recording's own total daily dose (TDD), using the rules in
PMC5793337 (Nutrients 2018): ISF = 1500 / TDD for regular insulin,
ICR = 500 / TDD. Hard limits are fixed, set before looking at any veto result, and are the same
for every patient: 10 U max bolus, 2 U/h max basal, 15 U max bolus insulin on board,
15 U of bolus insulin per hour, 24-hour total capped at 2.5 x TDD; a meal bolus without a
carb count at most 0.3 x TDD (a quarter of that at 80 mg/dL, rising to the full cap at 150).
TDD counts only days with pump boluses.
Standard library only.
"""
import sys, pathlib

def tdd(path):
    rows = []
    for line in open(path):
        if line.startswith("#") or line.startswith("minute"):
            continue
        m, g, b, r, s = (int(x) for x in line.strip().split(","))
        rows.append((m, b, r, s))
    rate, susp, last_m, basal, bolus = 0, False, rows[0][0], 0.0, 0.0
    for m, b, r, s in rows:
        basal += (0 if susp else rate) * (m - last_m) / 60.0  # cU
        last_m = m
        if s:
            susp = True
        if r >= 0:
            rate, susp = r, False
        bolus += b
    days = (rows[-1][0] - rows[0][0]) / 1440.0
    # Basal per recorded day; boluses per day that has any pump bolus (some recordings have days
    # without pump bolus entries, which would make the daily dose look small).
    bolus_days = len({m // 1440 for m, b, r, s in rows if b > 0}) or 1
    return (basal / days + bolus / min(days, bolus_days)) / 100.0  # U/day

def main(replay_dir, out_dir):
    out = pathlib.Path(out_dir); out.mkdir(parents=True, exist_ok=True)
    for p in sorted(pathlib.Path(replay_dir).glob("*.csv")):
        t = tdd(p)
        isf = round(1500 / t)
        icr = round(500 / t)
        cap24 = int(round(t * 2.5 * 100))
        # A meal bolus without a carb count may be at most 30% of the daily dose (the largest ward
        # pre-meal boluses in this data reach about that), rounded down to 0.5 U.
        meal_cap = max(100, int(t * 0.3 * 2) * 50)
        (out / (p.stem + ".prof")).write_text(
            f"# {p.stem}: total daily dose {t:.1f} U/day measured from the recording\n"
            f"isf_mgdl_per_u = {isf}      # 1500 / TDD (regular insulin)\n"
            f"icr_g_per_u = {icr}         # 500 / TDD\n"
            f"target_mgdl = 110\n"
            f"max_bolus_cu = 1000\n"
            f"max_basal_cuh = 200\n"
            f"max_iob_cu = 1500\n"
            f"max_bolus_1h_cu = 1500\n"
            f"max_total_24h_cu = {cap24}\n"
            f"max_uncounted_meal_cu = {meal_cap}   # 0.3 x TDD, for meals without a carb count\n"
            f"dia_min = 360               # regular human insulin\n"
            f"peak_min = 150\n")
        print(p.stem, f"TDD {t:.1f}", "ISF", isf, "ICR", icr)

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
