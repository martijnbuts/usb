#!/bin/bash
# Bouwt de motor zoals op de P4: 32 bits, alle variabelen van de motor in twee eigen secties
set -e
cd /home/claude/doom; mkdir -p build; X="${CFLAGS_EXTRA}"
SRC=$(cd engine/prboom && ls *.c | grep -v -E "^(d_server|i_main|z_bmalloc)\.c$")
F="-m32 -O2 -g -fno-pic -fno-common -std=gnu17 -Iengine/include -Iengine/port -Iengine/prboom -DHAVE_CONFIG_H -DRETRO_GO -w $X"
for f in $SRC; do o=build/${f%.c}.o; if [ engine/prboom/$f -nt $o ] || [ engine/port/doom_redirect.h -nt $o ]; then gcc $F -include engine/port/doom_redirect.h -c engine/prboom/$f -o $o.tmp || echo "FOUT $f"; objcopy --rename-section .data=doom_data --rename-section .bss=doom_bss $o.tmp $o; rm $o.tmp; fi; done
gcc $F -Wall -include engine/port/doom_redirect.h -c engine/port/doom_port.c -o build/port.tmp
objcopy --rename-section .data=doom_data --rename-section .bss=doom_bss build/port.tmp build/doom_port.o
gcc -m32 -no-pie -O1 -g -Wall $X -c test/test.c -o build/test_main.obj
gcc -m32 -no-pie $X -Wl,--wrap=fread,--wrap=fwrite -Wl,--defsym=_doom_data_start=__start_doom_data,--defsym=_doom_data_end=__stop_doom_data,--defsym=_doom_bss_start=__start_doom_bss,--defsym=_doom_bss_end=__stop_doom_bss build/*.o build/test_main.obj -lm -o build/doomtest
size -A build/doomtest | grep -E "doom_|^.data|^.bss|^.text|rodata"
