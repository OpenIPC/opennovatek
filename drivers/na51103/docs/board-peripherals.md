# Board peripherals: RTC, ES8310 codec, DS18B20, MT7601U buffers

What the vendor modules `XmRtc.ko`, `XmEs8310.ko`, `XmDs18b20.ko` and
`mtprealloc.ko` (AHB80N04R-MH-V3 and NBD80N32RA-KL-V3 firmware, built for
Xiongmai's 4.19.148 kernel) do with the hardware, worked out from the
binaries. The open drivers are in `../XmRtc`, `../XmEs8310`, `../XmDs18b20`
and `../mtprealloc`.

## GPIO "group,num" pins

Xiongmai module parameters name a pin as two integers, bank and pin. The
banks are numbered in this order; the Linux GPIO number is the bank base
plus the pin, the same numbering as `nvt-na51103-gpio.h` on 5.10
(`include/xm/gpio_group.h`):

| Group | Bank | Base | Pins |
|---|---|---|---|
| 0 | C_GPIO | 0x00 | 8 |
| 1 | J_GPIO | 0x20 | 5 |
| 2 | P_GPIO | 0x40 | 32 |
| 3 | E_GPIO | 0x60 | 16 |
| 4 | D_GPIO | 0x80 | 10 |
| 5 | S_GPIO | 0xA0 | 36 |

The vendor rejects a group of 6 or more but does not check the pin number.

## External RTC (XmRtc)

On a hardware I2C bus of the SoC, `g_I2C` (default 0; the commented-out
line in `/etc/loadpublic` passes `g_I2C=2`). Two chips are supported:

| Chip | Compatible with | 8-bit address | 7-bit |
|---|---|---|---|
| BM8563 | NXP PCF8563 | 0xA2 | 0x51 |
| RSM4337 | Maxim DS1337 | 0xD0 | 0x68 |

### Detection (vendor order)

1. BM8563: write 0x00 to register 0x00 (control/status 1) and to 0x01
   (control/status 2), read both back. The chip is taken to be absent only
   if `ctrl1 & 0xA8` (TEST1, STOP, TESTC) and `ctrl2 & 0x1F` (TI/TP, AF, TF,
   AIE, TIE) are both non-zero; a failed read returns 0xFF, which counts as
   absent. Tried twice.
2. RSM4337: write 0x00 to register 0x0F (status, clears the
   oscillator-stop flag) and to 0x0E (control: oscillator on, alarms and
   square wave off), read 0x0E back; present if `value & 0x9F` is zero.
3. Neither: the module fails to load.

`g_Addr` (default 0xA2) was only the address of the I2C dummy client the
vendor registers; transfers always used the detected chip's address.

The open driver probes the same way (and in the order given by `g_Addr`),
except that it does not clear the RSM4337 oscillator-stop flag at probe: it
reports the time as invalid until the clock is set.

### Time registers

All values BCD. Burst order on the bus:

| Field | BM8563 reg | mask | RSM4337 reg | mask |
|---|---|---|---|---|
| seconds | 0x02 | 0x7F (bit 7 = VL, voltage low) | 0x00 | 0x7F |
| minutes | 0x03 | 0x7F | 0x01 | 0x7F |
| hours (24 h) | 0x04 | 0x3F | 0x02 | 0x3F |
| day of month | 0x05 | 0x3F | 0x04 | 0x3F |
| weekday | 0x06 | 0..6 | 0x03 | 1..7 |
| month | 0x07 | 0x1F (bit 7 = century) | 0x05 | 0x1F (bit 7 = century) |
| year | 0x08 | 0xFF | 0x06 | 0xFF |
| validity flag | VL, seconds bit 7 | | OSF, status 0x0F bit 7 | |

### How the vendor encodes the date

The vendor driver writes each `struct rtc_time` field through a plain
"tens << 4 | units" conversion, without the usual offsets:

- year register = `tm_year` (years since 1900): 2024 is 124, stored as
  0xC4. Tens digits 10..15 make this work for 2000..2059;
- month register = `tm_mon`, 0..11, so January is 0x00 and December 0x11;
- the weekday register is never written;
- registers are written one at a time, year first, seconds last, and read
  one at a time, so a carry between reads can tear the time.

The chip's own calendar therefore runs on wrong month lengths (it believes
vendor February is January, and so on), and vendor December rolls over to
"month 12" after 30 days.

