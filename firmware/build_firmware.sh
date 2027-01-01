#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
# Rebuilds firmware/prebuilt/, the images that LibrExAO carries and uploads to
# the boards. Only for whoever changes the sketches: building or using LibrExAO
# needs none of this, the images are part of the source tree.
#
# Needs arduino-cli and the two cores:
#   arduino-cli core install arduino:avr@1.8.8
#   arduino-cli core install esp32:esp32@3.3.13 --additional-urls \
#     https://espressif.github.io/arduino-esp32/package_esp32_index.json
# The ESP32 core takes about 5 GB once unpacked.
#
# Usage: firmware/build_firmware.sh [avr|esp32]     (both by default)
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
out="$here/prebuilt"
what="${1:-all}"
case "$what" in all|avr|esp32) ;; *) echo "usage: $0 [avr|esp32]" >&2; exit 2 ;; esac
command -v arduino-cli >/dev/null || { echo "arduino-cli not found" >&2; exit 1; }

work="$(mktemp -d "${TMPDIR:-/tmp}/librexao-firmware.XXXXXX")"
trap 'rm -rf "$work"' EXIT
mkdir -p "$out"
# The ESP32 core also leaves its results in a build/ folder next to the sketch:
# compile copies.
cp -R "$here/arduino_exao" "$here/esp32_exao" "$work/"

# Intel HEX to raw binary, gaps filled with 0xFF, starting at address 0.
hex2bin() {   # in.hex out.bin
    perl -e '
        use strict; use warnings;
        my ($in, $out) = @ARGV;
        my ($base, $image, $ended) = (0, "", 0);
        open(my $f, "<", $in) or die "$in: $!\n";
        while (my $l = <$f>) {
            $l =~ s/\s+$//;
            next if $l eq "";
            $l =~ /^:((?:[0-9A-Fa-f]{2})+)$/ or die "$in:$.: not Intel HEX\n";
            my $r = pack("H*", $1);
            unpack("%8C*", $r) == 0 or die "$in:$.: bad checksum\n";
            my ($n, $address, $type) = unpack("CnC", $r);
            my $d = substr($r, 4, $n);
            length($r) == $n + 5 or die "$in:$.: bad length\n";
            if ($type == 0) {
                my $at = $base + $address;
                $image .= "\xFF" x ($at + $n - length $image) if length $image < $at + $n;
                substr($image, $at, $n) = $d;
            }
            elsif ($type == 1) { $ended = 1; last }
            elsif ($type == 2) { $base = unpack("n", $d) * 16 }
            elsif ($type == 4) { $base = unpack("n", $d) * 65536 }
            elsif ($type != 3 && $type != 5) { die "$in:$.: unknown record\n" }
        }
        $ended or die "$in: no end record\n";
        open(my $g, ">:raw", $out) or die "$out: $!\n";
        print $g $image;
        close($g) or die "$out: $!\n";
    ' "$1" "$2"
}

platform_path() {   # fqbn
    arduino-cli compile --fqbn "$1" --show-properties "$work/esp32_exao" |
        sed -n 's/^runtime\.platform\.path=//p'
}

compile() {   # board-id fqbn sketch [options]
    local id="$1" fqbn="$2" sketch="$3"
    shift 3
    echo "== $id ($fqbn)"
    arduino-cli compile --clean --fqbn "$fqbn" --output-dir "$work/$id" "$@" "$work/$sketch"
}

build_avr() {   # board-id fqbn
    compile "$1" "$2" arduino_exao
    hex2bin "$work/$1/arduino_exao.ino.hex" "$out/$1.bin"
}

build_esp() {   # board-id fqbn
    # The images are published: no path of the developer's computer in them
    # (the assertions of the core name their source file).
    local path map
    path="$(platform_path "$2")"
    map="-ffile-prefix-map=${path%/packages/*}=arduino"
    compile "$1" "$2" esp32_exao \
        --build-property "compiler.c.extra_flags=$map" \
        --build-property "compiler.cpp.extra_flags=$map" \
        --build-property "compiler.S.extra_flags=$map"
    cp "$work/$1/esp32_exao.ino.bootloader.bin" "$out/$1-bootloader.bin"
    cp "$work/$1/esp32_exao.ino.partitions.bin" "$out/$1-partitions.bin"
    cp "$work/$1/esp32_exao.ino.bin" "$out/$1-app.bin"
    # start-up selector between the two program areas: the same for every chip
    cp "$path/tools/partitions/boot_app0.bin" "$out/esp32-boot_app0.bin"
}

if [[ $what != esp32 ]]; then
    build_avr uno      arduino:avr:uno
    build_avr nano     arduino:avr:nano
    build_avr mega2560 arduino:avr:mega
    build_avr leonardo arduino:avr:leonardo
    build_avr micro    arduino:avr:micro
fi
if [[ $what != avr ]]; then
    # DIO and, on the first ESP32, 40 MHz: what every module accepts, clones
    # included. 4 MB of flash: larger ones work too.
    build_esp esp32   esp32:esp32:esp32:FlashMode=dio,FlashFreq=40,FlashSize=4M
    # CDCOnBoot: the sketch answers on the chip's own USB socket and on UART0
    build_esp esp32s3 esp32:esp32:esp32s3:FlashMode=dio,FlashSize=4M,USBMode=hwcdc,CDCOnBoot=cdc
    build_esp esp32c3 esp32:esp32:esp32c3:FlashMode=dio,FlashSize=4M,CDCOnBoot=cdc
fi

if grep -laF "$HOME" "$out"/*.bin; then
    echo "these images contain the path of your home directory" >&2
    exit 1
fi

cat > "$out/manifest.txt" <<'EOF'
# Images carried by LibrExAO. Written by firmware/build_firmware.sh, read by
# cmake/EmbedFirmware.cmake. One segment a line: board, protocol, address, file.
uno stk500v1 0x0 uno.bin
nano stk500v1 0x0 nano.bin
mega2560 stk500v2 0x0 mega2560.bin
leonardo avr109 0x0 leonardo.bin
micro avr109 0x0 micro.bin
esp32 esprom 0x1000 esp32-bootloader.bin
esp32 esprom 0x8000 esp32-partitions.bin
esp32 esprom 0xe000 esp32-boot_app0.bin
esp32 esprom 0x10000 esp32-app.bin
esp32s3 esprom 0x0 esp32s3-bootloader.bin
esp32s3 esprom 0x8000 esp32s3-partitions.bin
esp32s3 esprom 0xe000 esp32-boot_app0.bin
esp32s3 esprom 0x10000 esp32s3-app.bin
esp32c3 esprom 0x0 esp32c3-bootloader.bin
esp32c3 esprom 0x8000 esp32c3-partitions.bin
esp32c3 esprom 0xe000 esp32-boot_app0.bin
esp32c3 esprom 0x10000 esp32c3-app.bin
EOF
ls -l "$out"
