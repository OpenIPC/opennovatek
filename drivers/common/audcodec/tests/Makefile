# SPDX-License-Identifier: GPL-2.0
# Host tests of the audcodec core: `make` builds actest and runs its
# selftest, `make asan` the same under ASan/UBSan, `./run_tests.py` the
# comparison with ffmpeg (G.711, AAC encode/decode, fuzzing, speed).
CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Werror -DAC_DEC_STATS
SRC     := $(wildcard ../*.c)
HDR     := $(wildcard ../*.h)

all: actest
	./actest selftest

actest: actest.c $(SRC) $(HDR)
	$(CC) $(CFLAGS) -o $@ actest.c $(SRC) -lm

actest-asan: actest.c $(SRC) $(HDR)
	$(CC) $(CFLAGS) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
		-fno-omit-frame-pointer -o $@ actest.c $(SRC) -lm

# encodes pulse_data (to test the decoder's)
actest-pulse: actest.c $(SRC) $(HDR)
	$(CC) $(CFLAGS) -DAC_ENC_TEST_PULSE -o $@ actest.c $(SRC) -lm

asan: actest-asan
	./actest-asan selftest

clean:
	rm -f actest actest-asan actest-pulse

.PHONY: all asan clean
