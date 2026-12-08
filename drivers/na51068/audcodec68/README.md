# open_audcodec68 (NA51068 audio codecs; ours)

AAC-LC and G.711 for the HDAL's audio flow on NA51068, built the way the
vendor's design has it: the flow (`open_kflow_audio`, as the vendor's
`kflow_audio.ko` 1.00.08) codes a job's channels with the functions a
codec module registered for the channel's type (`gm_codec_register()`,
`struct au68_codec_funs`, the setting `struct au68_codec_setting`:
[`include/audioio/au68_codec.h`](../include/audioio/au68_codec.h)). No
codec module ships on the Xiongmai boards; this one registers

| Type | Codec | encode (record) | decode (playback) |
|---|---|---|---|
| 2 | AAC-LC | 16-bit mono PCM to ADTS frames of 1024 samples, samples and frames carried to the channel's next job | ADTS frames, or one raw access unit at the setting's rate, to 16-bit mono |
| 4 | G.711 A-law | one byte a sample | two bytes a byte |
| 5 | G.711 mu-law | as A-law | as A-law |

The law of a G.711 call is the setting's (the vendor flow writes 1 / 3 to
encode, 2 / 4 to decode A-law / mu-law), else the registered type's. The
coding is drivers/common/audcodec through NA51103's codec glue
(`../../na51103/kflow_audio/au_codec_logic.h`); the state is per record
channel (encode) and playback device (decode), allocated at first use and
freed by `enc_destory` / `dec_destory` (the flow calls them when the
channel's record or the device's playback stops) and at unload. ADPCM
(type 3) is not registered.

    insmod open_kflow_audio.ko
    insmod open_audcodec68.ko      # "AAC-LC, G.711 A-law and mu-law registered"

## Files

| File | |
|---|---|
| `au_codec68.c` | the module: registration, per-channel state |
| `au_codec68_logic.h` | host-buildable: the setting to a codec call (`tests/audcodec68_test.c`) |
| `ac68_*.c` | one-line wrappers that build drivers/common/audcodec into this module |

## Tests

- `tests/audcodec68_test.c` (host): the setting's offsets, the G.711 law
  codes, G.711 in place and into another buffer (= `ac_g711_encode`),
  decode SNR, AAC across 320-sample jobs decoded back, the output bound.
- qemu-bench `nt98321` AHB80N04R-MH, open modules, libhdal's `hdal-audio`:
  recordings `-e aac|alaw|ulaw` decoded on the host by ffmpeg (tone
  frequency and SNR), bitstream playback of ffmpeg-made files compared
  with ffmpeg's own decode of them (the model's SSP output files).
