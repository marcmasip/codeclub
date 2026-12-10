# codeclub desktop configuration
# Injectable via CLUB_* env vars

_dsk_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
. "$_dsk_dir/../conf.sh"

guide="desktop"
edir="$_dsk_dir"

# Target architecture
otar="${CLUB_OTAR:-x86_64-club-linux-gnu}"
otar32="${CLUB_OTAR32:-i686-club-linux-gnu}"

# Install output (defaults to / when running inside desktop)
odir="${CLUB_ODIR:-/}"
opre="${CLUB_OPRE:-/usr}"

# Image / rootfs / VM defaults (used by prepare.sh, chapter/stage1.sh, test.sh)
rootfs="${CLUB_ROOTFS:-$edir/rootfs}"
mdir="${CLUB_MDIR:-$edir/mount}"
oimg="${CLUB_OIMG:-$edir/sys.img}"
osize="${CLUB_OSIZE:-2048}"
kimg="${CLUB_KIMG:-$kdir/linux-club-mac}"
cshell="${CLUB_CHROOT_SHELL:-bash --login}"
