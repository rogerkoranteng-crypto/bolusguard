# Replay data

`data/replay/*.csv` are derived from the **ShanghaiT1DM** dataset:

> Zhao Q, Zhu J, Wang C, Rao W. *diabetes_datasets.zip*. figshare (2022), version 5.
> https://doi.org/10.6084/m9.figshare.21600933.v5 . Licence: **CC BY 4.0**.
> Paper: Zhao Q et al. "Chinese diabetes datasets for data-driven machine learning." *Scientific Data* 10, 35 (2023).
> https://doi.org/10.1038/s41597-023-01940-7 (PMC9849330)

What it is: adults with type 1 diabetes in two Shanghai hospitals (2019-2021), wearing a FreeStyle Libre H
sensor (reading every 15 minutes) and, for most recordings, an insulin pump (CSII) delivering Novolin R
(regular human insulin). Each recording lists CGM readings, the boluses given and the basal rate changes,
including the times delivery was "temporarily suspended".

What we changed (`tools/convert_shanghai.py`):
- kept only the 11 T1DM recordings with pump entries (217 boluses, 12 suspend events, 9,309 CGM samples);
- times became minutes from the first sample; CGM rounded to whole mg/dL;
- insulin converted to integer centi-units (0.01 U) so the C++ replay never parses a decimal string;
- dropped food text, ketones, capillary glucose and non-pump medication.

Things to know when reading results:
- The Libre H floor is 39.6 mg/dL (shown as 40). Many recordings sit at the floor for hours; the paper notes
  capillary readings were usually higher than CGM, so some "LO" periods may be sensor under-reading.
- These are ward recordings; boluses were given by staff, not by an automated controller.
- No carbohydrate grams are recorded, so meal boluses replay as manual boluses.

The raw zip (sha256 `59b5f5c4053a32bb6b7827844a0191597dc82228fe88ce332a189fdfc659c4cb`) is fetched to
`data/raw/` (git-ignored) by `tools/fetch_data.sh`.

Why not OhioT1DM: it needs a signed data use agreement and may not be redistributed.
