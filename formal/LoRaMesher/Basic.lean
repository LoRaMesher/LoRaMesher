/-
  LoRaMesher.Basic
  Shared conventions of the LoRaMesher model. Node addresses are 16 bits, as
  in the firmware (`AddressType = uint16_t`).
-/

namespace LoRaMesher

/-- Node address, `AddressType` in the firmware. -/
abbrev Addr := UInt16

end LoRaMesher
