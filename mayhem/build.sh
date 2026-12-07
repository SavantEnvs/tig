#!/usr/bin/env bash
#
# mayhem/build.sh — build this repo's fuzz harness(es). EDIT per repo.
#
# Runs inside the commit image (mayhem/Dockerfile) as `mayhem` in /mayhem. The base image
# (ghcr.io/savantenvs/base) already exports the build contract — use these, don't redefine:
#   CC, CXX             stock clang / clang++
#   LIB_FUZZING_ENGINE  -fsanitize=fuzzer   (link into each harness that has a LLVMFuzzer entry)
#   SANITIZER_FLAGS     -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
#                       (ASan + UBSan, both set to HALT — so Mayhem catches memory AND UB defects)
#   DEBUG_FLAGS         -g -gdwarf-3   (DWARF debug info — always on for fuzz/standalone builds,
#                       independent of the sanitizer off-switch; DWARF version must be < 4)
#   RUST_DEBUG_FLAGS    -C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3
#                       (thread through RUSTFLAGS on every cargo-fuzz build)
#   GO_DEBUG_FLAGS      -gcflags=all=-N -l
#                       (thread through go build / go-fuzz-build so the linked ELF keeps symbols)
#   SRC                 /mayhem (the repo source)
#
# Contract: build EVERYTHING here — one runnable binary per fuzz harness, AND the project's test
# suite (so mayhem/test.sh only has to RUN it, never compile). Keep it ADDITIVE (build upstream as
# upstream documents; don't edit upstream files). IMPORTANT: build the PROJECT ITSELF with
# $SANITIZER_FLAGS and $DEBUG_FLAGS (not just the harness) so the fuzzed code is instrumented
# AND carries DWARF < 4 symbols — otherwise ASan/UBSan only see the harness, not the library
# you're trying to find bugs in, and backtraces won't resolve project source lines. Build the TEST
# suite with the project's NORMAL flags (a clean, independent build) so test.sh stays an honest
# functional oracle and won't false-fail on benign UB. Leave the test binary/runner where test.sh
# expects it.
set -euo pipefail

# clang rejects SOURCE_DATE_EPOCH='' (empty) — it must be unset or a valid integer.
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

# Build knobs come from the ENVIRONMENT (overridable), with sane defaults — no if-statements,
# just parameter-expansion fallbacks. Default sanitizers are the base's ASan+UBSan (halting); override
# per build via the Dockerfile's `--build-arg SANITIZER_FLAGS="..."`.
# NB: SANITIZER_FLAGS uses `=` (no colon) on purpose — `=` only fills when the var is UNSET, so an
# explicit EMPTY value (`--build-arg SANITIZER_FLAGS=`) is honored and builds with NO sanitizers
# (useful when you want the program's natural crash / full backtrace, not an ASan report). The other
# knobs use `:=` (default on empty too). MAYHEM_JOBS sets build parallelism (falls back to nproc).
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
# DEBUG_FLAGS carries DWARF debug info INDEPENDENTLY of the sanitizer off-switch (so an empty
# SANITIZER_FLAGS still yields DWARF symbols). DWARF MUST be < 4 (Mayhem triage can't read >=4); clang-19's
# plain `-g` emits DWARF-5, so `-gdwarf-3` is explicit. Apply $DEBUG_FLAGS to the fuzz/harness/standalone
# builds (NOT the test/oracle build). Rust/Go carry the same intent via their language flags below.
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${RUST_DEBUG_FLAGS:=-C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3}"
: "${GO_DEBUG_FLAGS:=-gcflags=all=-N -l}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
# COVERAGE_FLAGS: empty by default → no effect on the normal oracle build. Set it via the Dockerfile's
# `--build-arg COVERAGE_FLAGS="-fprofile-instr-generate -fcoverage-mapping"` to instrument the TEST
# build for source-coverage measurement (how much of the project the test suite actually exercises —
# a quality signal for the oracle; complements the anti-reward-hack sabotage check). APPEND it to the
# test build's compile+link flags in step 3 (NOT the fuzz build); after `test.sh` runs, merge with
# `llvm-profdata` and report with `llvm-cov`. Empty value is honored (`=`, not `:=`).
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS RUST_DEBUG_FLAGS GO_DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"

TESTBIN="$SRC/mayhem/build-test"     # normal-flags tig + test-graph for mayhem/test.sh (gitignored)
FUZZ_OBJS_DIR="$SRC/mayhem/build-fuzz"

# 1) Test build: tig with upstream's NORMAL flags (contrib/config.make-Linux, ncursesw), stashed
#    for test.sh, then the in-tree objects are cleaned for the sanitized build.
make clean >/dev/null
make -j"$MAYHEM_JOBS" CC="$CC" CFLAGS="-Wall -O2 $COVERAGE_FLAGS" LDFLAGS="$COVERAGE_FLAGS" \
    src/tig test/tools/test-graph
mkdir -p "$TESTBIN"
cp src/tig test/tools/test-graph "$TESTBIN/"
make clean >/dev/null

