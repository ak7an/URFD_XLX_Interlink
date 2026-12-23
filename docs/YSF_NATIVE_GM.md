# Native YSF GM development

## Phase 1D laboratory result

Live RF validation with a Yaesu FT-991A, Pi-Star hotspot, and isolated
laboratory reflector detected 13 valid native GM presence bursts. Normal DN
voice streams opened and closed, WIRES-X commands continued to work, and GM
detection resumed after PTT. Diagnostics identified the radio, hotspot, and
module. No GM burst opened a voice stream. The setup operated without a
transcoder. The private laboratory log is kept outside this repository.

## Phase 2 arbitration

The YSF observer validates both supported native GM formats, including FICH,
data payload CRCs, packet order, source identifiers, expiry, and the
128-endpoint pending limit. It attempts a module reservation after the final
validated command frame. Each pending burst retains byte-for-byte copies of
its original YSFD packets, bounded at four or five packets per endpoint.
The reservation lasts only until the terminator, invalidation, one-second
expiry, protocol close, or a voice stream opening on the module. A second GM
burst cannot reserve the same module; another module is independent. Rejected
bursts are dropped, with no delayed-delivery queue.

The reflector obtains the client list lock before reading module stream
state. Stream open and close now change `CPacketStream::IsOpen()` under that
same lock. `IsStreaming()` takes the lock itself and reports missing modules
as busy; callers already holding the client lock must use the stream state
directly. A successful voice open preempts the GM reservation. Reservation
tokens prevent an expired or preempted burst from releasing a newer one. Each
reservation holds a weak reference to its originating client, so disconnect
and reconnect at the same endpoint cannot inherit eligibility. A new request
clears a reservation whose source disconnected or changed modules. No client
reference is retained for a destination.

Eligibility checks the source endpoint, YSF protocol, live linked client,
hotspot callsign, valid radio callsign, module, and gatekeeper link and
transmit permissions. Completion repeats those checks and requires the
module to remain free of voice. The destination selection snapshot contains
only live, gatekeeper-authorized YSF clients linked to that module, excluding
the originating endpoint. The snapshot is discarded immediately. Future
forwarding work must keep arbitration ownership and revalidate destinations
at send time; this phase transmits no GM packets.

Synthetic regression tests and the Phase 1 synthetic fixtures run with
`tests/run_ysf_native_gm_tests.sh`. The build uses `make -C reflector DHT=false`
and treats compiler warnings as errors. Live laboratory validation is the
next step for arbitration behavior; packet forwarding is outside Phase 2.

## Phase 2B extended FT5DR format

Phase 2A laboratory testing delivered normal DN voice between two Yaesu radios
through separate Pi-Star hotspots and the isolated reflector without
transcoding. The FT-991A GM observer continued to work. FT5DR testing also
revealed an extended native DATA_FR format:

| Observed format | FT | Packets | Sequence bytes | Communication FN | Signature |
| --- | ---: | ---: | --- | --- | --- |
| Gc_ | 1 | 4 | `00 02 04 07` | 0, 1 | `47 63 5F` |
| Gd_ | 2 | 5 | `00 02 04 06 09` | 0, 1, 2 | `47 64 5F` |

The application checksum for the observed FT5DR format is the unsigned sum
modulo 256 of all 20 decoded bytes of FN=1 DATA2 followed by the first five
decoded bytes of FN=2 DATA1. FN=2 DATA1 byte 4 is the `03` marker; byte 5
contains that sum. This rule matched all three complete RF bursts and the
fourth burst through its FN=2 packet. A checksum over FN=1 DATA2 alone did
not match. All 19 captured packets had valid FICH; all communication payload
CRCs passed. Every observed FN=2 packet had zero bytes in DATA1 positions
6–19 and all of DATA2, which the recognizer requires. The exact application
payload meaning remains unknown and may include position information.

The genuine RF capture and its decoded identifiers remain outside the
repository. Because the capture contains radio and hotspot identifiers and
may encode precise coordinates, repository tests construct synthetic packets
and regenerate both payload CRCs and application checksums. No coordinate
translation is implemented.

## Phase 3 native forwarding

