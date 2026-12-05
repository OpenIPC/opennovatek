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

## Board EEPROM (XmE2prom)

What the vendor `XmE2prom.ko` does (same binary on AHB80N04R-MH-V3 and
NBD80N32RA-KL-V3); the open driver is `../XmE2prom`.

### Part and bus

An AT24C08-type EEPROM (1 KiB, 16-byte write pages) at 8-bit address 0xa0
on the GPIO-I2C bus of `open_XmGpioI2c`, pins from the module parameters:
`insmod XmE2prom.ko g_aSCL=2,20 g_aSDA=2,21` (P_GPIO20/21) on both
boards. Without parameters the pins are 0xff,0xff and every access fails.
Bus request: fast timing (`speed` 1), demux control 0x1a000 on both pins,
empty owner strings.

AT24C04/08/16 addressing: one word-address byte on the bus; byte address
bits 10..8 go into bits 3..1 of the device address (0xa0, 0xa2, 0xa4,
0xa6 for the four 256-byte blocks of a 24C08). The vendor masks the
address with 0x7ff (24C16 range) and clamps reads to the device size.

### Writes

The vendor writes the bytes before the first page boundary one at a time
and the rest one page (16 bytes) per transaction, each followed by ACK
polling of the device address (write cycle) with a 20 ms limit, the
polling result ignored. The open driver writes the head as one partial
page too (allowed by the part: a page write may start anywhere in the
page as long as it stays inside it) and fails with -ETIMEDOUT if the
cycle does not end. Writes past the device end are rejected (the vendor
let them wrap).

### Presence check

At load the vendor writes 0xd2 to address 0 and reads it back, then 0xd4
to address 1; the module loads only if both read back. On every boot.
Addresses 0 and 1 therefore always hold d2 d4 on these boards. The open
driver reads them first and only does the write test when they differ.

### What XM stores

