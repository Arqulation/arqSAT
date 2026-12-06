#!/bin/sh
# Builds arqsat-bios.bin with an SH-2 cross compiler: sh-elf-gcc on the PATH (Debian and Ubuntu package
# gcc-sh-elf), or CROSS=prefix. Then writes it out as src/bios-image.c, which the core is built with.
set -e
here=$(cd "$(dirname "$0")" && pwd)
make -C "$here" "$@"
python3 "$here/image.py" "$here/arqsat-bios.bin" "$here/../src/bios-image.c"
