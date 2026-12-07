# The open BIOS's 512 KiB ROM, with an SH-2 cross compiler (CROSS, sh-elf- by default).
CROSS ?= sh-elf-
CC = $(CROSS)gcc
OBJCOPY = $(CROSS)objcopy
CFLAGS = -m2 -mb -Os -std=gnu11 -Wall -Wextra -ffreestanding -fno-builtin -fno-strict-aliasing -fno-delete-null-pointer-checks
OBJS = start.o kernel.o boot.o cd.o bup.o intro.o shell.o libc.o

arqsat-bios.bin: arqsat-bios.elf
	$(OBJCOPY) -O binary --pad-to 0x80000 --gap-fill 0 $< $@

arqsat-bios.elf: $(OBJS) bios.ld
	$(CC) -m2 -mb -nostdlib -T bios.ld -o $@ $(OBJS) -lgcc -Wl,--no-warn-rwx-segments

%.o: %.c kernel.h
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.S NOTICE
	$(CC) -m2 -mb -c $< -o $@

clean:
	rm -f *.o arqsat-bios.elf arqsat-bios.bin

intro.o: intro/data.h
shell.o: shell-font.h
