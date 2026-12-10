# ITCH 5.0 message reference (handled types)

Extracted from `NQTVITCHspecification.pdf` (Nasdaq TotalView-ITCH 5.0), sections 1.1 to 1.4.5.
**The PDF is the source of truth.** Re-check any row you are about to rely on.

## Conventions

- Integers are big-endian and unsigned. Alpha fields are ASCII, left-justified, space-padded.
- Price(4) is a 4-byte integer with 4 implied decimal places (max 200,000.0000).
- Timestamp is 6 bytes, nanoseconds since midnight.
- Offsets below start at the **message type byte = offset 0**. In the sample files each message is
  preceded by a **2-byte big-endian length** that is *not* part of the offsets or the "Total" lengths.

## Common header (every message)

| Field | Offset | Len |
| --- | --- | --- |
| Message Type | 0 | 1 |
| Stock Locate | 1 | 2 |
| Tracking Number | 3 | 2 |
| Timestamp | 5 | 6 |

## Per-type bodies (offsets continue from 11)

| Type | Name | Total | Fields after the header (name @offset, length) |
| --- | --- | --- | --- |
| S | System Event | 12 | Event Code @11, 1 |
| R | Stock Directory | 39 | Stock @11, 8 · Market Category @19, 1 · Financial Status @20, 1 · Round Lot Size @21, 4 · Round Lots Only @25, 1 · Issue Classification @26, 1 · Issue Sub-Type @27, 2 · Authenticity @29, 1 · Short Sale Threshold @30, 1 · IPO Flag @31, 1 · LULD Reference @32, 1 · ETP Flag @33, 1 · ETP Leverage @34, 4 · Inverse Indicator @38, 1 |
| A | Add Order (no MPID) | 36 | Order Ref @11, 8 · Buy/Sell @19, 1 · Shares @20, 4 · Stock @24, 8 · Price @32, 4 |
| F | Add Order (MPID) | 40 | Same as A, plus Attribution @36, 4 |
| E | Order Executed | 31 | Order Ref @11, 8 · Executed Shares @19, 4 · Match Number @23, 8 |
| C | Order Executed w/ Price | 36 | Same as E, plus Printable @31, 1 · Execution Price @32, 4 |
| X | Order Cancel (partial) | 23 | Order Ref @11, 8 · Cancelled Shares @19, 4 |
| D | Order Delete | 19 | Order Ref @11, 8 |
| U | Order Replace | 35 | Original Ref @11, 8 · New Ref @19, 8 · Shares @27, 4 · Price @31, 4 |

Totals are computed as last offset + last length. The R offsets were cross-checked against the spec text,
and the total of 39 matches the 0x27 length prefix seen in the sample file.

## Semantics worth remembering

- Modify messages (E, C, X) are **cumulative**: subtract from the order's remaining shares. At zero the order is dead.
- E and C reduce the order, but the **price level** to reduce is the order's *resting* price, not C's execution price.
- U carries no side or symbol. Retain side, locate and stock from the original order.
- U's new ref replaces the old ref for all later messages.
- Stock Locate is a per-day small integer that identifies the symbol. `R` messages build the locate-to-symbol map.
- System event `O` is the first message of the day, and `C` is the last.

## Skipped types (use the length prefix)

H (trading action), Y (Reg SHO), L (MPID position), V/W (circuit breaker), K (IPO quoting),
J (LULD collar), h (operational halt), P (trade, non-cross), Q (cross trade), B (broken trade),
I (NOII), N (RPII), O (direct listing price discovery).

Note: P (non-cross trades) does not change displayed book state, so skipping it is correct for book reconstruction.
