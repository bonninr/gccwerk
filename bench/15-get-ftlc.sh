#!/bin/bash
# Downloads a release of FTLC for 16-compare.py and checks its sum. Usage: 15-get-ftlc.sh [version]
v=${1:-0.5.3}; W=${W:-/root/gccplus}; mkdir -p $W/ftlc-$v; cd $W/ftlc-$v || exit 1
b=https://github.com/rysana-os/ftlc/releases/download/$v
curl -fsSL -O $b/ftlc-x64-linux && curl -fsSL -O $b/checksums.txt && grep ' ftlc-x64-linux$' checksums.txt | sha256sum -c - && chmod +x ftlc-x64-linux && ln -sfn $W/ftlc-$v/ftlc-x64-linux $W/ftlc && $W/ftlc --version
