CFLAGS ?= -Os
W = -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion
SAN = -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all
SEC = -fPIE -ffunction-sections -fdata-sections
KEYDIR ?= .
MBEDTLS ?= ../src/mbedtls
O ?= build
INC = -I$(KEYDIR) -isystem $(MBEDTLS)/include -DMBEDTLS_CONFIG_FILE='"$(CURDIR)/tls_config.h"'
SRC = main.c tls.c upgrade.c
HDR = api.h tls.h tls_config.h upgrade.h $(KEYDIR)/pubkey.h $(wildcard vendor/*.h)
LIB = vendor/monocypher.c vendor/monocypher-ed25519.c $(wildcard $(MBEDTLS)/library/*.c)
OBJ = $(notdir $(LIB:.c=.o))
vpath %.c vendor $(MBEDTLS)/library

gs308t-apid: $(SRC) hw_linux.c $(HDR) $(addprefix $(O)/rel/,$(OBJ))
	$(CC) $(CFLAGS) $(W) $(INC) $(SEC) -o $@ $(SRC) hw_linux.c $(O)/rel/*.o $(LDFLAGS) -Wl,--gc-sections
test-apid: $(SRC) hw_fake.c $(HDR) $(addprefix $(O)/san/,$(OBJ))
	$(CC) $(SAN) $(W) -Werror $(INC) -o $@ $(SRC) hw_fake.c $(O)/san/*.o
# Our code with all checks, libraries at full speed: for sending very many requests.
test-fast: $(SRC) hw_fake.c $(HDR) $(addprefix $(O)/fast/,$(OBJ))
	$(CC) $(SAN) $(W) -Werror $(INC) -o $@ $(SRC) hw_fake.c $(O)/fast/*.o
$(O)/fast/%.o: %.c tls_config.h
	@mkdir -p $(@D)
	$(CC) -O2 $(INC) -c -o $@ $<
# Libraries are compiled as they come, without our stricter warnings.
$(O)/rel/%.o: %.c tls_config.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INC) $(SEC) -c -o $@ $<
$(O)/san/%.o: %.c tls_config.h
	@mkdir -p $(@D)
	$(CC) $(SAN) $(INC) -c -o $@ $<
