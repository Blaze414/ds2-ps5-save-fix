# Built with ps5-payload-sdk: set PS5_PAYLOAD_SDK, then `make`. Send each .elf to the console's ELF loader (port 9021).
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

all: ds2-threads.elf ds2-saveapi.elf ds2-state.elf

%.elf: %.c
	$(CC) -Wall -Wextra -Werror -O2 -o $@ $<

clean:
	rm -f ds2-threads.elf ds2-saveapi.elf ds2-state.elf
