# codeclub shared configuration
# Injectable via CLUB_* env vars; short local aliases for fast scripting.

_club_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"

# Core paths
cdir="${CLUB_CDIR:-$_club_root}"
ldir="${CLUB_LDIR:-$cdir/library}"
clib="${CLUB_CLIB:-$ldir/script}"
tdir="${CLUB_TDIR:-/tmp/club}"
bdir="${CLUB_BDIR:-$tdir/build}"
sdir="${CLUB_SDIR:-$tdir/src}"

# Release & CDN layout (userspace ABI lvl decoupled from kernel/firmware/patches)
lvl="${CLUB_LVL:-3}"
rdir="${CLUB_RDIR:-$ldir/release/$lvl}"
pdir="${CLUB_PDIR:-$rdir/package}"
fdir="${CLUB_FDIR:-$rdir/base}"
kdir="${CLUB_KDIR:-$ldir/release/kernel}"
kcdir="${CLUB_KCDIR:-$ldir/kernel}"
patchdir="${CLUB_PATCHDIR:-$ldir/release/patch}"
fwdir="${CLUB_FWDIR:-$ldir/firmware}"
ksrc="${CLUB_KSRC:-$ldir/develop/linux}"

# Host defaults
busr="${CLUB_USER:-${SUDO_USER:-${USER:-marc}}}"
jobs="${CLUB_JOBS:-$(nproc 2>/dev/null || echo 6)}"

export LC_ALL=POSIX
export jobs
