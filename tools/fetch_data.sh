#!/bin/sh
# Fetch the ShanghaiT1DM/T2DM archive (CC BY 4.0) and rebuild data/replay.
set -eu
cd "$(dirname "$0")/.."
mkdir -p data/raw
curl -L --fail -o data/raw/diabetes_datasets.zip https://ndownloader.figshare.com/files/42966622
echo "59b5f5c4053a32bb6b7827844a0191597dc82228fe88ce332a189fdfc659c4cb  data/raw/diabetes_datasets.zip" | sha256sum -c -
rm -rf data/raw/x && mkdir -p data/raw/x
unzip -qo data/raw/diabetes_datasets.zip -x '__MACOSX/*' -d data/raw/x
python3 tools/convert_shanghai.py data/raw/x data/replay
