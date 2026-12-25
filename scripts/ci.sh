#!/usr/bin/env bash
# Local CI parity runner for scope-lab (matches .github/workflows/ci.yml).
# Usage:
#   scripts/ci.sh [fast|deep]
#
#   fast (default) — Gates 1 & 2 (every push & PR):
#     scripts/lint.sh
#     scripts/build.sh debug
#     scripts/build.sh minimal
#     scripts/test.sh debug
#     scripts/test.sh minimal
#     scripts/build.sh dev-asan
#     scripts/test.sh dev-asan
#     scripts/build.sh dev-tsan
#     scripts/test.sh dev-tsan
#     scripts/generate_ui.sh (deterministic clean-diff check)
#     scripts/lint_ui.sh
#     scripts/build_ui.sh (incl. <= 250 KB gzipped JS check)
#     scripts/test_ui.sh (Vitest L1-L2)
#
#   deep — Gate 3 (PR to main, phase/* tags, nightly, manual):
#     All fast steps, plus:
#     scripts/test.sh clang-tidy (Clang 21 cross-compile + test pass)
#     scripts/bench.sh (bench-release build + benchmarks)
#     scripts/test.sh debug -L integration (when tests/integration/*.cpp exist)
#     scripts/test_ui.sh e2e (Playwright L3, when ui/tests/e2e/*.spec.ts exist)
#     Isolated PORTMAP_HOME claim/collision/release check via scripts/portmap.sh
#
# Note: Host-native pico-release / physical PicoScope HIL never runs in CI.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

MODE="${1:-fast}"
if [ "$#" -gt 1 ]; then
  echo "error: too many arguments" >&2
  echo "usage: scripts/ci.sh [fast|deep]" >&2
  exit 2
fi

case "$MODE" in
  fast|deep)
    ;;
  -h|--help)
    echo "usage: scripts/ci.sh [fast|deep]"
    exit 0
    ;;
  *)
    echo "error: unknown CI mode '$MODE'" >&2
    echo "usage: scripts/ci.sh [fast|deep]" >&2
    exit 2
    ;;
esac

run_isolated_portmap_check() {
  local tmp_pm
  tmp_pm="$(mktemp -d)"
  # shellcheck disable=SC2064
  trap "rm -rf '$tmp_pm'" RETURN

  set +e
  PORTMAP_HOME="$tmp_pm" "$SCRIPT_DIR/portmap.sh" --version >/dev/null 2>&1
  local pm_ver_rc=$?
  set -e

  if [ "$pm_ver_rc" -eq 3 ]; then
    echo "[ci] portmap not installed in this environment (exit 3, non-fatal per portmap contract); skipping isolated claim test."
    return 0
  fi
  if [ "$pm_ver_rc" -ne 0 ]; then
    echo "error: scripts/portmap.sh --version failed unexpectedly (exit $pm_ver_rc)" >&2
    return "$pm_ver_rc"
  fi

  local test_port=29742
  local test_app_a="scope-lab-ci-probe-a"
  local test_app_b="scope-lab-ci-probe-b"

  echo "[ci] Running isolated PORTMAP_HOME claim/collision/release verification..."
  PORTMAP_HOME="$tmp_pm" "$SCRIPT_DIR/portmap.sh" claim \
    --app "$test_app_a" --port "$test_port" --pid "$$" --no-prompt >/dev/null

  PORTMAP_HOME="$tmp_pm" "$SCRIPT_DIR/portmap.sh" list --app "$test_app_a" | grep -q "$test_port"

  set +e
  PORTMAP_HOME="$tmp_pm" "$SCRIPT_DIR/portmap.sh" claim \
    --app "$test_app_b" --port "$test_port" --pid "$$" --no-prompt >/dev/null 2>&1
  local collision_rc=$?
  set -e

  PORTMAP_HOME="$tmp_pm" "$SCRIPT_DIR/portmap.sh" release --app "$test_app_a" >/dev/null

  if [ "$collision_rc" -ne 1 ] && [ "$collision_rc" -ne 2 ]; then
    echo "error: expected portmap collision refusal (exit 1 or 2), got exit $collision_rc" >&2
    return 1
  fi

  echo "[ci] Isolated PORTMAP_HOME check passed (collision refused with exit $collision_rc; host registry untouched)."
}

# If invoked on the host in deep mode, exercise host portmap with an isolated
# PORTMAP_HOME before delegating once into cpp23-web (avoids double-nesting Docker).
if [ "${WS_WORKSPACE:-}" != "cpp23-web" ] && [ "$MODE" = "deep" ]; then
  run_isolated_portmap_check
fi

# Delegate once into cpp23-web so every child scripts/*.sh sees WS_WORKSPACE=cpp23-web
# and runs in the same container without double-nesting Docker.
# shellcheck source=scripts/_in_workspace.sh
source "$SCRIPT_DIR/_in_workspace.sh"
ensure_in_workspace "$0" "$MODE"

cd "$PROJECT_ROOT"

TOTAL_START=$SECONDS

