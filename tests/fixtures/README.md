# Native YSF GM synthetic fixtures

These fixtures contain synthetic, correctly encoded YSFD packets. Each nonblank
line is one 155-byte packet encoded as 310 hexadecimal characters. The radio
and hotspot identities are synthetic. No packet is from an RF capture.

- `ysf-gm-single.hex`: one complete four-packet Gc_ burst. Expected result:
  one diagnostic and no pending observer state.
- `ysf-gm-complete.hex`: four complete bursts (16 packets). Expected result:
  four diagnostics and no pending observer state.
- `ysf-gm-captured.hex`: four complete bursts followed by the first three
  packets of a fifth burst (19 packets). Expected result: four diagnostics;
  the incomplete fifth burst remains pending after replay and is cleared by
  observer expiration. The filename is retained for runner compatibility;
  its contents are synthetic.
