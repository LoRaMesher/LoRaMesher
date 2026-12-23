/-
  LoRaMesher.Config.Recipes
  The application profiles of the guide and the figures of each. Every
  figure is a kernel-checked evaluation of the model (`decide +kernel`).
-/
import LoRaMesher.Config.Grid

namespace LoRaMesher.Config

/-- All figures of one configuration in one network. `nb` is the number of
    neighbours a node hears. Rows:
    0. slots per superframe, slot ms, superframe ms, active slots, packet
       cap, payload per packet, routing entries per control frame
    1. bytes per day one node can originate, its fair share when every node
       reports through a single relay, total at the sink through one relay
    2. uplink over `h` hops: best, mean, worst, ms
    3. downlink over `h` hops: best, mean, worst, ms
    4. idle leaf at hop `h`: RX, TX, sleep, parts per thousand
    5. relay at hop 1 that fills its data slots: RX, TX, sleep
    6. manager that fills its data slots: RX, TX, sleep
    7. planned duty ppm, duty of a node that fills its slots ppm, target met,
       planned duty within 1 %
    8. dead neighbour detected after ms, manager declared lost after ms -/
def figures (k : Config) (n h nb : Nat) : List (List Nat) :=
  let p := k.plan n h
  let d := k.slots.dataSlots
  [[p.total, k.slotMs, k.sfMs n h, p.active, k.pkt, payloadMax k.pkt, sliceCap k],
   [k.bytesPerDay n h, k.fairBytesPerDay n h 1, k.sinkBytesPerDay n h 1],
   k.upMs n h h, k.downMs n h h,
   k.radioPm n h h nb 0 0 false, k.radioPm n h 1 nb d k.pkt false, k.radioPm n h 0 nb d k.pkt true,
   [k.dutyPpm n h, k.realDutyPpm n h d, (k.targetMet n h).toNat, (k.dutyWithin n h 1 100).toNat],
   [k.neighbourDeadMs n h, k.managerLostMs n h]]

/-- Smallest network size from 2 to 50 at which the configuration stops
    meeting its own duty target (0: never in that range). -/
