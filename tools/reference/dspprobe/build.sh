#!/bin/sh
# Build the DSP probes: position-independent 3DO programs with no relocations
# (the OS loads them wherever it likes).
#   build.sh OUTDIR                      probe.c -> OUTDIR/LaunchMe
#   build.sh OUTDIR --patches DIR        patchprobe.c with DIR/cockpit.ins,
#                                        travelinst.ins, playershot.ins (from
#                                        the user's own disc; never commit)
#   build.sh OUTDIR --mondo FILE         mondoprobe.c with Shockwave 2's patch
#                                        (from the user's own disc; never commit)
set -e
here=$(cd "$(dirname "$0")" && pwd); out=${1:-.}
G="--target=armeb-none-eabi -march=armv4 -marm -mfloat-abi=soft -ffreestanding -fno-builtin -nostdlib -O2 -mno-unaligned-access -fno-exceptions -fropi -fno-jump-tables"
clang $G -c "$here/crt0.S" -o "$out/crt0.o"
if [ "$2" = "--patches" ]; then
    p=$(cd "$3" && pwd)
    cat > "$out/patches.S" <<S
    .section .rodata
    .global cockpit_ins, cockpit_ins_end, travel_ins, travel_ins_end, shot_ins, shot_ins_end
    .balign 4
cockpit_ins: .incbin "$p/cockpit.ins"
cockpit_ins_end:
    .balign 4
travel_ins: .incbin "$p/travelinst.ins"
travel_ins_end:
    .balign 4
shot_ins: .incbin "$p/playershot.ins"
shot_ins_end:
S
    clang $G -c "$out/patches.S" -o "$out/patches.o"
    clang $G -Wno-incompatible-library-redeclaration -c "$here/patchprobe.c" -o "$out/probe.o"
    extra="$out/patches.o"
elif [ "$2" = "--mondo" ]; then
    f=$(cd "$(dirname "$3")" && pwd)/$(basename "$3")
    printf '    .section .rodata\n    .global mondo_ins, mondo_ins_end\n    .balign 4\nmondo_ins: .incbin "%s"\nmondo_ins_end:\n' "$f" > "$out/patches.S"
    clang $G -c "$out/patches.S" -o "$out/patches.o"
    clang $G -Wno-incompatible-library-redeclaration -c "$here/mondoprobe.c" -o "$out/probe.o"
    extra="$out/patches.o"
else
    clang $G -Wno-incompatible-library-redeclaration -c "$here/probe.c" -o "$out/probe.o"
    extra=
fi
if llvm-readelf -r "$out/probe.o" | grep -q R_ARM_ABS32; then echo "probe.o has absolute relocations" >&2; exit 1; fi
ld.lld -EB -T "$here/link.ld" "$out/crt0.o" "$out/probe.o" $extra -o "$out/probe.elf"
llvm-objcopy -O binary "$out/probe.elf" "$out/LaunchMe"
