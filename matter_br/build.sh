#!/bin/sh
# Build the nRF7120 BR + Matter controller from the NCS main workspace.
# Usage: [EXTRA_CONF=overlay-commissioner.conf] ./build.sh [extra west build args]
#   The Matter SDK (sdk-connectedhomeip) and the Matter add-on (ncs-matter)
#   are not part of the NCS main manifest; they are local clones at the
#   revisions pinned by ncs-matter's preview-nrf7120 manifest and are passed
#   as extra Zephyr modules.
set -e
NCS=${NCS:-/c/ncs/main}
APP=$(cd "$(dirname "$0")" && pwd)
MODULES="$(cygpath -m "$NCS/modules/lib/matter");$(cygpath -m "$NCS/ncs-matter")"
cd "$NCS"
west build -b nrf7120dk/nrf7120/cpuapp "$(cygpath -m "$APP")" -d "$(cygpath -m "$APP/build")" "$@" -- \
	-DZEPHYR_EXTRA_MODULES="$MODULES" ${EXTRA_CONF:+-DEXTRA_CONF_FILE="$EXTRA_CONF"}
