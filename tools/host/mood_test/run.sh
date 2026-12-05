#!/bin/sh
# Host tests for the JSON reader, pack loader and mood engine. No hardware.
#   tools/host/mood_test/run.sh
set -e
cd "$(dirname "$0")/../../.."
D=tools/host/mood_test
mkdir -p "$D/build"
clang++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I main \
  $D/mood_test.cpp main/pet/json.cpp main/pet/pack.cpp main/pet/mood.cpp main/pet/events.cpp \
  -o "$D/build/mood_test"
"$D/build/mood_test"
