#!/usr/bin/env python3
"""Convert the ShanghaiT1DM pump recordings into bolusguard replay files.

Source: Zhao Q, Zhu J, Wang C, Rao W. diabetes_datasets.zip (figshare, CC BY 4.0),
https://doi.org/10.6084/m9.figshare.21600933.v5 ; paper: Sci Data 2023;10:35,
https://doi.org/10.1038/s41597-023-01940-7

Only recordings with CSII (pump) bolus or basal entries are converted. Output, one file per
recording, data/replay/<recording>.csv with columns:

  minute      minutes since the first CGM sample of the recording
  cgm_mgdl    FreeStyle Libre H reading, mg/dL (15-min interval; device floor 39.6 = "LO")
  bolus_cu    recorded CSII bolus in centi-units (0.01 U); 0 when none
  basal_cuh   recorded basal rate change in centi-units/hour; -1 when no change at this row
  suspend     1 if the record says "temporarily suspend insulin delivery", else 0

Integers only, so the C++ replay never parses a decimal string (the bug class we guard against).
Needs pandas, xlrd, openpyxl. Run:  python3 tools/convert_shanghai.py <unzipped dir> data/replay
"""
import sys, pathlib, math
import pandas as pd

SUSPEND = "temporarily suspend insulin delivery"

def cu(v):
    return int(round(float(v) * 100))

def main(src, dst):
    src = pathlib.Path(src) / "Shanghai_T1DM"
    dst = pathlib.Path(dst); dst.mkdir(parents=True, exist_ok=True)
    index = []
    for f in sorted(src.iterdir()):
        if f.suffix not in (".xls", ".xlsx"):
            continue
        df = pd.read_excel(f)
        bcol = [c for c in df.columns if str(c).startswith("CSII - bolus")][0]
        rcol = [c for c in df.columns if str(c).startswith("CSII - basal")][0]
        if df[bcol].notna().sum() == 0 and df[rcol].notna().sum() == 0:
            continue
        t0 = df["Date"].iloc[0]
        rows = []
        nb = ns = 0
        for _, r in df.iterrows():
            minute = int(round((r["Date"] - t0).total_seconds() / 60))
            g = r["CGM (mg / dl)"]
            if pd.isna(g):
                continue
            bolus, basal, susp = 0, -1, 0
            for col in (bcol, rcol):
                v = r[col]
                if pd.isna(v):
                    continue
                if isinstance(v, str) and v.strip() == SUSPEND:
                    susp = 1
                    continue
                if col == bcol:
                    bolus = cu(v)
                    nb += bolus > 0
                else:
                    basal = cu(v)
            ns += susp
            rows.append(f"{minute},{int(round(float(g)))},{bolus},{basal},{susp}")
        name = f.stem
        (dst / f"{name}.csv").write_text(
            "# ShanghaiT1DM " + name + " (Zhao et al., figshare 10.6084/m9.figshare.21600933.v5, CC BY 4.0)\n"
            "minute,cgm_mgdl,bolus_cu,basal_cuh,suspend\n" + "\n".join(rows) + "\n")
        index.append((name, len(rows), nb, ns, rows[-1].split(",")[0]))
    with open(dst / "INDEX.txt", "w") as fp:
        fp.write("recording samples boluses suspends last_minute\n")
        for i in index:
            fp.write(" ".join(map(str, i)) + "\n")
    for i in index:
        print(*i)

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
