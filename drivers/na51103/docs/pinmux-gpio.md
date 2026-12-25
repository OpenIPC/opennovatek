# NA51103 pinmux, pads and GPIO numbering (Xiongmai view)

What open_XmDemux / open_XmGpio need from the NA51103 TOP and PAD blocks,
worked out from the vendor modules (XmDemux.ko, XmGpio.ko and the XM
helpers in the vendor 4.19 kernel) and checked against the 5.10 NS02501 SDK
headers (`plat-na51103_a32/top_reg.h`, `pad.h`, `top.h`, `nvt-gpio.h`).

## XM GPIO names and Linux GPIO numbers

Xiongmai names a pin `GPIO<group>_<num>` where `<group>` is an index, not
the Novatek letter. User space (libXmDvr, `XmGpio setlow 3 15` in rcS)
passes the same index/number pair. The Linux GPIO number is
`base + num`; the bases are the same in XmGpio.ko's own table on 4.19 and
in 5.10's `nvt-gpio.h` (`C_GPIO(n) = n`, `J_GPIO(n) = 0x20 + n`, ...;
gpio-nvt registers a single chip at base 0 with 196 lines).

| XM group | Letter | Pins | Linux GPIO | PAD_PIN (pull) n | PAD_DS (drive) n | TOP GPIO-select |
|---|---|---|---|---|---|---|
| 0 | C | 0..7   | 0x00 + n (0..7)     | 0x000 + 2n | 0x280 + 4n | 0xa0 bit n |
| 1 | J | 0..4   | 0x20 + n (32..36)   | 0x020 + 2n | 0x2c0 + 4n | 0xa4 bit n |
| 2 | P | 0..31  | 0x40 + n (64..95)   | 0x040 + 2n | 0x300 + 4n | 0xa8 bit n |
| 3 | E | 0..15  | 0x60 + n (96..111)  | 0x100 + 2n | 0x480 + 4n | 0xb0 bit n |
| 4 | D | 0..9   | 0x80 + n (128..137) | 0x0c0 + 2n | 0x400 + 4n | 0xb4 bit n |
| 5 | S | 0..35  | 0xa0 + n (160..195) | 0x140 + 2n | 0x500 + 4n | 0xc0 bit n (n < 32), 0xc4 bit n-32 |

Note the group order C, J, P, **E, D**, S: index 3 is E and 4 is D, while
the PAD ids are laid out C, J, P, D, E, S. Example: `GPIO3_15` = E_GPIO15 =
Linux GPIO 111 (the pin rcS drives low at boot).

The B group (TOP 0xe0, Linux numbers not assigned in 5.10) has no XM name.

The table is `include/xm/xm_pins.h`; `XmDemux/xm_demux_hw.c` and
`XmGpio/xm_gpio_main.c` check it against the SDK headers at build time
(`BUILD_BUG_ON`).

## TOP GPIO-select registers (TOP base 0xf0010000)

One bit per pin, 1 = GPIO, 0 = the pin's function (`TOP_REG<x>GPIO<k>_OFS`
in `top_reg.h`). The vendor kernel exported `xm_demux_gpio_set/get(letter,
pin, val)` which did a spinlocked read-modify-write of bit `pin % 32` in
register `base(letter) + 4 * (pin / 32)` with C 0xa0, J 0xa4, P 0xa8,
E 0xb0, D 0xb4, S 0xc0, B 0xe0. 5.10 has no per-pin API for this, so
open_XmDemux maps TOP itself (from the `nvt,nvt_top` DT node, first reg;
fallback 0xf0010000) without requesting the region, which the pinctrl
driver owns, and only ever sets bits.

## Function groups

`<FUNC>:<cfg>|<cfg>` names go to `nvt_pinmux_update()` with a one-entry
`PIN_GROUP_CONFIG {pin_function, config}` (the vendor's
`xm_demux_others_set()`), and are read back with `nvt_pinmux_capture()`.
The function index is the position in this list, which equals `PIN_FUNC_*`
in `top.h`:

| 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| UART | I2C | SDIO | SPI | EXTCLK | SSP | LCD | REMOTE | VCAP | ETH | MISC | PWM | VCAPINT |

`config` is the `PIN_<FUNC>_CFG_*` value (e.g. `PIN_UART_CFG_CH_1ST_PINMUX
= 0x1`). It replaces the whole configuration of that group, and
`nvt_pinmux_update()` panics the kernel if the result conflicts with
another group's pins (`nvt_pinmux_show_conflict()`), as on the vendor kernel.

## Pad pull and drive

`pad_set_pull_updown(PAD_PIN, PAD_PULL)` with PAD_NONE 0, PAD_PULLDOWN 1,
PAD_PULLUP 2, PAD_KEEPER 3 (2 bits per pin), and
`pad_set_drivingsink(PAD_DS, level)` with level 0..7 (4 bits per pin;
NA51103 implements LEVEL_0..3 = 4/8/12/16 mA). Both are exported by the
5.10 pinctrl driver (`na51103_pad_host.c`) and called directly.

The XM control mask (`XM_DEMUX_CTRL_*`, the bits above the pin number in
libXmDvr's arguments; names from libXmDvr's `XmDemuxCtrl` table):

| Bits | libXmDvr name | Effect |
|---|---|---|
| 8..11 | – | 1..8: drive level 0..7; 0 or 9..15: unchanged |
| 12 | `up` | pull-up |
| 13 | `updis` | keeper (overrides `up`) |
| 14 | `down` | pull-down, written after the bit 12/13 step |
| 15 | `downdis` | keeper (overrides `down`) |
| 16 | `fast` | slew rate: not available on NA51103, ignored |
| 17 | `slow` | ignored |

The "dis" bits select PAD_KEEPER rather than PAD_NONE: that is what the
vendor module wrote (it looks the value up by the name "keeper"). Kernel
users pass e.g. 0x19000 (XmPse reset/I2C pins: up | downdis | fast), which
therefore ends as keeper; kept for identical pad state.

`XM_DEMUX_GET_INFO` reports a GPIO's state in another encoding: bit 0 =
GPIO mode, bits 4..7 = raw drive level, bit 8 = pull-up, bit 9 = pull-down.