On read the vendor prints `@RTC_ERR: WRONG Date Get from reg Or The dev may
off electricity` and clears the flag (BM8563: year 0xFF or VL set, VL
cleared by rewriting the seconds; RSM4337: OSF set, cleared) and returns the
time anyway.

### What the open driver does

- reads and writes the seven registers in one burst;
- writes the standard coding: year % 100 (2000..2099, century bit 0),
  month 1..12, weekday (BM8563 0..6 from Sunday, RSM4337 1..7);
- reads both codings: a year register with a tens digit above 9 can only
  come from the vendor driver, and is decoded as `tm_year`/`tm_mon`;
- reports an invalid time (-EINVAL) while VL/OSF is set or the registers
  do not hold a valid date, and clears the flag when the time is set.

A board that goes back to the vendor firmware reads the standard coding as
years 1900..1999 and rejects it until the time is set again.

## ES8310 audio codec (XmEs8310)

### Bus

A bit-banged I2C bus on two GPIOs, `g_aEs8310SCL` (default 2,8 = P_GPIO8,
GPIO 72) and `g_aEs8310SDA` (default 2,9 = P_GPIO9, GPIO 73). The vendor
code requests and frees the GPIO around every single line change, so the
pins are never held, and drives both lines push-pull except when the codec
is expected to drive SDA (ACK and data bits), where SDA is switched to
input; the board has a pull-up on SDA. Each step waits `__const_udelay(0x346DC)`,
2 us at HZ=100 (see the DS18B20 section), and 10 us after a stop; a bit takes about four
steps, so the clock is near 100 kHz. Interrupts are off while a byte is
shifted. There is no clock stretching and the master does not send an ACK
or NACK of its own after a read byte: the clock pulse of the stop sequence
serves as the NACK. Reads use a repeated start.

The open driver uses the kernel's i2c-algo-bit with `udelay = 5` (100 kHz),
SDA open-drain (low = output 0, high = input), SCL push-pull, and requests
the GPIOs only for the duration of each transfer (`pre_xfer`/`post_xfer`).

### Address and board variant

| 8-bit | 7-bit | vendor log | variant |
|---|---|---|---|
| 0x20 | 0x10 | `<Small>` | 0 |
| 0x22 | 0x11 | `<Big>` | 1 |