`/dev/at24c16` is opened by `libXMcrypto.so` / `libXMcrypto_write.so`
(Sofia's licence/hardware-ID code):

- `CryptoReadAllFormAT24C()` reads the whole 1 KiB: it fills the first 4
  bytes of the buffer with aa 55 a5 5a, issues ioctl 13 (struct with a user
  pointer, len 1024 at 0xa0/0); if the call succeeds and the marker is
  gone the data is taken, otherwise it falls back to ioctl 10 (1 KiB
  inline) and copies the data out.
- `at24c_byte_read()` uses ioctl 8 (one byte).
- `Crypto_Burn_Encrypt()` encrypts the "flash data" block
  (`CryptoEncryptFlashData()`), then for each of the 1024 bytes reads it
  twice until two reads agree and writes it with ioctl 7 if different, then
  reads everything back and compares, up to 4 rounds.

So the EEPROM is one 1 KiB encrypted blob (HWID, OEM information, MAC
activation; see `CryptoBurnHWID*`, `CryptoDirectGetMac*`); bytes 0-1 are
overwritten by the probe signature on every vendor boot.

## LT8619C HDMI receiver and NVP6201 (XmLT8612C)

Vendor `XmLT8612C.ko` (built Oct 20 2022, same on both boards); open
driver `../XmLT8612C`. Not loaded by `/etc/loadpublic`; Sofia opens
`/dev/xmlt8612c` and issues `ioctl(fd, 1)` once ("init /dev/xmlt8612c
ioctl 0x1"). The module name says LT8612C, the code and the chip ID are a
Lontium **LT8619C** (HDMI 1.4 receiver, BT.656/1120/RGB output).

### Pins and bus

| Signal | Pin | Use |
|---|---|---|
| GPIO-I2C SCL | GPIO2_8 (P_GPIO8) | fixed in the module, standard speed, demux 0x1a000, owner `LT8619C_GI2C_SCL` |
| GPIO-I2C SDA | GPIO2_9 (P_GPIO9) | |
| LT8619C reset | Linux GPIO 0x42 = P_GPIO2 (GPIO2_2) | low 5 ms, then high |
| NVP6201 reset | Linux GPIO 0x6c = E_GPIO12 (GPIO3_12) | held low until ioctl 1, then high |

The vendor uses plain `gpio_request()` on both reset lines, labelled
`nvp61xx_rstb`; its error message says "GPIO2_26", which is not the pin it
uses. Addresses (8-bit): LT8619C 0x64, NVP6201 `nvp_I2CADR` (module
parameter, default 0x66). Both chips select a register page by writing it
to register 0xff. The bus pins are those of XmPse's defaults
(GPIO2_8/GPIO2_9): open_XmGpioI2c hands both drivers the same bus and
releases it with the last cancel, so XmLT8612C refusing to load on a board
without an LT8619C leaves XmPse's bus alone (the vendor's XmGpioI2c freed
it on the first cancel).

### Load sequence

1. Both resets low, 5 ms, LT8619C reset high, 5 ms, 10 ms.
2. Page 0x60 registers 0x00/0x01 must read 0x16/0x04 (chip ID). If not the
   vendor logs "ChipID Fail", returns 0 and creates no device; the open
   driver fails the load with -ENODEV.
3. EDID: page 0x80, 0x06 &= ~0x08 (hot plug low); 0x8e=07, 0x8f=00, the 256
   bytes written in one burst at register 0x90; 0x8e=02; 300 ms; 0x06 |=
   0x08. The vendor patches its EDID first: first detailed timing = 1920x1080
   progressive, pixel clock 74.25 MHz, H blank 280 (front 88, sync 44),
   V blank 45 (front 4, sync 5), separate syncs both positive, i.e.
   1080p30, block 0 checksum recomputed. The open driver carries the patched
   EDID (`lt8619c_edid[]`, manufacturer 0x0ed4, name "Lontium semi", CEA
   extension with 2-channel LPCM and an HDMI VSDB, no video data block).
4. HDCP key load: 0xb2=50, 0xa3=77, poll 0xc0 bit 3 every 50 ms up to 6
   times, 0xb2=d0, 0xa3=57.
5. RX init (`lt8619c_rx_init[]`): page 80: 2c |= 30; page 60: 04=f2 83=3f
   80=08 a4=10 (BT.1120 16-bit); page 60: 6f=04 a8=0f 07=ff 96=71 a0=50
   a3=74 a2=29 60=33 6d=00 6e=07; page 60: 0e=fd 0e=ff 0d=fc 0d=ff.
6. I2S 2-channel audio: page 60 4c=00; page 80 5d=c9 08=80.

The module also contains an RX EQ mode table (page 80 23=11 2d/2e/2f=02)
and an EQ coefficient table (0x28/0x29/0x2b/0x1e/0x1f/0x2a/0x24/0x25) that
nothing calls; kept in `lt8619c_eq_unused[]` for reference.

### ioctl 1: input check and output set-up

One pass of Lontium's main loop:

1. Page 80 0x44 bit 3 = TMDS clock. None: clear the state, done.
2. Clock newly seen: page 60 97 &= 3f; page 80 1b=00; page 60: 0e=bf 09=fd
   5 ms 0e=ff 09=ff; 0e=c7 09=0f 10 ms 0e=ff 10 ms 09=8f 10 ms 09=ff 50 ms;
   0e=fd 0e=ff 5 ms.
3. Page 80 0x87 bit 4 = PLL lock, else clear the state, done. 100 ms.
4. 0x13 bit 0 = H-sync stable; when it first becomes stable it must read
   1 eight times in a row, then page 60 0d: (v & f8), (v | 06), (v | 01).
5. If stable, AVI info (page 80): 0x13 bit 1 HDMI/DVI; VIC 0x74 & 7f;
   colour space 0x71 & 60 (00 RGB, 20 YCbCr422, 40 YCbCr444); depth 0x16 &
   f0; colorimetry 0x72 & c0 (40 601, 80 709); extended 0x73 & 70; range
   0x73 & 0c (04 limited, 08 full); pixel repetition 0x75 & 0f. DVI gets
   709/full. Pixel repetition 1: page 60 97 |= 40, page 80 1b=20; 3: 97 =
   (97 & 7f) | 80, 1b=60; else 97 &= 3f, 1b=00. (Right after the stability
   test the vendor read these on page 0x60, apparently by mistake; the open
   driver selects page 0x80.)
6. Page 60 07=fe; colour-space converter 52/53: RGB: limited+601 0a,
   limited+other 2a, full+601 1a, else 3a, 53=00; YCbCr444 02/00; YCbCr422
   00/00.
7. If stable, measured timing on page 60: h_active 22:23, v_active 20[3:0]:21,
   h_total 1e:1f, v_total 1c[3:0]:1d, h_sync 14[3:0]:15, v_sync 13, h back
   porch 18[3:0]:19, v back porch 16, frame counter 10:11:12, polarity 24 bit
   0 (H) / bit 1 (V). Wait for page 80 0x87 bit 5 (up to 4 tries, each
   pulsing page 60 0e bit 1 low for 5 ms).
   Output (page 60): 60 = (60 & c7) | H pol << 5 | V pol << 4 | interlace
   << 3; field inputs (DVI 1920x540 / 1440x240 -> 0x68=17, 1440x288 ->
   0x68=19; HDMI VIC 5,6,7,10,11,20 -> 17; VIC 21,22,25,26 -> 19; other
   HDMI VICs 0x68=00; other DVI sizes leave 0x68) get v_active doubled and
   v_total = 2n+1 (n even) or 2n-1 (n odd). Then 61:62 = h_sync + h_bp,
   63:64 = h_active, 65:66 = h_total, 67 = v_sync + v_bp, 69:6a =
   v_active, 6b:6c = v_total.
8. NVP6201: reset line high, 100 ms, start-up sequence for format 0.

TMDS clock in kHz: page 80 (44 & 7):45:46; audio rate kHz (11 & 3):12.

### NVP6201 start-up (format 0..3, vendor uses 0)

ff=00, 00=01, 01=M, 04=00; ff=01, 0e=00; ff=02 then the page 2 table
(`nvp6201_page2[]`: 00=fe 02=00 04=80 05=00 06=10 0c=04 0d=3f 0e=00
10=eb 11=10 12=f0 13=10 14=01, 15..19=00, 1c..1e=80, 20..34=00, 36=01
37=80 39=00 3c..3e=00 40=01 41=ff 42=80, 48..57=00, 59 5a 5c..5f=00,
60=80 61=80 63=e0 64=19 65=04 66=eb 67=60, 68..6b=00); 3a=11, 01=M (still
page 2); ff=02, 3d=80 5c=52 5d/5e/5f, 1d=b0 1e=b0 37=b0.

| Format | M | 5d | 5e | 5f |
|---|---|---|---|---|
| 0 | f0 | ca | f0 | 2c |
| 1 | f1 | c3 | 7d | c8 |
| 2 | e2 | c5 | f9 | 2c |
| 3 | e3 | cf | e7 | 2c |

What the formats are is not known (no NVP6201 documentation at hand).

## PoE PSE controller (XmPse)

Vendor `XmPse.ko` (AHB80N04R-MH-V3 only); open driver `../XmPse`. Not in
the load scripts of the dumps here; `libXmDvr.so` (`xmdvr_poe_i2c.c`)
uses `/dev/xm_pse` and `/proc/pseinfo` when the product definition names a
PSE chip type (`PseChipType`, else `XmDvr_POE_detectPseChipType()` probes
the device nodes of `g_astPseChipDevTable` with `access()`).

### Bus, pins, detection

GPIO-I2C from module parameters `g_aSCL` (2,8), `g_aSDA` (2,9), standard
speed, demux 0x1a000, owners `Ip808ar_GI2C_SCL/SDA`. Reset `g_aRest`
(1,3 = J_GPIO3): request with demux 0x19000, output low, 100 ms, high,
250 ms, release. `g_addr` (0 = per chip, accepted 0x10..0xee) overrides the
8-bit address, 0xe8 for both chips.

Detection: reset, IP808AR revision (page 1 regs 3-4, big endian) ==
0x808a; else reset, TME7628R register 0x2c == 0xd0; else the load fails.
The vendor reset the chip once more inside its chip init.

### IP808AR registers

Register 0x00 bit 6 selects page 0/1 (readable in both pages). 16-bit
values are big endian (first byte high).

| Page | Reg | Use |
|---|---|---|
| 1 | 0x01 | bits 7:6 system mode: 0 auto, 1 manual (scan0/scan1 straps); other = abnormal |
| 1 | 0x03-04 | hardware revision 0x808a |
| 1 | 0x90+p | port state, bits 4:0 |
| 1 | 0x98+p | port control: bits 1:0 = 1 power on, 0 off; bit 7 written as 1 |
| 0 | 0xa0+2p | current: bits 11:0, 10.2 fixed point mA |
| 0 | 0xb0+2p | voltage drop: bits 11:0, 12.4 fixed point V |
| 0 | 0xc0+2p | temperature: bits 12:0, 9.4 fixed point °C |
| 0 | 0xe0 | main supply voltage: 12.4 fixed point V |
| 0 | 0xe2, 0xe3 | measurement polling: 0xe3 bit 5 enables (0xe2 cleared first) |

Port voltage = supply - drop; the rounding is (frac * 1000 + 8) >> 4.
Configuration: in manual mode enable polling, then write each port's
power state; in auto mode nothing. State class for /proc (vendor table):
0 -> 0; 4..13 -> 1; 15, 16 -> 2; 19 -> 3; others -> 30. State 31 on a
powered port counts as an I2C error (more than 8 -> chip reset); state 0 on
a powered port triggers a reconfiguration. Port power changes are only
accepted in manual mode.

### TME7628R registers

16-bit values little endian.

| Reg | Use |
|---|---|
| 0x14+p | bits 2:0 detection result, bits 7:4 class |
| 0x1c, 0x1d | bit p: classification done, power good |
| 0x1f-20 | 2 bits per port: 0 shutdown, 1 manual, 2 semi-auto, 3 auto |
| 0x21, 0x22, 0x23 | bit p: DC detection, detection, classification enable |
| 0x24 | bit p: ATL mode (B/A), 0x2d: class 4+ enable (both logged only) |
| 0x2c | revision 0xd0 |
| 0x33+4p | current: bits 12:3 x 0.978 mA ((raw & 1ff8) * 1956 >> 4 uA) |
| 0x35+4p | voltage: bits 13:4 x 62.25 mV ((raw & 3ff0) * 1245 / 320 mV) |
| 0xe0+2p | temperature: (raw - 280) / 1.0876 °C, 0 below 280 |

Configuration: all ports to auto (0x1f = ffff) and 0x21/0x22/0x23 = ff
where not already so. Port state (driver numbering): mode 0 -> 0;
detection 0 -> 1, 5 -> 2, 1 -> 3, 2 -> 4, 3 -> 5, 6 -> 6; detection 4 (good)
-> 8 and 7 -> 3 go on to the class: 0 -> 9 (classification disabled) or
10; 7 -> 11; 1..6, 8..11 -> 13; 12..14 -> 12 unless detection was 7;
15 or detection 7 -> 16 (I2C error); 13/16 become 15 (0x1d bit set) or 14
when 0x1c has the port's bit. Class table: 0 -> 0; 2, 8, 10, 11, 13 -> 1;
14, 15 -> 2; 1, 3..7, 9, 12, 16 -> 3. Port actions: off port not in state
0/16 -> shutdown; on port in state 0 -> auto; state 9 / 1 -> set its
classification / detection enable bit.

### Monitor thread, /proc and ioctls

Per round, for each physical port 0..7: read state and measurements,
apply power requests, store, sleep 100 ms; then 1 s. A reset request
(ioctl 0x5005 or too many I2C errors) resets and reconfigures the chip
first, 500 ms (IP808AR) / 1 s (TME7628R).

`/proc/pseinfo`: one line per logical port i (map count lines),
`P:%d S:%d<%d> T:%dmc V:%dmv I:%duA W:%lluuW`, P = i + 1, S = class,
<raw state>, °C x1000, mV, uA, uW (V x I / 1000, 0 unless both positive).
libXmDvr's `Poe_Task` reads it every second with exactly that format.

| ioctl | Struct | Use |
|---|---|---|
| 0xc0185000 `_IOWR('P',0,24)` | `{u32 dev, page, reg; u8 *buf; u32 len (1..4096); u32 rsvd}` | raw read |
| 0x40185001 `_IOW('P',1,24)` | same | raw write |
| 0x40085002 `_IOW('P',2,8)` | `{u32 count; u32 *ports}` | logical -> physical map; libXmDvr sets it at init (default 3,1,7,5,2,0,6,4) |
| 0x801c5003 `_IOR('P',3,28)` | `{u32 year, month, day, hour, min, sec, hw_rev}` | libXmDvr prints "hwRev buildtime" |
| 0x40085004 `_IOW('P',4,8)` | `{u32 logical port; u32 on}` | port power (libXmDvr `POE_portPwrCtrl`) |
| 0x00005005 `_IO('P',5)` | none | chip reset request |

The numbers are the AArch32 vendor module's. The two pointer-carrying
structures are 0x20 and 0x10 bytes LP64 (0xc0205000, 0x40205001,
0x40105002); no AArch64 XmPse exists to compare with, see
[../XmPse/README.md](../XmPse/README.md).
