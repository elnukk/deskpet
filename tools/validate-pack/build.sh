#!/bin/sh
# Build tools/validate-pack/build/validate-pack (host, needs clang++ or g++).
#   tools/validate-pack/build.sh && tools/validate-pack/build/validate-pack packs/*/pack.json
set -e
cd "$(dirname "$0")/../.."
D=tools/validate-pack
CXX=${CXX:-clang++}
mkdir -p "$D/build"
# The embedded tokenizer is large; compile it once.
[ "$D/build/tok_data.o" -nt main/tok_data.cpp ] || $CXX -std=c++17 -O0 -c main/tok_data.cpp -o "$D/build/tok_data.o"
$CXX -std=c++17 -O2 -w -I tools/host -I main $D/validate_pack.cpp main/llm.cpp \
  main/pet/pack.cpp main/pet/json.cpp main/pet/mood.cpp main/pet/events.cpp \
  "$D/build/tok_data.o" -o "$D/build/validate-pack"
echo "built $D/build/validate-pack"