def firstMiss (k : Config) (h : Nat) : Nat :=
  ((List.range' 2 49).find? fun n => !k.targetMet n h).getD 0

/-! ## The profiles -/

/-- The defaults: SF7, 125 kHz, 2 data slots, 1 %. -/
def dflt : Config := {}

/-- Battery sensor, 20 bytes every 15 minutes: small packets, one data
    slot, superframe stretched to 300 slots. -/
def sensor : Config := { maxPacket := 100, slots := { dataSlots := 1, minSlots := 300 } }
/-- The same without the stretch. -/
def sensorShort : Config := { maxPacket := 100, slots := { dataSlots := 1 } }
/-- The 50-node variant stretched to the 512-slot ceiling. -/
def sensorLong : Config := { maxPacket := 100, slots := { dataSlots := 1, minSlots := 512 } }

/-- Low-delay control: SF7 at 500 kHz, 64-byte packets, one data slot, no
    sleep floor, no minimum size. -/
def control : Config :=
  { radio := { sf := 7, bw := 500 }, maxPacket := 64,
    slots := { dataSlots := 1, sleepNum := 0, minSlots := 1 } }
/-- The same with a 10 % target (only for the 869.40 to 869.65 MHz band). -/
def control10 : Config := { control with slots := { control.slots with dutyDen := 10 } }

/-- Bulk transfer: SF7 at 500 kHz, largest packets, 4 data slots. -/
def bulk : Config := { radio := { sf := 7, bw := 500 }, slots := { dataSlots := 4 } }
def bulk10 : Config := { bulk with slots := { bulk.slots with dutyDen := 10 } }

/-- Long range, sparse: SF12 or SF11 at 125 kHz, one data slot. -/
def longRange : Config := { radio := { sf := 12 }, slots := { dataSlots := 1 } }
def longRange11 : Config := { radio := { sf := 11 }, slots := { dataSlots := 1 } }

/-- Camera trap: SF7 at 250 kHz, largest packets, 4 data slots. -/
def camera : Config := { radio := { sf := 7, bw := 250 }, slots := { dataSlots := 4 } }
/-- The same at 125 kHz, 3 dB more link budget. -/
def cameraRange : Config := { radio := { sf := 7 }, slots := { dataSlots := 4 } }

/-- Mains-powered backbone with battery leaves: the defaults at SF7 or SF8. -/
def backbone : Config := {}
def backbone8 : Config := { radio := { sf := 8 } }

/-! ## Figures (kernel-checked evaluations) -/

theorem fig_dflt_10 : figures dflt 10 3 2 =
    [[198, 500, 99000, 42, 242, 232, 19], [404945, 44993, 404945], [196000, 245250, 294500], [2000, 51250, 100500], [120, 2, 877], [115, 9, 874], [106, 9, 883], [9989, 9989, 1, 1], [990000, 495000]] := by
  decide +kernel

theorem fig_dflt_50 : figures dflt 50 3 4 =
    [[243, 500, 121500, 162, 242, 232, 19], [329955, 6733, 329955], [241000, 301500, 362000], [2000, 62500, 123000], [279, 3, 717], [275, 9, 715], [267, 9, 723], [10000, 9366, 1, 1], [1215000, 607500]] := by
  decide +kernel

theorem fig_sensor_10 : figures sensor 10 3 2 =
    [[300, 300, 90000, 32, 100, 90, 5], [86400, 9600, 86400], [179700, 224550, 269400], [900, 45750, 90600], [72, 1, 925], [69, 3, 926], [63, 3, 932], [4500, 3877, 1, 1], [900000, 450000]] := by
  decide +kernel

theorem fig_sensorShort_10 : figures sensorShort 10 3 2 =
    [[135, 300, 40500, 32, 100, 90, 5], [192000, 21333, 192000], [80700, 100800, 120900], [900, 21000, 41100], [161, 4, 834], [154, 8, 837], [140, 8, 850], [10000, 8617, 1, 1], [405000, 202500]] := by
  decide +kernel

theorem fig_sensorShort_50 : figures sensorShort 50 3 4 =
    [[211, 300, 63300, 112, 100, 90, 5], [122843, 2507, 122843], [126300, 157800, 189300], [900, 32400, 63900], [302, 2, 694], [297, 5, 696], [289, 5, 705], [9968, 5513, 1, 1], [633000, 316500]] := by
  decide +kernel

theorem fig_sensorLong_50 : figures sensorLong 50 3 4 =
    [[512, 300, 153600, 112, 100, 90, 5], [50625, 1033, 50625], [306900, 383550, 460200], [900, 77550, 154200], [124, 1, 874], [122, 2, 875], [119, 2, 878], [4108, 2272, 1, 1], [1536000, 768000]] := by
  decide +kernel

theorem fig_control_5 : figures control 5 2 2 =
    [[47, 150, 7050, 19, 64, 54, 1], [661787, 165446, 661787], [7050, 10500, 13950], [300, 3750, 7200], [317, 4, 678], [295, 8, 695], [255, 8, 736], [9929, 8368, 1, 1], [70500, 35250]] := by
  decide +kernel

theorem fig_control10_5 : figures control10 5 2 2 =
    [[21, 150, 3150, 19, 64, 54, 1], [1481142, 370285, 1481142], [3150, 4650, 6150], [300, 1800, 3300], [709, 9, 280], [662, 18, 319], [571, 18, 409], [22222, 18730, 1, 0], [31500, 15750]] := by
  decide +kernel

theorem fig_control_10 : figures control 10 2 3 =
    [[59, 150, 8850, 29, 64, 54, 1], [527186, 58576, 527186], [8850, 13200, 17550], [300, 4650, 9000], [354, 3, 642], [337, 6, 655], [305, 6, 688], [9943, 6666, 1, 1], [88500, 44250]] := by
  decide +kernel

theorem fig_bulk_5 : figures bulk 5 2 2 =
    [[220, 200, 44000, 34, 255, 245, 5], [1924363, 481090, 1924363], [42800, 64700, 86600], [400, 22300, 44200], [95, 0, 903], [90, 10, 899], [81, 10, 908], [10000, 10000, 1, 1], [440000, 220000]] := by
  decide +kernel

theorem fig_bulk10_5 : figures bulk10 5 2 2 =
    [[49, 200, 9800, 34, 255, 245, 5], [8640000, 2160000, 8640000], [8600, 13400, 18200], [400, 5200, 10000], [427, 4, 568], [406, 44, 548], [367, 44, 587], [44897, 44897, 1, 0], [98000, 49000]] := by
  decide +kernel

theorem fig_longRange_5 : figures longRange 5 2 2 =
    [[247, 2600, 642200, 19, 51, 41, 3], [5516, 1379, 5516], [642200, 962000, 1281800], [5200, 325000, 644800], [58, 5, 935], [54, 9, 936], [48, 9, 941], [9989, 9478, 1, 1], [6422000, 3211000]] := by
  decide +kernel

theorem fig_longRange11_5 : figures longRange11 5 2 2 =
    [[233, 1450, 337850, 19, 51, 41, 3], [10485, 2621, 10485], [337850, 506050, 674250], [2900, 171100, 339300], [62, 5, 932], [57, 9, 932], [51, 9, 939], [9977, 9492, 1, 1], [3378500, 1689250]] := by
  decide +kernel

theorem fig_longRange_10 : figures longRange 10 3 2 =
    [[310, 2600, 806000, 32, 51, 41, 3], [4395, 488, 4395], [1609400, 2011100, 2412800], [7800, 409500, 811200], [69, 4, 926], [65, 7, 926], [61, 7, 931], [9991, 7552, 1, 1], [8060000, 4030000]] := by
  decide +kernel

theorem fig_camera_10 : figures camera 10 5 3 =
    [[305, 300, 91500, 68, 255, 245, 14], [925377, 102819, 925377], [360600, 406200, 451800], [4200, 49800, 95400], [117, 1, 881], [114, 10, 875], [108, 10, 881], [10000, 10000, 1, 1], [915000, 457500]] := by
  decide +kernel

theorem fig_cameraRange_10 : figures cameraRange 10 5 3 =
    [[350, 500, 175000, 68, 242, 232, 19], [458166, 50907, 458166], [691000, 778250, 865500], [7000, 94250, 181500], [102, 1, 896], [99, 9, 890], [94, 9, 895], [9982, 9982, 1, 1], [1750000, 875000]] := by
  decide +kernel

theorem fig_camera_10_h3 : figures camera 10 3 3 =
    [[305, 300, 91500, 62, 255, 245, 14], [925377, 102819, 925377], [180000, 225600, 271200], [1800, 47400, 93000], [104, 1, 894], [101, 10, 888], [95, 10, 894], [10000, 10000, 1, 1], [915000, 457500]] := by
  decide +kernel

theorem fig_backbone_25 : figures backbone 25 3 4 =
    [[242, 500, 121000, 87, 242, 232, 19], [331319, 13804, 331319], [240000, 300250, 360500], [2000, 62250, 122500], [177, 3, 819], [173, 9, 817], [165, 9, 825], [9991, 9404, 1, 1], [1210000, 605000]] := by
  decide +kernel

theorem fig_backbone8_25 : figures backbone8 25 3 4 =
    [[267, 800, 213600, 87, 242, 232, 21], [187685, 7820, 187685], [424000, 530400, 636800], [3200, 109600, 216000], [160, 3, 836], [156, 9, 833], [149, 9, 840], [9981, 9644, 1, 1], [2136000, 1068000]] := by
  decide +kernel

/-- None of the profiles stops meeting its duty target between 2 and 50
    nodes at the depth it is given for. -/
theorem profiles_meet_target_up_to_50 :
    [firstMiss dflt 3, firstMiss sensor 3, firstMiss sensorShort 3, firstMiss control 2,
     firstMiss control10 2, firstMiss bulk 2, firstMiss longRange 2, firstMiss longRange11 2,
     firstMiss camera 5, firstMiss cameraRange 5, firstMiss backbone8 3]
    = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0] := by
  decide +kernel

/-- Sources (the relay included) one relay can carry when each produces one
    packet every `periodMs`: `d * periodMs / superframe`. -/
def relayCarries (k : Config) (n h periodMs : Nat) : Nat :=
  k.slots.dataSlots * periodMs / k.sfMs n h

/-- One packet every 15 minutes: a relay carries 10 sources with `sensor`
    in a 10-node network, 14 with `sensorShort` and 5 with `sensorLong` in a
    50-node network, 18 with the defaults in a 10-node network. -/
theorem sensor_relay_limits :
    [relayCarries sensor 10 3 900000, relayCarries sensorShort 50 3 900000,
     relayCarries sensorLong 50 3 900000, relayCarries dflt 10 3 900000] = [10, 14, 5, 18] := by
  decide +kernel

/-- Packets and superframes one 4000-byte thumbnail needs with `camera`
    (245 bytes per packet, 4 packets per superframe) and with
    `cameraRange` (232 bytes). -/
theorem camera_event :
    [ceilDiv 4000 245, ceilDiv (ceilDiv 4000 245) 4, ceilDiv 4000 232,
     ceilDiv (ceilDiv 4000 232) 4] = [17, 5, 18, 5] := by
  decide

end LoRaMesher.Config