`[YSF] NativeGMForwarding = false` is optional and defaults to false when
omitted. The observer and its diagnostics run regardless of this setting.
When enabled, a complete validated Gc_ or Gd_ burst is scheduled using its
original 155-byte YSFD packets. Packet bytes, order, and sequence numbers are
unchanged. The YSF UDP socket sends directly to eligible YSF clients on the
source module; the normal voice reconstruction and transcoder paths are not
used. The originating endpoint is excluded, including when another hotspot
uses the same radio callsign.

The scheduler holds at most one forwarding job per module, with no waiting
queue. It sends the first packet at the next protocol task opportunity and
uses `steady_clock` deadlines 100 ms apart for later packets. A job expires
after one second, and a packet more than 150 ms late cancels the remainder.
The existing 128 pending observation limit applies before scheduling. No
protocol thread sleeps to pace GM. The client lock protects each packet's
eligibility check and UDP sends; it is released before the next deadline.
Initial recipients are retained as weak client identities. Each packet
rechecks that each recipient is still connected, linked to the module, and
permitted; a replacement client at the same endpoint cannot inherit a
partial burst.
Voice stream opening preempts the module reservation, so later GM packets
are canceled and never resumed. No replacement terminator is generated;
destination hotspot behavior after a partial burst needs live validation.

The observer processes every incoming packet, including possible echoes. A
completed burst is excluded from forwarding only when all original packets
match a complete burst sent to that endpoint and its header arrived during
that burst's delivery. Identical headers or terminators alone cannot
trigger suppression. A new burst beginning after delivery is eligible even
if its bytes are identical. The cache holds at most 2048 complete
endpoint-and-burst entries for one second. Delayed echoes arriving after
delivery or entries evicted under heavy fanout remain a possible loop source
and need laboratory observation. A fully identical independent burst that
overlaps delivery cannot be distinguished from an echo without changing the
wire format; this ambiguity also needs laboratory observation.

## Phase 3 live RF validation — December 22, 2026

The following are **live laboratory observations**, using a private reflector,
two independent Pi-Star hotspots, a Yaesu FT-991A, and a Yaesu FT5DR. Native
GM forwarding required no transcoder and no hotspot or radio firmware changes.
Both radios recognized the remote GM participant, displayed GPS distance in
both directions, and delivered clear bidirectional DN voice with GM enabled.
GM resumed automatically after PTT release. No persistent hotspot TX lockup
or GM feedback loop was observed during this test.

Packet capture analysis found 112 YSFD packets: 56 incoming and 56 outgoing.
All 56 outgoing packets matched incoming payloads byte for byte, with zero
unmatched outgoing packets and zero unexpected packet lengths. This is 100%
payload preservation for the captured sample. There were 36 packets from the
FT-991A side to the FT5DR side and 20 in the reverse direction. Measured
forwarding latency ranged from 286.7 ms to 424.3 ms, averaging 337.7 ms;
outgoing packet spacing was approximately 100 ms. Private captures and logs
remain outside the repository.

On the tested FT5DR, disabling GPS produced Gc_ four-packet bursts. With GPS
enabled but satellites still being acquired, it continued to use Gc_. With a
valid satellite fix, it used Gd_ five-packet bursts. The radio changed format
automatically without reflector changes. These observations associate the
formats with GPS availability on this FT5DR; they do not establish behavior
for all Yaesu radios.

The FT-991A initially displayed a remote distance of 0.8 miles west. A
comparison of the reported positions explained the discrepancy. After its
manually entered position was corrected, both radios displayed 0.0 miles.
URFD preserved the native position data without decoding or reconstructing
coordinates. The actual GPS coordinate encoding remains undecoded.

## Validation scope and remaining work

Deterministic synthetic tests cover packet bytes and order, pacing, module
arbitration, voice preemption and cancellation, client disconnects and
relinking, permission changes, stale-job expiry, shutdown, and narrow echo
suppression. These are **software results**. Live RF testing confirmed voice
operation and GM recovery but did not conclusively capture voice arriving
midway through an already-forwarding GM burst. Receiving hotspot behavior
after such a partial burst remains unknown. Geographically separated RF
testing is also pending. Later work can investigate broader radio
compatibility and partial-burst recovery; this phase does not decode GPS,
forward across modes or interlinks, or use transcoding.