# 2) Sanitized + SanCov-instrumented build of the whole project (all objects tig links).
# UBSan's pointer-overflow check is relaxed for tig's own objects: tig computes addresses off an
# empty view's NULL line array without dereferencing them (diff.c:diff_restore_line()'s
# &view->line[view->lines - 1], view.c:find_line_by_type()'s line += direction), so every empty
# stdin (`tig show < /dev/null`, libFuzzer's first input) halts on it. ASan still catches any
# real out-of-bounds access; every other UBSan check stays on and halting.
# -DDEBUG keeps tig's asserts live: include/tig/tig.h defines NDEBUG unless DEBUG is set, and
# upstream's own CI builds with it (`make all-debug`). Only -DDEBUG is taken from upstream's DFLAGS
# (not -Werror/-O0). Its other effects are the SIGSEGV handler that main() installs (main is
# never called) and io.c resetting SIGSEGV in a forked child, neither of which changes fuzzing.
FUZZ_CFLAGS="$SANITIZER_FLAGS -fno-sanitize=pointer-overflow $DEBUG_FLAGS -DDEBUG -fsanitize=fuzzer-no-link -O1"
make -j"$MAYHEM_JOBS" CC="$CC" CFLAGS="$FUZZ_CFLAGS" LDFLAGS="$SANITIZER_FLAGS" src/tig test/tools/test-graph

mkdir -p "$FUZZ_OBJS_DIR"
# Every object src/tig links. src/tig.o holds main() plus helpers other files call (usage,
# toggle_menu_items), so it is recompiled with upstream's own compile line, main renamed.
TIG_O_CMD=$(make -s -B -n V=1 CC="$CC" CFLAGS="$FUZZ_CFLAGS" src/tig.o | grep -- '-c -o src/tig.o')
eval "${TIG_O_CMD/-c -o src\/tig.o/-Dmain=tig_upstream_main -c -o $FUZZ_OBJS_DIR\/tig_lib.o}"
# keys.c, line.c and options.c keep tig's configuration in static tables with no reset API;
# mayhem/harnesses/reset_<name>.c #include each one unchanged and add the per-input reset the
# harnesses call (tig_reset.h). They are compiled with upstream's own compile line for that
# file and replace its object in the link.
for name in keys line options; do
  CMD=$(make -s -B -n V=1 CC="$CC" CFLAGS="$FUZZ_CFLAGS" "src/$name.o" | grep -- "-c -o src/$name.o")
  CMD="${CMD/-MF .deps\/src\/$name.d/-MF $FUZZ_OBJS_DIR\/reset_$name.d}"
  eval "${CMD/-c -o src\/$name.o src\/$name.c/-c -o $FUZZ_OBJS_DIR\/reset_$name.o mayhem\/harnesses\/reset_$name.c}"
done
LIB_OBJS="$(ls src/*.o compat/*.o | grep -Ev '^src/(tig|keys|line|options)\.o$' | tr '\n' ' ')"
LIB_OBJS="$LIB_OBJS $FUZZ_OBJS_DIR/tig_lib.o $FUZZ_OBJS_DIR/reset_keys.o $FUZZ_OBJS_DIR/reset_line.o $FUZZ_OBJS_DIR/reset_options.o"
GRAPH_OBJS="src/string.o src/util.o src/io.o src/graph.o src/graph-v1.o src/graph-v2.o compat/hashtab.o compat/utf8proc.o"
LIBS="-lncursesw"

$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c mayhem/lsan_off.c -o "$FUZZ_OBJS_DIR/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$FUZZ_OBJS_DIR/standalone_main.o"

build_harness() {   # <name> <source> <objs> [cflags...]
  local name="$1" src="$2" objs="$3"; shift 3
  $CC $SANITIZER_FLAGS $DEBUG_FLAGS -DDEBUG -I. -Iinclude -DHAVE_NCURSESW_CURSES_H "$@" \
      -c "$src" -o "$FUZZ_OBJS_DIR/$name.o"
  # shellcheck disable=SC2086
  $CC $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "$FUZZ_OBJS_DIR/$name.o" $objs \
      "$FUZZ_OBJS_DIR/lsan_off.o" $LIBS -lutil -o "/mayhem/$name"
  # shellcheck disable=SC2086
  $CC $SANITIZER_FLAGS $DEBUG_FLAGS "$FUZZ_OBJS_DIR/standalone_main.o" "$FUZZ_OBJS_DIR/$name.o" $objs \
      "$FUZZ_OBJS_DIR/lsan_off.o" $LIBS -lutil -o "/mayhem/$name-standalone"
}

build_harness fuzz_graph mayhem/harnesses/fuzz_graph.c "$GRAPH_OBJS"
build_harness fuzz_tigrc mayhem/harnesses/fuzz_tigrc.c "$LIB_OBJS"
build_harness fuzz_pager mayhem/harnesses/fuzz_view.c "$LIB_OBJS" -DTIG_FUZZ_VIEW=1
build_harness fuzz_diff  mayhem/harnesses/fuzz_view.c "$LIB_OBJS" -DTIG_FUZZ_VIEW=2
build_harness fuzz_main  mayhem/harnesses/fuzz_view.c "$LIB_OBJS" -DTIG_FUZZ_VIEW=3
build_harness fuzz_prompt mayhem/harnesses/fuzz_view.c "$LIB_OBJS" -DTIG_FUZZ_VIEW=4
build_harness fuzz_log    mayhem/harnesses/fuzz_view.c "$LIB_OBJS" -DTIG_FUZZ_VIEW=5
echo "built: $(ls /mayhem/fuzz_*)"
