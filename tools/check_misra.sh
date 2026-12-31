#!/bin/sh
# Checks the code with the MISRA C:2012 addon of cppcheck. Fails when there is a new finding.
set -eu
cd "$(dirname "$0")/.."

find main.c src -name '*.c' ! -name cJSON.c -exec \
    cppcheck --addon=misra --enable=style --std=c11 --quiet --max-configs=1 \
    -D__GNUC__=13 -Iinclude --suppressions-list=tools/misra_suppressions.txt \
    --error-exitcode=1 {} +
