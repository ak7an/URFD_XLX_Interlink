# Native YSF DN data preservation

Set `[YSF] NativeVD2Preservation = true` to preserve native DN/VD Mode 2 data
on local YSF voice forwarding. The option is independent of
`NativeGMForwarding`, defaults to `false`, and accepts only `true` or `false`.

Each native communications packet supplies its original FICH frame number and
frame total, network frame counter, and ten decoded data bytes. The data bytes
are carried with the first of the packet's five voice subframes through local
packet copies and transcoder updates. The output assembler requires all five
subframes in order, from one stream generation and one network frame. A local
generation tag prevents delayed transcoder replies from an earlier transmission
at the same endpoint from entering a new one. Headers and matching terminators
reset assembly state. Data from interlinks and non-YSF sources continues
to use the existing synthetic output.

When the VD2 CRC is invalid, the voice remains eligible for forwarding. The
output keeps the native frame number and frame total but encodes ten spaces in
the data channel. Invalid bytes are discarded, so earlier data and synthetic
GPS bytes cannot be presented as a native position. This is a deliberate
erasure policy; no GPS interpretation is performed. The native radio ID and
GPS continuation are preserved as opaque data whenever their CRC is valid.

The current local metadata does not cross URF or XLX interlinks. Laboratory RF
validation with an FT5DR and FT991A confirmed bidirectional native DN position
and audio, persistent distance displays, native GM coexistence, and blank data
after invalid incoming VD2 CRCs. In the native retest capture, all 219 paired
communications frames with valid CRCs had identical decoded data before and
after forwarding; two invalid incoming frames had blank outgoing data. The
disabled-mode capture confirmed the legacy synthetic FT=6 behavior. Live
multimode transcoding and RF late-entry behavior remain to be validated.