Detection at load: read register 0x00 at 0x20, write 0x03 to it, read it
back. If it reads 0x03, the codec is at 0x20: wait 10 ms and restore the
original value. Otherwise the vendor assumes 0x22 without checking it. From
then on every access goes to that address, whatever address user space
passes. The open driver runs the same test at 0x22 as well and refuses to
load when neither answers (Sofia treats a missing `/dev/xm_es8310` as "no
codec").

### Start-up sequence (XM_ES8310_INIT)

Register = value, in order; "ms" is a sleep. Rows marked 0x20 or 0x22 apply
only to that variant. The register meanings are not documented publicly
for this part; the sequence is applied as is.

| # | 0x20 board | 0x22 board |
|---|---|---|
| 1 | 00=3F | 00=3F |
| | 10 ms | 10 ms |
| 2 | 00=03, 02=00, 01=7F | same |
| 3 | 2C=06 | (not written) |
| 4 | 0F=04, 05=44, 06=06, 07=00, 6F=A0, 72=41, 09=01, 0C=08, 0D=13, 0E=E0, 0A=3A, 0B=08, 09=41, 24=08, 36=00, 12=30, 13=20 | same |
| 5 | 21=60, 22=55, 21=24 | 21=50, 22=11, 21=22 |
| 6 | 10=0D, 11=0C, 00=80 | same |
| | 10 ms | 10 ms |
| 7 | 14=8A, 15=40, 1A=A0, 1B=19, 1C=90, 1D=08, 1F=00, 1E=A0, 28=00, 25=00, 38=02, 37=00, 6D=60 | same |
| 8 | 26=4B | 26=44 |
| 9 | 27=08, 29=12 | same |
| 10 | 28=00, 2B=3F | 28=70, 2B=6F |
| 11 | 45..58 = 03 32 9B 2A 1F F7 FD FF 22 3A D9 3A 00 6C 2B 6C 27 5C F7 CF | same |
| 12 | 59..6C = the same 20 bytes | same |
| 13 | 2D=85 | 2D=06 |
| | 10 ms | 10 ms |
| 14 | 36=40 | 36=40 |
| | 10 ms | 10 ms |
| 15 | 36=00 | 36=00 |

89 writes on the 0x20 board, 88 on the 0x22 board, four 10 ms pauses; the
vendor then logs `acodec init is ok!`. The vendor ignores write errors; the
open driver stops at the first one and returns it.

## DS18B20 temperature sensor (XmDs18b20)

One sensor on a 1-Wire line on GPIO 0x6D = 109 = E_GPIO13 (group 3, pin 13),
hard-wired in the vendor module (its log message says "GPIO2_26", a
leftover). Not loaded by `/etc/loadpublic` on either reference board, and
nothing in their Sofia opens `/dev/XmDs18b20`. The line idles released
(input, board pull-up); the vendor leaves it driven low between load and
the first access.

Commands used, always addressed with Skip ROM (single sensor):

| Byte | Command |
|---|---|
| 0xCC | Skip ROM |
| 0x44 | Convert T |
| 0xBE | Read Scratchpad |

Scratchpad: bytes 0-1 temperature (LSB first, two's complement, 1/16 degC),
2-3 TH/TL, 4 configuration (bits 6:5 = resolution, 9..12 bits), 5-7
reserved, 8 CRC-8 (polynomial x^8 + x^5 + x^4 + 1, LSB first) of bytes 0-7.
Conversion takes up to 93.75/187.5/375/750 ms at 9/10/11/12 bits; the
power-on value is +85 degC (0x0550).

### Vendor behaviour

Timing unit is one call of `__const_udelay(0x346DC)`, which is 2 us if the
vendor kernel has HZ=100 like the NA51103 5.10 one (UDELAY_MULT 107374).
Interrupts stay on throughout:

| Slot | Vendor | Open driver (standard 1-Wire timing) |
|---|---|---|
| reset | low 480 units (960 us), release | low 500-600 us, release |
| presence | wait 20 units (40 us), poll every unit up to 240 times for low; no answer is only logged | sample once at 70 us; no answer is an error |
| after presence | 260 units (520 us) | 430-500 us |
| write 1 | low 10 units (20 us), release, 50 units (100 us) | low 6 us, release, 64 us |
| write 0 | low 80 units (160 us), release | low 60 us, release, 10 us |
| read | low 5 units (10 us), release, 5 units, sample, 50 units | low 6 us, release, sample at 15 us, 55 us |

Bytes go LSB first. The vendor's write-1 low time is longer than the
15 us the sensor allows before it samples; it works because sensors sample
late in practice.

The ioctl starts a conversion, sleeps 10 ms and reads only the first two
scratchpad bytes, without CRC: since a 12-bit conversion takes 750 ms, it
returns the result of the previous conversion (85 degC on the first call
after power-up). Temperature = raw / 16, rounded toward zero, as a 16-bit
integer.

The open driver waits for the conversion it started (on the previous
ioctl or at load), reads all nine bytes with a CRC check (three tries),
then starts the next conversion; only each bit slot runs with interrupts
off.

## MT7601U buffers (mtprealloc)

`mtprealloc.ko` allocates 81 buffers at load time and exports
`void *RTMPQMemAddr(int size, int index, dma_addr_t *dma_addr, int type)`
for `mt7601Usta.ko`, which calls it from `RTMPAllocTxRxRingMemory` instead
of allocating USB buffers itself:

| Type | Index | Buffer size | Slots | mt7601Usta asks for |
|---|---|---|---|---|
| 0..4 | 0..13 | 0x3804 | 0..69 (type x 14 + index) | types 0..3 x index 0..13, size 0x3804 (TX rings) |
| 0x46, 0x47 | ignored | 0xF04 | 70, 71 | size 0xF04, index 0 |
| 0x48..0x4F | ignored | 0x6000 | 72..79 | size 0x6000, index 0 (RX) |
| 0x50 | ignored | 0x400 | 80 | size 0x400, index 0 |

The return value is the buffer's kernel virtual address; `*dma_addr`
receives `virt - 0x80000000`, which is `virt_to_phys()` on this SoC
(PAGE_OFFSET 0x80000000, PHYS_OFFSET 0), and the Wi-Fi driver uses it as
the URB `transfer_dma`. Requests larger than the slot return NULL; an
unknown type returns NULL with `Non-support memory type!!!!`. The vendor
does not bound-check the index for types 0..4 (index 14 of type 4 would
read past the table); the open module does. Allocation is
`GFP_KERNEL | GFP_DMA` (no DMA zone on this kernel, so plain
`GFP_KERNEL`), not zeroed; buffers are freed at unload.