run_step() {
  local label="$1"
  shift
  local t0=$SECONDS
  echo ""
  echo "================================================================"
  echo "[ci:$MODE] STEP: $label"
  echo "================================================================"
  "$@"
  local elapsed=$((SECONDS - t0))
  echo "[ci:$MODE] PASS: $label (${elapsed}s)"
}

check_generate_ui_deterministic() {
  local hash_dir
  hash_dir="$(mktemp -d)"
  # shellcheck disable=SC2064
  trap "rm -rf '$hash_dir'" RETURN

  if [ -d "$PROJECT_ROOT/ui/src/types/generated" ]; then
    (
      cd "$PROJECT_ROOT"
      find ui/src/types/generated -type f | sort | xargs -r sha256sum
    ) >"$hash_dir/before.sha256"
  fi

  "$SCRIPT_DIR/generate_ui.sh"
  (
    cd "$PROJECT_ROOT"
    find ui/src/types/generated -type f | sort | xargs -r sha256sum
  ) >"$hash_dir/run1.sha256"

  if [ -f "$hash_dir/before.sha256" ]; then
    if ! diff -u "$hash_dir/before.sha256" "$hash_dir/run1.sha256"; then
      echo "error: ui/src/types/generated/ is out of date with schemas/*.schema.json; run scripts/generate_ui.sh" >&2
      return 1
    fi
  fi

  "$SCRIPT_DIR/generate_ui.sh"
  (
    cd "$PROJECT_ROOT"
    find ui/src/types/generated -type f | sort | xargs -r sha256sum
  ) >"$hash_dir/run2.sha256"

  if ! diff -u "$hash_dir/run1.sha256" "$hash_dir/run2.sha256"; then
    echo "error: consecutive scripts/generate_ui.sh runs produced non-deterministic output" >&2
    return 1
  fi

  echo "[ci:$MODE] Wire-type generation determinism & clean-diff check passed."
}

run_integration_if_present() {
  local count=0
  if [ -d tests/integration ]; then
    count="$(find tests/integration -type f -name '*.cpp' | wc -l)"
  fi
  if [ "$count" -gt 0 ]; then
    "$SCRIPT_DIR/test.sh" debug -L integration
  else
    echo "[ci:deep] No C++ integration tests under tests/integration/ yet (added in Stage 2+); skipping."
  fi
}

run_e2e_if_present() {
  local count=0
  if [ -d ui/tests/e2e ]; then
    count="$(find ui/tests/e2e -type f \( -name '*.spec.ts' -o -name '*.spec.tsx' \) | wc -l)"
  fi
  if [ "$count" -gt 0 ]; then
    "$SCRIPT_DIR/test_ui.sh" e2e
  else
    echo "[ci:deep] No Playwright E2E specs under ui/tests/e2e/ yet (added in Stage 3.2); skipping."
  fi
}

# ---- Fast Gate (Gates 1 & 2) ----
run_step "C++ lint (deps.json, clang-format, clang-tidy)" "$SCRIPT_DIR/lint.sh"
run_step "C++ build (debug)" "$SCRIPT_DIR/build.sh" debug
run_step "C++ build (minimal, 0 plugins)" "$SCRIPT_DIR/build.sh" minimal
run_step "C++ tests (debug)" "$SCRIPT_DIR/test.sh" debug
run_step "C++ tests (minimal)" "$SCRIPT_DIR/test.sh" minimal
run_step "C++ build (dev-asan: ASan+UBSan+LSan)" "$SCRIPT_DIR/build.sh" dev-asan
run_step "C++ tests (dev-asan: ASan+UBSan+LSan)" "$SCRIPT_DIR/test.sh" dev-asan
run_step "C++ build (dev-tsan: TSan)" "$SCRIPT_DIR/build.sh" dev-tsan
run_step "C++ tests (dev-tsan: TSan)" "$SCRIPT_DIR/test.sh" dev-tsan
run_step "UI wire codegen determinism & clean-diff" check_generate_ui_deterministic
run_step "UI lint & typecheck (Biome + tsc)" "$SCRIPT_DIR/lint_ui.sh"
run_step "UI production build & <= 250 KB bundle check" "$SCRIPT_DIR/build_ui.sh"
run_step "UI tests (Vitest L1-L2)" "$SCRIPT_DIR/test_ui.sh"

# ---- Deep Gate (Gate 3) ----
if [ "$MODE" = "deep" ]; then
  run_step "C++ tests (clang-tidy: Clang 21 cross-compile)" "$SCRIPT_DIR/test.sh" clang-tidy
  run_step "C++ benchmarks (bench-release)" "$SCRIPT_DIR/bench.sh"
  run_step "C++ integration suite (when present)" run_integration_if_present
  run_step "Release package" "$SCRIPT_DIR/package_release.sh"
  run_step "UI Playwright L3 E2E (when present)" run_e2e_if_present
  run_step "Isolated PORTMAP_HOME contract check" run_isolated_portmap_check
fi

TOTAL_ELAPSED=$((SECONDS - TOTAL_START))
echo ""
echo "================================================================"
echo "[ci:$MODE] ALL CHECKS PASSED in ${TOTAL_ELAPSED}s"
echo "================================================================"
