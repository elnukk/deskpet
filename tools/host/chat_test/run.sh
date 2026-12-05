#!/bin/sh
# Multi-turn chat regression test for main.cpp's generation loop (no hardware).
#
# Builds the real firmware main.cpp + llm.cpp against text-only stubs twice -
# cross-turn KV reuse off and on - and runs a scripted conversation (conv.txt:
# chat turns, /new, mode switches, a length-capped reply, a story that slides
# the window). The transcripts must be byte-identical, greedy and sampled.
#
#   tools/host/chat_test/run.sh            # greedy + 10 sampled seeds
#   tools/host/chat_test/run.sh 30         # more seeds
set -e
cd "$(dirname "$0")/../../.."
D=tools/host/chat_test
OUT=$D/build
SEEDS=${1:-10}
mkdir -p "$OUT"
cp main/main.cpp "$OUT/main_fw.cpp"
for f in model_data tok_data; do      # the exact embedded model, built once
  [ "$OUT/$f.o" -nt "main/$f.cpp" ] || clang++ -std=c++17 -O0 -c "main/$f.cpp" -o "$OUT/$f.o"
done
# Include order matters: stubs, then the simulator's shims (keyboard, timer,
# vTaskDelay), then the host shims (FreeRTOS, heap caps), then the firmware.
INC="-I $D/stub -I tools/sim -I tools/host -I main -I $OUT"
for v in 0 1; do
  clang++ -std=c++17 -O2 -w -DKV_REUSE=$v $INC $D/test.cpp main/llm.cpp \
    main/pet/events.cpp main/pet/json.cpp main/pet/pack.cpp main/pet/mood.cpp tools/host/hal_stub.cpp \
    "$OUT/model_data.o" "$OUT/tok_data.o" -o "$OUT/test_reuse$v"
done
check() {  # temp seed
  "$OUT/test_reuse0" $D/conv.txt "$1" "$2" > "$OUT/off.txt" 2> /dev/null
  "$OUT/test_reuse1" $D/conv.txt "$1" "$2" > "$OUT/on.txt"  2> "$OUT/on.log"
  if ! cmp -s "$OUT/off.txt" "$OUT/on.txt"; then
    echo "FAIL: transcripts differ (temp=$1 seed=$2)"; diff "$OUT/off.txt" "$OUT/on.txt" | head -20; exit 1
  fi
}
check 0 1
cat "$OUT/on.txt"; echo; cat "$OUT/on.log"
for s in $(seq 1 "$SEEDS"); do check 0.8 "$s"; done
echo "PASS: KV reuse on/off transcripts identical (greedy + $SEEDS sampled seeds)"
