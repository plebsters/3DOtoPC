# Paths for the survey scripts; override any of them in the environment.
REPO=${REPO:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)}
REF=${REF:-$HOME/opera-ref}                           # tools/reference/build.sh output, with sys/panafz1.bin
BUILD=${BUILD:-/tmp/b}                                # the app's CMake build (has "3DO to PC CLI")
DISCS=${DISCS:-/mnt/user-data/uploads/discs}          # folder holding the .cue/.bin files
WORK=${WORK:-/tmp/survey}                             # conversions (WORK/g) and comparisons (WORK/cmp)
FRAMES=${FRAMES:-9000}
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$WORK/g" "$WORK/cmp"
