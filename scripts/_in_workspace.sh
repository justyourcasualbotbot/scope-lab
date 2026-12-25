#!/usr/bin/env bash
# Shared helper sourced by canonical scripts/*.sh wrappers.
# Ensures offline C++23/UI commands run inside the cpp23-web workspace container.

ensure_in_workspace() {
  if [ "${WS_WORKSPACE:-}" = "cpp23-web" ]; then
    return 0
  fi

  local script_path="$1"
  shift

  local project_root
  project_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

  local rel_script="${script_path#"$project_root"/}"
  if [ "$rel_script" = "$script_path" ]; then
    rel_script="scripts/$(basename "$script_path")"
  fi

  local ws_root="${WS_ROOT:-$HOME/ws}"
  local runner="$ws_root/ws-workspaces/cpp23-web/run.sh"
  if [ ! -x "$runner" ]; then
    echo "error: cpp23-web workspace runner not found or not executable: $runner" >&2
    echo "hint: set WS_ROOT to the directory containing ws-workspaces/cpp23-web/run.sh" >&2
    exit 1
  fi

  local cmd=""
  local arg
  printf -v cmd '%q' "./$rel_script"
  for arg in "$@"; do
    printf -v cmd '%s %q' "$cmd" "$arg"
  done

  cd "$project_root"
  exec "$runner" "$cmd"
}

resolve_pnpm_store_dir() {
  if [ -n "${pnpm_config_store_dir:-}" ]; then
    printf '%s\n' "$pnpm_config_store_dir"
    return 0
  fi

  local ws_root="${WS_ROOT:-$HOME/ws}"
  if [ -n "$ws_root" ] && [ -d "$ws_root" ] && mkdir -p "$ws_root/ws-cache/pnpm" 2>/dev/null && [ -w "$ws_root/ws-cache/pnpm" ]; then
    printf '%s\n' "$ws_root/ws-cache/pnpm"
    return 0
  fi

  printf '%s\n' "/tmp/.pnpm-store"
}
