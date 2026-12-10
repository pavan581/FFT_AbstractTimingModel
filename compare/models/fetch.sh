#!/usr/bin/env bash
# Download the models I compare against, each at a fixed commit so the
# results can be reproduced. Run on the host (needs git), from anywhere.
set -euo pipefail
cd "$(dirname "$0")"

# Local git repo of the R2DIF model (pipelined radix-2 DIF, not on GitHub)
R2DIF_REPO=${R2DIF_REPO:-$HOME/FFT_SystemC}

fetch() {  # <folder> <git url or path> <commit>
    if [ ! -d "$1" ]; then
        git clone -q "$2" "$1"
    fi
    git -C "$1" checkout -q "$3"
    echo "$1 @ $3"
}

fetch r2dif                "$R2DIF_REPO"                                              5b04e20
fetch dblclockfft          https://github.com/ZipCPU/dblclockfft                       3378b77
fetch r22sdf               https://github.com/nanamake/r22sdf                          f7dca6e
fetch fft-accelerator-fpga https://github.com/Amr-Khaled-Amein/fft-accelerator-fpga    85cdf55
