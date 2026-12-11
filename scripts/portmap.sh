#!/usr/bin/env bash
# The project's only portmap entry point. The tool is installed once per
# machine (see ops-toolkit/portmap/SETUP.md); this finds it and does not carry
# a copy of it.
#
# Exit 3 means "portmap is not installed" and nothing else: a collision is
# fatal, an absent tool is not. A project that cannot register its port should
# still run, and say so.
set -euo pipefail

TOOLKIT="${OPS_TOOLKIT_HOME:-$HOME/.ops-toolkit}"
if [ -f "$TOOLKIT/portmap/portmap.py" ]; then
    exec python3 "$TOOLKIT/portmap/portmap.py" "$@"
fi
if resolved="$(command -v portmap 2>/dev/null)" && [ ! "$resolved" -ef "$0" ]; then
    exec "$resolved" "$@"
fi

echo "portmap: not installed — ports will not be registered." >&2
echo "         install with: git clone git@github.com:justyourcasualbotbot/ops-toolkit.git ~/.ops-toolkit && ~/.ops-toolkit/portmap/install.sh" >&2
exit 3
