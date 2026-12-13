#!/bin/sh
# rv64/sweep.sh "<gen.py options>" ... : time each generator configuration
cd "$(dirname "$0")"
mkdir -p out
for opt in "$@"; do
    python3 gen.py $opt > out/sweep.S 2>/dev/null || { echo "$opt: gen failed"; continue; }
    gcc -O2 mbench.c out/sweep.S -o out/mbench || continue
    printf '%-44s ' "$opt"
    taskset -c 2 ./out/mbench
done
