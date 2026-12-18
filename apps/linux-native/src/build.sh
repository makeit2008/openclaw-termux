#!/bin/sh
# 在设备上用已构建好的 BUI 静态库编译原生壳。
set -e
BUI="${BUI:-$HOME/BUI}"
OUT="${OUT:-$HOME/openclaw-native}"

cc -O2 -std=gnu11 -fPIE -ffunction-sections -fdata-sections \
   -Wall -Wno-unused-parameter -Wno-missing-field-initializers \
   -I"$BUI/kit/include" -I"$BUI/gpu/include" -I"$BUI/core/include" \
   -I"$BUI/types/dna/include" -I"$BUI/core" \
   -c "$OUT/main.c" -o "$OUT/main.o"

c++ "$OUT/main.o" -o "$OUT/openclaw-native" \
    "$BUI/build/kit/libbui_kit.a" \
    "$BUI/build/gpu/libbui_gpu.a" \
    -ldl "$BUI/build/core/libbui_core.a" \
    -lpthread -lm

echo "built: $OUT/openclaw-native"
