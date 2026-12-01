#!/bin/sh
# FFmpeg's CUDA filters (--enable-cuda-llvm) are compiled by clang to PTX, which the NVIDIA driver
# compiles for the GPU the first time a process loads a filter. For scale_cuda that took about 9 s
# on an A16, with no picture and a backlog when a stream started (1.5.3). FFmpeg calls this script
# as its "nvcc": it runs clang exactly as asked, then assembles the PTX for the GPU generations
# below with ptxas and packs those binaries plus the PTX into a fatbin, written where the PTX was.
# The driver then loads the binary for its GPU at once and compiles the PTX only on a GPU that is
# not listed. cuModuleLoadData(), which FFmpeg uses, takes a fatbin as well as PTX.
# 75 Turing (T4), 80 A100, 86 Ampere (A2, A10, A16, A40), 89 Ada (L4, L40), 90 Hopper, 120 Blackwell.
set -eu
clang "$@"
out=""
prev=""
for arg in "$@"; do
    [ "$prev" = "-o" ] && out="$arg"
    prev="$arg"
done
[ -n "$out" ] && [ -s "$out" ] || exit 0
cuda=/usr/local/cuda/bin
ptx="$out.src.ptx"
mv "$out" "$ptx"
set --
for sm in 75 80 86 89 90 120; do
    "$cuda/ptxas" -arch="sm_$sm" -o "$out.sm_$sm.cubin" "$ptx"
    set -- "$@" "--image3=kind=elf,sm=$sm,file=$out.sm_$sm.cubin"
done
# The PTX targets sm_75 (--cuda-gpu-arch in the Dockerfile).
"$cuda/fatbinary" -64 --create="$out" "$@" "--image3=kind=ptx,sm=75,file=$ptx"
rm -f "$ptx" "$out".sm_*.cubin
