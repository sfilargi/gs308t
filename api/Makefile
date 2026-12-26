CFLAGS ?= -Os
W = -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion
SAN = -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all
SEC = -fPIE -ffunction-sections -fdata-sections
KEYDIR ?= .
SRC = main.c upgrade.c
HDR = api.h upgrade.h $(KEYDIR)/pubkey.h $(wildcard vendor/*.h)
VENDOR = vendor/monocypher.c vendor/monocypher-ed25519.c

gs308t-apid: $(SRC) hw_linux.c $(HDR) $(VENDOR:.c=.o)
	$(CC) $(CFLAGS) $(W) -I$(KEYDIR) $(SEC) -o $@ $(SRC) hw_linux.c $(VENDOR:.c=.o) $(LDFLAGS) -Wl,--gc-sections
test-apid: $(SRC) hw_fake.c $(HDR) $(VENDOR:.c=.san.o)
	$(CC) $(SAN) $(W) -Werror -I$(KEYDIR) -o $@ $(SRC) hw_fake.c $(VENDOR:.c=.san.o)
# The library is compiled as it comes, without our stricter warnings.
%.san.o: %.c
	$(CC) $(SAN) -c -o $@ $<
%.o: %.c
	$(CC) $(CFLAGS) $(SEC) -c -o $@ $<
