/-
  LoRaMesher.Config.Radio
  The radio knobs of the configuration study: spreading factor, bandwidth,
  coding rate and maximum packet size, and what they fix: time on air, the
  per-SF packet cap, the slot duration and a relative range proxy.

  C++ read: pull request 161 (`feat/slot-config`, c60c4b1). These functions
  are the same on `main` (6f8ef0a).
-/
import LoRaMesher.Election.Numbers

namespace LoRaMesher.Config

open LoRaMesher.Timing

/-- The radio settings that change airtime. `bw` in whole kHz (125, 250, 500),
    `cr` is the coding rate denominator 5..8 (radio_configuration.hpp:44-49:
    defaults SF7, 125 kHz, 4/5, preamble 8, CRC on). -/
structure Radio where
  sf : Nat := 7
  bw : Nat := 125
  cr : Nat := 5
  deriving DecidableEq, Repr

/-- `RadioLibRadio::getTimeOnAir`: the formula of `lora_airtime.hpp:43-78`
    with preamble 8, CRC on, explicit header, LDRO as `ShouldEnableLdro`. -/
def toa (r : Radio) (payload : Nat) : Nat :=
  calculateTimeOnAirMs r.sf r.bw r.cr payload 8 true true (shouldEnableLdro r.sf r.bw)

-- mirrors: src/types/configurations/radio_configuration.cpp::RadioConfig::GetMaxPacketSizeForSf
/-- radio_configuration.cpp:125-159, `RadioConfig::GetMaxPacketSizeForSf`:
    242 / 115 / 51 bytes at 125 kHz, doubled at 250 kHz, four times at
    500 kHz, capped at 255. -/
def sfPacketCap (sf bw : Nat) : Nat :=
  let base := if sf = 7 ∨ sf = 8 then 242 else if sf = 9 then 115 else 51
  let scaled := if bw ≥ 500 then base * 4 else if bw ≥ 250 then base * 2 else base
  max (min scaled 255) 1

/-- protocol_configuration.hpp:332-336, `ApplySfDerivedDefaults`:
    `max_packet_size = min(max_packet_size, cap)`. `requested` is the value
    given to `setMaxPacketSize` (255 when it was never called). -/
def effPacket (r : Radio) (requested : Nat) : Nat := min requested (sfPacketCap r.sf r.bw)

/-- network_service.cpp:1757-1771, `CalculateMinSlotDuration`:
    time on air of the largest packet plus the guard plus 50 ms, rounded up
    to 50 ms. A zero time on air gives `DEFAULT_SLOT_DURATION_MS` (1000). -/
def slotMs (r : Radio) (pkt guard : Nat) : Nat :=
  if toa r pkt = 0 then 1000 else ((toa r pkt + guard + 50 + 49) / 50) * 50

/-- RANGE PROXY, an estimate and not firmware code. Receiver sensitivity
    improves about 2.5 dB per spreading factor step and worsens about 3 dB
    per doubling of the bandwidth (Semtech SX1276 data sheet: SNR limit
    -7.5 dB at SF7 down to -20 dB at SF12, noise floor 10 log10(BW)). The
    value is tenths of a dB of link budget gained over SF7 at 125 kHz. The
    coding rate and the antenna are left out. -/
def rangeProxy (r : Radio) : Int :=
  25 * ((r.sf : Int) - 7) - (if r.bw ≥ 500 then 60 else if r.bw ≥ 250 then 30 else 0)

/-! ## Checked against `Election/Numbers.lean` (main, 125 kHz, 4/5) -/

theorem toa_matches_numbers :
    ∀ sf ∈ [7, 8, 9, 10, 11, 12], ∀ pl ∈ [10, 20, 51, 115, 242, 255],
      toa { sf := sf } pl = Election.toa sf pl := by
  decide +kernel

theorem cap_matches_numbers :
    ∀ sf ∈ [7, 8, 9, 10, 11, 12], sfPacketCap sf 125 = Election.maxPacket sf := by
  decide

theorem slot_matches_numbers :
    ∀ sf ∈ [7, 8, 9, 10, 11, 12],
      slotMs { sf := sf } (effPacket { sf := sf } 255) 50 = Election.slotMs sf := by
  decide +kernel

/-- Packet cap in bytes, rows SF7..SF12, columns 125 / 250 / 500 kHz. -/
theorem cap_table :
    ([7, 8, 9, 10, 11, 12].map fun sf => [125, 250, 500].map fun bw => sfPacketCap sf bw)
    = [[242, 255, 255], [242, 255, 255], [115, 230, 255],
       [51, 102, 204], [51, 102, 204], [51, 102, 204]] := by
  decide

/-- Time on air of the largest packet, ms, rows SF7..SF12, columns
    125 / 250 / 500 kHz, coding rate 4/5. -/
def maxToaTable : List (List Nat) :=
  [7, 8, 9, 10, 11, 12].map fun sf => [125, 250, 500].map fun bw =>
    toa { sf := sf, bw := bw } (sfPacketCap sf bw)

/-- Slot duration with the default guard of 50 ms, same rows and columns. -/
def slotTable : List (List Nat) :=
  [7, 8, 9, 10, 11, 12].map fun sf => [125, 250, 500].map fun bw =>
    slotMs { sf := sf, bw := bw } (sfPacketCap sf bw) 50

end LoRaMesher.Config
