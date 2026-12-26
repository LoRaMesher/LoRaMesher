# How mesh and TDMA networks find each other and merge: literature survey

Date: 2026-12-24. Scope: how two independently formed wireless networks detect each other and merge, and how a network forms fast when several nodes start at once. The target is a LoRa mesh with one coordinator per network, a TDMA superframe announced by relayed sync beacons, a slot table derived from join order, distance-vector routing, a 16-bit network identifier, one channel and one spreading factor per network, a 1% duty cycle, sleeping battery nodes, frames of 51 to 242 bytes and superframes from about 100 seconds to more than 15 minutes.

## How to read this report

Every mechanism below comes from a page that was opened during this survey. Each section ends with a "Source quality" line that says what was read in full, what was read only as an abstract, and what could not be opened. Statements marked "Inference" are my own reasoning for the LoRa case and have no source.

Sources that could not be read and are therefore used only where flagged:

- The IEEE 802.11, IEEE 802.15.4, Zigbee and Thread specifications themselves (paywalled or members only). Vendor documentation, RFCs, reference source code and papers were used in their place.
- Malpani, Welch and Vaidya (the PDF opened but its text layer is unreadable). Its claims are taken from the search index extract of the abstract and from a later paper that describes it.
- The original firefly paper by Werner-Allen and others, the BATMAN OGM page, the Petersen and Carlsen comparison of WirelessHART and ISA100.11a, the Spread toolkit papers, LoRaBlink, and the full text of the Synchronous LoRa Mesh paper.
- No measured study of Thread formation time with many nodes starting at once was found.

## Summary table

| System | Detection | Decision rule | Execution | Cost | Lesson for us |
|---|---|---|---|---|---|
| Thread | Routers put Leader Data (partition ID, weighting) in periodic MLE Advertisements. A router that hears a different partition ID starts the comparison. | Total order: a non-singleton partition beats a singleton, then higher leader weighting, then higher partition ID. | The border router reattaches as a child of the better partition and then asks for a router role again. The switch spreads hop by hop through the losing partition. | Always-on routers pay nothing extra to detect. The loser pays a full reattach per router. Leader loss takes 120 s to notice. | Put a total order in every sync beacon. Make a lone node always yield. Add a minimum link margin before merging. |
| Zigbee | Any device that sees a beacon with its own 16-bit PAN ID and a different 64-bit extended PAN ID reports a conflict. | No merge. The network manager picks a new PAN ID for its own network. | Broadcast network update with an update counter (nwkUpdateId). | Conflicts show up mostly during scans. Sleeping or unreachable devices miss the update and are stranded. | A 16-bit identifier needs a longer backup identifier. An identifier change must be announced with a counter and a delay. |
| Bluetooth Mesh | Secure Network beacons carry the IV Index. | Higher IV Index wins, bounded (more than +42 is ignored). | IV Index Recovery adopts the beacon value. At most one recovery per 192 hours. | One beacon listen. A node away longer than 48 weeks must be provisioned again. | Bound and rate-limit any "adopt the higher value" rule. |
| Bluetooth scatternets (BlueTrees, BlueStars) | Nodes alternate at random between inquiry and inquiry scan to meet each other. | Weight order: the node with the largest weight among its neighbours starts ("pecking order"). | Bigger neighbours decide first and tell smaller ones. Masters then interconnect through gateways. | Device discovery dominates the total time. Dense networks stay partly undiscovered after the discovery phase. | Discovery is the expensive part. Decide by a local weight order to avoid deadlock. |
| IEEE 802.15.4 TSCH and 6TiSCH | Enhanced Beacons carry the ASN and a Join Metric. A new node listens until it hears beacons. | Join the neighbour with the lowest Join Priority (derived from RPL rank). Discrimination between networks is out of scope in RFC 8180. | Synchronise to a time source neighbour, then join the routing structure. | Scan time grows with the beacon period and the channel count. RFC 8180 suggests listening up to 180 s. | A join priority in the beacon gives loop-free time distribution. Two roots without a common clock are expected to be bridged by a backbone. |
| RPL (routing layer of 6TiSCH) | DIO messages carry DODAG ID, version, rank, grounded flag and preference. | Prefer grounded over floating, then administrative preference, then the objective function. | A node may move at any time. It poisons its old routes by advertising infinite rank and keeps forwarding on the old DODAG until it announces the new one. | Trickle timers keep the idle cost low and reset on inconsistency. | A detached subtree forms a "floating" network that is marked as inferior and dissolves into a grounded one on contact. |
| IEEE 802.15.4 DSME | Beacon scan. Each coordinator advertises a bitmap of occupied beacon slots. | First claim wins. A neighbour that sees a clash sends a beacon collision notification. | Beacon allocation notification, then rejection if needed. | Scanning all channels is slow. About 40 s for six nodes in a line on a testbed. | A node should start a network with a random chance per interval when it hears too few beacons. Track only the parent beacon to avoid timing cliques. |
| WirelessHART and ISA100.11a | Advertisements from devices already in the network. ISA100.11a adds active solicitation. | None. One network manager and one security manager per network. Another network ID is ignored. | A device only joins the network whose ID and join key it was given. | Passive scan delay. | Industrial practice avoids the merge problem by provisioning. That is the fallback when automatic merge is too risky. |
| IEEE 802.11 IBSS | Beacons with the same SSID and a different BSSID. | The larger TSF timestamp wins (the "older" network). | The younger station adopts the timestamp and the BSSID of the older one. | Needs an awake beacon window in every interval. | The classic timer rule is one comparison and needs no negotiation. It favours the fastest clock and has a known scaling problem. |
| Rockwell Collins net merging (patent US7260100) | A node listens for the other network's sync signal in slots it does not need. | Any numerically different parameter, for example the lowest or highest radio number. | The node commands the losing network to switch to the common time reference. Slots are reallocated. | Idle slots only. Clock errors of 100 µs can add hours or days to the search. | Use unused slots as the scan budget. |
| Motorola merge of synchronised networks (patent US7649873) | A beacon with a different network ID is received. Nodes leave power save for a set number of beacon intervals after a merge announcement. | A network with fixed infrastructure never yields. Otherwise the larger network ID wins, or the larger estimated network size. | Merge flag and a countdown ("Beacon Transition Time") relayed through the losing network. All nodes resynchronise when the countdown ends. | Extra beacon fields and awake time during the merge. | The closest published match to our problem. Announce, count down, switch together. |
| GMAC (gossip TDMA, duty-cycled) | Each node sends one join message per frame in a random slot of the inactive period. | The receiver adjusts its clock toward the sender. | Clock adjustment through the normal median rule. | One extra transmission per frame per node. | Passive, probabilistic merging fails. Separately synchronised groups can persist next to each other for a long time. A periodic long listen is needed. |
| AIS (ITU-R M.1371) | A new station listens for one full frame (1 minute) and builds a slot map. | Sync source by priority: UTC direct, UTC indirect, base station, then the station that receives the most stations. Ties go to the lowest identifier. | Slots are chosen at random among at least four candidates and time out after a few frames. | One frame of listening before the first transmission. | A global clock removes the merge problem. Without it, "the one who hears the most" with a lowest-ID tie break is a ready-made order. Slot timeouts make the map self-healing. |
| USAP | Bootstrap minislots carry each node's transmit, receive and neighbour-transmit slot sets. | A slot is valid if no neighbour receives in it and no neighbour of the receiver transmits in it. | The node that learns of a conflict picks another slot. | A bootstrap cycle whose length grows with node degree. | Slot conflicts after contact are detected from two-hop slot summaries. A common time base is assumed. |
| Leader election for mobile ad hoc networks | A new link forms and the two ends exchange leader identities. | The higher leader identity wins. | The side with the lower leader adopts the other and floods the new leader through its component. | One flood through the losing component. | A unique leader at all times is impossible. The goal is "eventually one leader per connected component". |
| JGroups MERGE3 | Every member periodically broadcasts its address and view ID. Different view IDs mean separate subgroups. | The member with the lowest address among the collected coordinators leads the merge. | A merge view that lists the subgroups is installed. Application state is left to the application. | One reported case of more than 20 s with intervals of 1 to 5 s. | One merge leader chosen by a fixed order avoids merge collisions. Membership merges automatically and state must be reconciled separately. |
| OLSR, Babel (pure routing) | Periodic HELLO messages. | None needed. | Routes from the new neighbour are accepted if feasible. | The normal HELLO cost. | Routing merges for free because nothing is shared network-wide. TDMA adds shared time, shared slots and one coordinator, and those are the parts that need a merge rule. |
| Meshtastic | None. All nodes share the sync word and listen before transmitting. | None. | Managed flooding. | Radios stay in receive. | No coordinator and no schedule means nothing to merge. It pays with always-on receivers. |
| CottonCandy (LoRa tree) | Tree nodes announce the next duty cycle on a public channel at the start of each duty cycle. A new node keeps listening until it hears one. | One gateway is the root. | A node that loses its parent rejoins as a new node. | 14 nodes rejoined in 5 to 7 duty cycles after a gateway restart, with a duty cycle every 10 minutes. | Rejoin-as-new is simple and slow. Count the merge time in superframes. |
| DSME-LoRa | Enhanced beacon scan. | Standard DSME. | Standard DSME. | 1% band gives 36 s of airtime per hour. A beacon listen costs about 18 mJ per 15.36 s interval. | Beacon airtime is the scarce resource under 1% duty cycle. |
| LoRaWAN Relay (TS011) | The relay does short channel activity detection (CAD) once per period. The end device sends a wake-up frame with a preamble up to 1 s long. | Fixed roles. | The acknowledgement carries the CAD period, clock accuracy and timing offset so later preambles can be short. | The sender pays the long preamble once. The listener pays a few symbols per second. | Cheap detection of an unknown sender with a sleeping receiver exists in LoRa: long preamble on one side, periodic CAD on the other. |
| Duty-cycled neighbour discovery (Disco, U-Connect, Searchlight, slotless) | Both sides wake on a schedule that guarantees an overlap. | Not applicable. | Not applicable. | Worst-case latency grows with the square of one over the duty cycle, times the slot length. | Detecting a foreign sleeping network is this problem. With LoRa beacon airtimes the bound is very long, so one side must pay with a long preamble or a long listen. |

## Thread

Thread is the closest mainstream system to the target protocol. It has one Leader per partition, a partition identifier, distance-vector routing and routers that advertise state periodically.

**Background.** The OpenThread primer states that "There is always a single Leader in each Thread network partition", that a partition appears "when a group of Thread devices can no longer communicate with another group", that each partition "logically operates as a distinct Thread network with its own Leader" and that "if partitions regain connectivity, they automatically merge into a single partition" ([node roles and types](https://openthread.google.cn/guides/thread-primer/node-roles-and-types)). The primer also separates two ideas that the target protocol currently carries in one identifier: "Security credentials define the Thread network. Physical radio connectivity defines partitions within that Thread network."

**Detection.** Leader Data (leader locator, partition ID, partition weighting) travels in MLE messages, including the periodic advertisements of every router ([network discovery](https://openthread.io/guides/thread-primer/network-discovery)). A router that receives an advertisement with a different partition ID enters the merge check.

**Decision rule.** The reference code compares in this order ([OpenThread mle_router.cpp, ComparePartitions](https://fuchsia.googlesource.com/third_party/openthread/+/5dd673bfa58af9cd0326d1e06c3a1e23dee293db/src/core/thread/mle_router.cpp)):

1. A partition with more than one router beats a singleton.
2. The higher leader weighting wins.
3. The higher partition ID wins.

According to a patent summary seen only in the search index, the leader picks the partition ID at random when it forms the partition. If so, step 3 is a fair coin that both sides compute the same way.

**Guards before merging** (same source file):

- The link margin of the received advertisement must reach a configured minimum. A weak advertisement is dropped.
- If the device recently left a partition, it requires a newer router ID sequence number from that partition before going back. This stops a device from bouncing into stale state.
- A child may only follow its own parent into another partition.

**Execution.** If the peer partition ranks higher, the router calls the attach procedure in "better partition" mode. It becomes a child of the advertising router, its router table is cleared, and it then asks the new leader for a router ID. The code keeps the children in this mode, and when the partition changed it asks for the router role again with the status "parent partition change". The exact handling of children inside the attach routine was not visible in the excerpt read. The next ring of routers in the losing partition then hears advertisements from the converted router and repeats the step. The losing leader is converted the same way when the wave reaches it.

**Cost and timing.** A router that loses contact with its leader waits for a network ID timeout of 120 s, then tries to reattach to its own partition before looking for any partition, and only then becomes leader of a new partition. One measured log shows about 21 s of attach attempts after the 120 s timeout ([OpenThread discussion 9478](https://github.com/orgs/openthread/discussions/9478)). The same discussion explains why the retries exist: they avoid "re-attaches and partition merged due to temporary disconnects" and warn that if several devices take the leader role "we may create partitions which can take longer to mend". Thread 1.3 requires that "A Router MUST make one attempt to reconnect to its current Partition, or a higher priority one".

**Failure modes.** Spurious partitions when the timeout is too short, slow healing when many routers become leaders at once, and children that stay with a poor parent.

**What transfers.**

- The three-step total order. In the target protocol the equivalent is (network has more than one node, manager weight, network ID).
- The singleton rule. A node that started alone always joins an established network.
- The link margin guard and the "try my own network first" rule.
- The execution model: the border node rejoins as an ordinary member and the conversion spreads inward.

**What does not transfer.** Thread routers listen all the time, so detection is free. Thread has no shared schedule, so a converted router only needs a router ID. In the target protocol a converted node needs a slot, and the slot table of the winner must grow by the size of the loser.

**Source quality.** Reference source code and official primer read in full. The Thread specification itself was not read. No measured formation time study was found.

## Zigbee

**Formation.** The coordinator selects the channel and a 16-bit PAN ID at formation. It scans for radio activity and for existing networks first, and the PAN ID "should be random to ensure its uniqueness" ([Silicon Labs, PAN IDs and addressing](https://docs.silabs.com/zigbee/9.0.1/zigbee-concepts/node-types-pan-ids)). Joining devices use an active scan, which is a beacon request that crosses PAN boundaries.

**Conflict detection.** The Zigbee 3.0 text reproduced in a field report says that a device that receives a beacon whose PAN identifier matches its own while the extended PAN ID in the beacon payload is absent or different "shall be considered to have detected a PAN Identifier conflict" ([field report with the quoted clause 3.6.1.13.1](https://dev.to/justinethier/troubleshooting-a-zigbee-pan-id-conflict-pfb)). The 64-bit extended PAN ID is "used as a backup criterion when the 16-bit PAN ID is not enough" and is only sent in scan responses and during a PAN ID update.

**Decision and execution.** Zigbee does not merge. The stack "can update its PAN ID automatically" and "inform all the nodes in its network to move to the new PAN ID". The goal is the opposite of a merge: each node continues with its original network and excludes the other one.

**Why no merge.** Each Zigbee network has its own trust centre and network key, and 16-bit addresses are assigned inside each network. Two networks with different keys have no basis to trust each other. This reasoning is my reading of the documentation and is marked as inference.

**Failure modes.** The field report describes a production failure: a software bug sent a byte-reversed extended PAN ID in some beacons, the coordinator counted more than 63 conflict reports in a minute, changed its PAN ID and broadcast the update, and "this often splits the network, leaving some devices stranded on the old PAN". A Digi note confirms that routers and end devices that miss the change are not updated automatically and need a watchdog that makes them leave and rejoin after losing the coordinator for three watchdog periods ([Digi knowledge base](https://www.digi.com/support/knowledge-base/auto-update-operational-pan-id-on-routers-end-devi)).

**What transfers.**

- A 16-bit identifier collides. A longer identifier (for example the manager's unique address) must be present in beacons or join messages to tell "my network" from "a stranger with my number".
- A threshold before acting on conflict reports.
- A watchdog rule for nodes that missed a network-wide change: after N silent superframes, leave and scan.

**What does not transfer.** The response itself (run away to another identifier) is the opposite of what the design study asks for.

**Source quality.** Vendor documentation and a field report that quotes the specification. The Zigbee specification was not read.

## Bluetooth Mesh

Bluetooth Mesh floods messages and has no coordinator in operation, so there are no partitions to merge at the topology level. The one piece of shared state is the IV Index, a 32-bit counter shared by the whole network through Secure Network beacons ([Silicon Labs, sequence number and IV index](https://docs.silabs.com/btmesh/9.0.2/btmesh-iv-update/02-sequence-number-and-iv-index)).

**Decision rule.** A node in normal operation that hears a beacon "with an IV index greater than its current IV index + 1" may start IV Index Recovery and adopt the value. A beacon more than 42 ahead is ignored. "A node must not execute more than one IV Index Recovery procedure within a period of 192 hours." A node may be away for 48 weeks and still recover. Beyond that it must be provisioned again.

**What transfers.** "Higher counter wins" is safe only with an upper bound on the jump and a rate limit. The same two guards fit a superframe counter or a network epoch in the target protocol.

**What does not transfer.** There is no schedule and no coordinator to reconcile.

**Source quality.** Vendor documentation that summarises the Mesh Profile specification. The specification was not read.

## Bluetooth scatternet formation (BlueTrees, BlueStars)

A piconet has one master and its slaves. A scatternet joins piconets through nodes that hold two roles. The comparison paper by Basagni, Bruno and Petrioli was read in full ([PerCom 2003 paper](https://ece.northeastern.edu/fac-ece/basagni/papers/BasagniBP03.pdf)).

**Detection.** Bluetooth inquiry is asymmetric, so each device alternates between inquiry and inquiry scan "remaining in each mode for a time selected randomly and uniformly in a given time range". When two nodes in opposite modes meet, they form a temporary piconet, exchange identities and tear it down. The paper finds that "device discovery is the most time-consuming operation, independently of the particular protocol", and that in dense networks only a fraction of the neighbours are found after the discovery period.

**Decision rule.** BlueTrees needs a designated root that captures its neighbours in a wave. It "does not work in networks whose topology after the discovery phase is not connected". BlueStars gives each node a weight. A node with the largest weight among its neighbours (an "init node") decides first and pages its smaller neighbours. Every other node waits for all bigger neighbours to decide and then decides itself. No two masters can be neighbours.

**Failure modes.** A deadlock appears when two new slaves page each other. The authors add a page timeout: no reply means the other node already belongs to a piconet.

**What transfers.**

- A weight order among neighbours removes negotiation. The node with the largest weight acts and the others wait.
- A designated root is fragile when the topology is split, which is the cold start problem with several simultaneous starters.
- Random alternation between "announce" and "listen" is the standard way to break symmetry between identical devices.

**What does not transfer.** Bluetooth devices can sit in several piconets by time sharing. A single-channel TDMA node with one superframe cannot bridge two networks with different timing without doubling its awake time.

**Source quality.** Comparison paper read in full. The original BlueTrees and BlueStars papers were not opened.

## IEEE 802.15.4 TSCH and 6TiSCH

**Detection and joining.** A TSCH node "starts in an unsynchronized, unjoined state" and synchronises by listening for Enhanced Beacons (EBs). An EB carries the Absolute Slot Number (ASN), the timeslot template, the hopping sequence and the slotframe ([RFC 8180](https://www.rfc-editor.org/rfc/rfc8180.txt)). A node must hold a routing rank before it sends EBs.

**Decision rule.** The EB carries a Join Metric equal to the routing rank minus one, zero at the root. A joining node may listen up to MAX_EB_DELAY (180 s) until it has heard NUM_NEIGHBOURS_TO_WAIT (2) neighbours and then pick the time source by Join Metric. The 6TiSCH architecture adds that a node that has not joined the time structure advertises priority 0xFF, which means it cannot serve as a time parent, and that a node "should join the neighbor with the lesser Join Priority" ([RFC 9030](https://www.rfc-editor.org/rfc/rfc9030.txt)). A switch threshold gives hysteresis to both parent and time source changes.

**Two networks.** RFC 8180 says that "EBs from multiple networks may be heard" and declares discrimination between networks out of scope. After joining, a node should ignore EBs that try to change its configuration. RFC 9030 gives the architectural answer: several roots are acceptable "if the Roots share a common time source such as GPS". Without one, the time structure "should form a single DODAG with a virtual Root" and backbone routers "synchronize with one another over the backbone". In other words the standard expects a wired or high-speed backbone to align the islands and offers no over-the-air merge.

**Loss of sync.** If a node loses all its time sources it "needs to join the network again".

**Formation time.** A model and testbed study finds that the average wait for a beacon is proportional to the EB period and to the number of channels and falls with the number of beaconing neighbours and with link quality. The study used EB periods of 4 to 32 s, a 101-slot slotframe and 10 ms slots, and concludes that TSCH synchronisation contributes more to deployment time than routing does ([Vera-Pérez and others, Sensors 2021](https://www.mdpi.com/1424-8220/21/11/3904/htm)). The numeric results are in figures and were not readable as text.

**Routing layer (RPL).** RPL gives the cleanest description of an inferior, temporary network. A node that loses its parents "may detach and become the root of its own floating DODAG". A root that cannot reach the goal "MUST NOT set the Grounded bit". Nodes prefer grounded over floating, then an administrative preference field. To move, a node poisons its old routes by advertising infinite rank, and until it announces its new membership it "must keep forwarding along the old DODAG". Only the root may raise the version number, and a node that has advertised a newer version cannot go back ([RFC 6550, section 8](https://www.rfc-editor.org/rfc/rfc6550.txt)).

**What transfers.**

- Join priority in the sync beacon, with a reserved "do not use me as time parent" value.
- Hysteresis on time source changes.
- The grounded and floating distinction. A network whose manager was elected after losing the original one can mark itself as provisional, and a provisional network always yields.
- Poison before leaving and forward on the old network until the move is announced.
- The scan time model: time to hear a beacon is about the beacon period divided by the number of neighbours that beacon, multiplied by the loss factor.

**What does not transfer.** TSCH relies on a 10 ms slot and many beacons per minute. With a superframe of 100 s to 15 min, a full scan costs minutes of continuous receive.

**Source quality.** RFC 8180 read in full. RFC 9030 read to about 60%. RFC 6550 section 8 read. Formation paper read in text, figures not readable. No paper on over-the-air merging of two TSCH networks was found in two searches.

## IEEE 802.15.4 DSME

DSME is the beacon-enabled multi-hop TDMA mode, and its beacon slot scheduling is a direct relative of a relayed sync beacon. The analysis by Kauer and others was read ([arXiv 1806.10521](https://ar5iv.arxiv.org/html/1806.10521)).

**Beacon slot claim.** A new coordinator reserves a beacon slot with a broadcast beacon allocation notification. A receiver marks the slot as occupied and includes this in its own enhanced beacons. If it sees a clash it answers with a beacon collision notification that rejects the choice.

**Formation.** A node "scans for beacons and associates via the sender of a beacon". In the openDSME implementation, a node that hears fewer than two beacons "randomly decides to become coordinator itself with a chance of" one third per beacon interval. In a six-node line "after about 40 seconds all nodes are associated". Scanning all channels makes the scan slow.

**Slot handshake.** Guaranteed time slots use a three-way handshake (request, broadcast response, broadcast notify). A lost message can leave only one end with the slot recorded, and a "Duplicate allocation notification" invalidates a clashing handshake.

**Timing rule.** A node tracks the beacon of one time synchronisation parent. The paper warns that listening to other beacons "can easily lead to cyclic groups of nodes that drift away from the global notion of time".

**DSME on LoRa.** DSME-LoRa maps this onto LoRa with SF7 at 125 kHz, a 7.68 s superframe and a 15.36 s beacon period. It notes that the 1% band allows 36 s of airtime per hour, measures about 18 mJ per beacon interval for beacon tracking, and reports that a device that misses 4 consecutive beacons disassociates. The experiments use a single PAN coordinator ([arXiv 2206.14077](https://ar5iv.labs.arxiv.org/html/2206.14077)).

**What transfers.** Randomised promotion, occupied-slot bitmaps relayed in beacons so that two-hop clashes are seen, an explicit collision notification, and a strict single time parent.

**What does not transfer.** DSME has no rule for two PANs that meet. Neither paper discusses it.

**Source quality.** Both papers read as text, DSME-LoRa to about 60%. The IEEE standard was not read.

## WirelessHART and ISA100.11a

Both standards use a central manager (network manager in WirelessHART, system manager in ISA100.11a) that owns the schedule, and one security manager per network. Devices already in the network advertise it. A new device listens for advertisements, then sends a join request that is forwarded to the manager. ISA100.11a adds active scanning in which a joining device sends solicitations and routers answer with advertisements, and a solicitation can carry a subnet ID "so that only a preferred set of subnets' advertisements can be heard" ([Wang, Chalmers MSc thesis 2011, sections on neighbour discovery and join](https://odr.chalmers.se/server/api/core/bitstreams/012d3c1c-9ebf-4795-80ea-5ae3d5a0d326/content)).

**Second network.** A device is provisioned with a network ID and a join key. It answers only advertisements with that ID, and the manager rejects join attempts without the right key. Two networks side by side are treated as a coexistence matter (channel blacklisting, different IDs). Neither standard defines a merge. This last sentence rests on the thesis and on a search summary of vendor material, since the standards were not read.

**What transfers.** Active solicitation shortens discovery when the listener can afford one transmission. The provisioning model is the safe default: a node merges only into a network it has credentials for.

**What does not transfer.** A fixed, always-powered manager and gateway.

**Source quality.** One MSc thesis read in the relevant sections. The standards and the Petersen and Carlsen paper could not be opened.

## IEEE 802.11 IBSS and 802.11s

**IBSS merge by timestamp.** In an IBSS every station competes to send the beacon: each "calculates a random delay uniformly distributed" in a window and cancels its beacon if it hears another first. On reception, a station "sets its TSF timer to the timestamp of the beacon if the value of the timestamp is later" than its own ([Timing synchronization function](https://en.wikipedia.org/wiki/Timing_synchronization_function)). When two IBSS cells with the same name meet, the station with the smaller timer (the younger one) joins the cell of the station with the larger timer and takes its BSSID ([FreeBSD review describing the IBSS merge](https://reviews.freebsd.org/transactions/detail/PHID-XACT-DREV-2y5p3qfgtnx5b4v)).

**Why this rule is popular.** It needs one comparison of a value that is already in every beacon, both sides reach the same answer, and time only moves forward, so no node ever has to repeat a period.

**Failure modes.** The fastest clock in the cell must win the beacon contention to pull the others forward. In large cells it often loses, and the cell drifts apart ("fastest-station asynchronism"). This is taken from the search index summary of the paper by Zhou, Huang and Lai in Wireless Networks 2008, which was not opened. The timestamp also favours whichever network happened to start first and ignores size.

**802.11s.** The mesh amendment has "no defined roles in a mesh". Peers that discover each other run a pairwise authentication and peering exchange and the default routing protocol (HWMP) takes over ([IEEE 802.11s overview](https://en.wikipedia.org/wiki/IEEE_802.11s)). There is no coordinator and therefore no merge step.

**What transfers.**

- "Older wins" by a monotonic counter is a valid tie-breaker and is cheap. A superframe counter since network creation plays the role of the TSF.
- The random beacon delay with cancellation is the classic listen-before-claim primitive for a cold start.

**What does not transfer.** The IBSS rule adjusts a clock that is continuous. A TDMA network also has slot ownership, and "adopt the later time" does not say who owns which slot afterwards.

**Source quality.** Encyclopaedia article and a driver review note. The IEEE standard and the scaling paper were not read.

## Ad hoc TDMA research

### Merging independently synchronised networks (Motorola, US7649873)

This patent states the target problem directly: "if the two networks remain unsynchronized, then their sleep and awake periods will not coincide" and this "will prevent nodes in one network from communicating with nodes in the other network" ([US7649873B2](https://patents.google.com/patent/US7649873B2/en)).

- **Detection.** Reception of "a beacon with a network identification that is different". The patent does not solve how that beacon is heard across non-overlapping awake periods. It adds a periodic longer awake time for nodes that search for a coordinator.
- **Decision rule.** A network with a fixed coordinator never yields. Otherwise the larger network ID wins. An alternative uses a relative network size estimate carried in beacons as a bitmap with a sequence number.
- **Execution.** The detecting node sets a Network Merge flag and the target network ID in its beacons. A "Beacon Transition Time" counts down each interval. Nodes of the losing network relay the announcement, stay out of power save for a bounded number of intervals, and "synchronize with the new network" when the countdown ends.
- **Cost.** Extra beacon fields and awake time during the transition.

### Net formation and merging (Rockwell Collins, US7260100)

- **Cold start.** A new node "uses 100% of its receiver time to search for other nodes" and sends status messages at pseudo-random times. Two nodes that meet form a small network and keep most slots for searching. A confidence level estimates the likelihood that an undiscovered node remains, and searching continues until a target is met ([US7260100B1](https://patents.google.com/patent/US7260100B1/en)).
- **Detection of another net.** In a slot it does not need, a node tunes to the synchronisation frequency and listens.
- **Decision rule.** "any numerically different parameter of the networks", for example the lowest or highest radio number.
- **Execution.** A message "commanding a switch to the time reference", then clock alignment and slot allocation among the nodes that see both networks.
- **Failure modes.** Search and pair alone forms "many sub-networks", and the chance of joining falls as the search budget shrinks.

### GMAC: evidence that passive merging fails

GMAC is a gossip TDMA layer for badge-sized nodes with a low duty cycle. Its authors report that "separately synchronized subnetworks" form, partitioned in time while in radio range. Each node sends a join message in a random inactive slot of every frame. A node that hears one during its own active period adjusts its clock. The evaluation concludes that the join mechanism "did not prove as effective. As a node can only receive join messages during its (short) active period, separately synchronized subnetworks can persist for a long time". The authors propose a "more active join mechanism, which periodically listens for other subnetworks" ([Dobson, Voulgaris and van Steen, 2010](https://acropolis.aueb.gr/~spyros/www/papers/Network-level%20Synchronization%20in%20Decentralized%20Social%20Ad-Hoc%20Networks.pdf)).

### AIS self-organising TDMA (ITU-R M.1371)

- **Time base.** A frame is one minute with 2250 slots, aligned to the UTC minute.
- **Sync hierarchy.** UTC direct, then UTC indirect (one level only), then a base station (the one that reports the highest number of received stations, ties to the lowest identifier), then the mobile station "indicating the highest number of other stations received during the last nine frames", again with the lowest identifier as tie break. That station "becomes the semaphore".
- **Network entry.** "At power on, a station should monitor the TDMA channel for one (1) min" and build a frame map. It then picks its first slot at random among candidates.
- **Slot map healing.** There should always be at least four candidate slots. Slots carry a timeout so that they "continuously become available for new use". The slots of a station not received for 3 minutes become candidates for intentional reuse.

All four points are from [Recommendation ITU-R M.1371-1, Annex 2](https://www.itu.int/dms_pubrec/itu-r/rec/m/R-REC-M.1371-1-200108-S!!PDF-E.pdf).

Because nearly all stations have satellite time, two groups of ships that meet already share the frame and only need to resolve slot clashes, which the timeouts and random reselection do. VDL Mode 4 was not researched separately.

### USAP

USAP assigns TDMA slots from two-hop knowledge. Each node sends in a bootstrap minislot the sets of slots where it transmits, where it receives and where its neighbours transmit. A slot is usable if neither end already uses it, no neighbour of the sender receives in it and no neighbour of the receiver transmits in it. A new node "listens for bootstraps from its neighbors before choosing a slot". Nodes that learn of a conflict from this information "choose another slot". The text assumes a common frame and does not describe how clocks are aligned or how separate nets join ([US6331973, Unifying slot assignment protocol](https://patents.google.com/patent/US6331973)).

### Five-Phase Reservation Protocol

FPRP is a single-channel TDMA broadcast scheduling protocol in which nodes contend for slots through a five-phase exchange inside a two-hop neighbourhood, with a pseudo-Bayesian contention policy to speed up convergence ([Zhu and Corson, technical report abstract](https://drum.lib.umd.edu/items/70739de1-fe55-4964-ad5c-276f5d3e5d4f)). According to the search extract of the report body, it assumes that every node keeps global time and knows when a cycle starts. That assumption removes the merge problem by definition.

### DESYNC and firefly synchronisation

DESYNC spreads nodes evenly around a period so that each gets a TDMA slot without a coordinator. The abstract covers a single-hop network on always-listening motes. Only the abstract was seen, through the search index ([Harvard technical report TR-18-06](https://dash.harvard.edu/bitstream/handle/1/25680331/tr-18-06.pdf?sequence=1)).

Pulse-coupled (firefly) synchronisation makes each node advance its phase when it hears a neighbour fire. One later paper notes that the basic model is unsuitable for sensor radios because nodes "are unable to receive messages while transmitting" and reports convergence after 5 to 10 cycles in simulation ([Al-Mekhlafi and others, PLOS ONE 2017](https://journals.plos.org/plosone/article?id=10.1371/journal.pone.0167423)). The original Reachback Firefly paper could not be opened.

**What transfers from this family.**

- The Motorola sequence (announce, relay, count down, switch together) fits a sleeping multi-hop network, because every node of the losing network hears its own sync beacon each superframe and can carry the announcement inward.
- A fixed-infrastructure flag that never yields.
- Size as a criterion, with the lowest identifier as tie break (AIS).
- Slot timeouts and listening for one full frame before claiming a slot.
- Unused slots as scan time.
- The GMAC finding as a warning: without a deliberate long listen, two sleeping networks stay separate.

**What does not transfer.**

- Firefly and DESYNC need every node to hear its neighbours through the whole period. A node that sleeps for most of a 15-minute superframe cannot take part.
- USAP and FPRP assume a common clock.
- Inference: with a superframe of N cycles of 100 s or more, any method that needs several cycles to converge takes tens of minutes.

**Source quality.** Both patents and the GMAC paper read in full. AIS recommendation read in the relevant clauses (2001 edition). USAP patent read to about 60%. FPRP, DESYNC and firefly at abstract level only.

## Leader election in partitionable networks

**Classic algorithms.** The Bully algorithm assumes that "the system is synchronous", that "message delivery between processes is reliable" and that "each process knows its own process id and address, and that of every other process" ([Bully algorithm](https://en.wikipedia.org/wiki/Bully_algorithm), which cites Garcia-Molina 1982). Every process must be able to reach every other one directly, so the model is a complete graph with a known member list. A multi-hop radio network with unknown members violates all three assumptions. The Ring algorithm was not researched separately.

**Mobile ad hoc networks.** Malpani, Welch and Vaidya build on the TORA routing algorithm and guarantee that "eventually each connected component of the topology graph has exactly one leader". The abstract states that the first algorithm handles a single topology change and comes with a correctness proof, and that the second tolerates concurrent changes ([DIALM 2000 paper](https://people.engr.tamu.edu/j-welch/papers/dialm00.pdf)). The PDF text could not be extracted, so the details are from the abstract as indexed.

Vasudevan, Kurose and Towsley give a readable algorithm with explicit merge handling ([UMass technical report 03-20](https://web.cs.umass.edu/publication/docs/2003/UM-CS-2003-020.pdf)):

- "it is impossible to guarantee a unique leader at all times". The requirement becomes that "eventually every connected component has a unique leader".
- The leader sends periodic heartbeats. Missing heartbeats trigger an election, which is a diffusing computation that builds a spanning tree and finds the most valued node. Each election has a computation index, and a node that hears a higher index abandons its current election.
- Merge of two components with leaders: the two nodes on the new link "exchange their leader identities". The node whose leader has the lower identity adopts the other leader "and then broadcasts the new leader to the rest of the nodes in its component".
- If one side is in the middle of an election, the exchange waits until that election ends.
- A node that recovers from a crash is treated as a merge.
- The algorithm is proved "weakly" self-stabilising, and in simulation each node has a leader 97% to 99% of the time.

**Group membership.** JGroups MERGE3 detects subgroups because "every member periodically broadcasts its address (UUID), logical name, physical address and ViewID information". Different view IDs indicate separate subgroups. The member with the lowest address, "first in the sorted list of collected addresses", triggers the merge and the others do nothing, which is why "there are no merge collisions caused by multiple merges going on" ([MERGE3 class documentation](https://javagroups.sourceforge.net/javadoc5/org/jgroups/protocols/MERGE3.html)). The search summary of the JGroups documentation adds that application state is left to the application to reconcile. Spread was not researched.

**What transfers.**

- The honest goal statement: eventually one manager per connected component. A period with two managers in radio contact is unavoidable and must be safe.
- Compare leader identities on the new link, loser floods the change. This is the same shape as Thread.
- A computation index (an election epoch) so that overlapping elections resolve to one.
- One merge leader chosen by a fixed order prevents two border nodes from starting opposite merges.
- Membership can merge automatically while state (here: slot table, addresses, pending messages) needs its own reconciliation rule.

**What does not transfer.** These algorithms assume messages are cheap and nodes listen. A flood through the losing component costs one superframe per hop in a relayed-beacon design. Inference.

**Source quality.** Vasudevan report read in the relevant sections. JGroups class documentation read. Bully from an encyclopaedia article. Malpani at abstract level.

## Pure routing meshes: OLSR, Babel, BATMAN

OLSR "is designed to work in a completely distributed manner and does not depend on any central entity". Links are sensed by periodic HELLO messages, there is no network identifier in the packet headers, and the specification even says that "synchronization of control messages SHOULD be avoided" ([RFC 3626](https://www.rfc-editor.org/rfc/rfc3626.txt)).

Babel is the same in this respect. Neighbours are discovered with Hello and IHU messages. Route state is keyed by the router ID of the originator, sequence numbers are "only incremented by the originating source", and an update from a new neighbour is accepted if it is feasible ([RFC 8966](https://www.rfc-editor.org/rfc/rfc8966.txt)).

**Why these merge for free.** Nothing is owned by the network as a whole. Addresses are assumed unique in advance, each router owns its own sequence number, and timing is local. When two such meshes come into range, the first HELLO creates a link and the next routing update carries the routes across. There is no decision to make because there is nothing that only one side may hold.

**What a TDMA network adds.** Four shared things: a common time base, a slot table in which each slot has one owner, one coordinator, and usually a network identifier that scopes addresses and keys. Each of the four needs a rule for which side keeps its version. Distance-vector routing in the target protocol can merge the Babel way once the two sides share a time base and can hear each other at all.

BATMAN could not be researched: the project page refused automated access.

**Source quality.** Both RFCs read to about 60% of their length.

## LoRa-specific work

**Meshtastic.** All nodes use one sync word, do channel activity detection before sending, and flood with a hop limit. A node listens briefly before repeating and stays silent if someone else already repeated. The documentation describes no coordinator, no time synchronisation and no schedule ([Meshtastic mesh algorithm](https://meshtastic.org/docs/overview/mesh-algo/)). Two groups that come into range simply hear each other's floods. The price is a receiver that is always on.

**CottonCandy.** A LoRa tree rooted at a gateway with synchronised duty cycles. Joining nodes "must know when duty cycles commence", and tree nodes announce this on a public channel at the start of each duty cycle. "A new node keeps listening to these messages." A node that hears nothing from its upstream neighbour "rejoins the network as a new node". After a gateway outage of several duty cycles, all 14 nodes rejoined the tree within 5 to 7 duty cycles, with one duty cycle every 10 minutes. The article also notes the regional limit of 36 seconds of transmission per hour ([CottonCandy magazine article](https://www.comm.utoronto.ca/~jorg/archive/papers/CottonCandy-Magazine.pdf)). Several gateways mean several separate trees. No merge is described.

**DSME-LoRa.** Covered in the DSME section. One coordinator in all experiments.

**Synchronous LoRa Mesh.** Ebi and others add repeater nodes that form linear multi-hop chains under a LoRaWAN gateway with precise time synchronisation ([record of the IEEE Access 2019 paper](https://doaj.org/article/03e8db21759848048a648d04775c91fa)). Abstract level only. Each chain hangs from one repeater, so the design has no merge case.

**LoRaWAN Relay (TS011).** This is the most useful LoRa-specific building block found. A battery relay sleeps and wakes periodically for a channel activity detection scan. An end device first sends a Wake-on-Radio frame whose "preamble has a variable length and can be up to 1s long", so that the short scan has a high chance of catching it. The relay answers with an acknowledgement that carries the scan period, its crystal accuracy and the time offset between the scan and the end of the preamble, which lets the end device align with the relay afterwards ([The Things Network, LoRaWAN relay](https://www.thethingsnetwork.org/docs/lorawan/lorawan-relay/)). The relay specification itself was not read.

**What transfers.**

- The long preamble plus periodic CAD pattern turns the detection of a sleeping foreign network into a bounded and cheap operation: every node does a CAD of a few symbols at a fixed short period, and a node that wants to be found sends one frame with a preamble as long as that period. Inference: the preamble airtime must be paid from the 1% budget, so this is a rare event such as once per several superframes.
- CottonCandy gives a realistic number for rejoin-as-new: several superframes for a dozen nodes.

**What does not transfer.** Meshtastic's approach depends on always-on receivers. LoRaWAN relay is one hop with fixed roles.

**Source quality.** Meshtastic page, CottonCandy article and the relay overview read in full. LoRaBlink was not found.

## Neighbour discovery for duty-cycled radios

Detecting a foreign network whose nodes sleep is the asynchronous neighbour discovery problem. The survey part of a 2016 paper by Kindt, Saur and Chakraborty was read ([Slotless protocols for neighbour discovery, arXiv 1605.05614](https://ar5iv.labs.arxiv.org/html/1605.05614)).

- **Disco.** Each device picks two prime periods and is awake in every slot that is a multiple of either. "the worst-case latency is the product of the coprime periods of both devices". The paper lists the worst case as 4 divided by the duty cycle squared, times the slot length.
- **U-Connect.** One prime period plus a block of extra active slots, so that two devices with the same period still meet. Better constant than Disco.
- **Searchlight.** One fixed anchor slot per period and one probe slot that moves each period.
- **Theoretical limit for slotted schemes.** 1 divided by twice the duty cycle squared, times the slot length.
- **Slot length.** Every slot must hold two beacons and a listening phase, so the minimum slot is three beacon airtimes.
- **Slotless schemes.** One device advertises at interval Ta, the other scans at interval Ts for a window ds. Bluetooth Low Energy works this way. The paper shows these beat all slotted schemes at low duty cycles.
- **Birthday protocols.** Probabilistic schedules with good average latency and no worst-case bound. This is from a search extract and the original paper was not opened.

**Inference for LoRa.** Take a beacon of 0.2 s airtime and a 1% awake ratio. The slot is at least 0.6 s, and the slotted limit gives 0.6 s divided by (2 × 0.0001), which is 3000 s. Disco gives eight times that. So two networks that each stay awake 1% of the time in a symmetric scheme need on the order of an hour to be sure to meet, and the transmit side would break the 1% airtime rule long before. The asymmetric approach is the practical one: one side transmits rarely and briefly, the other side occasionally listens for a long continuous window (one full foreign superframe), or uses CAD with a long preamble as in the LoRaWAN relay.

**Source quality.** Survey section of one paper read. The original Disco, U-Connect, Searchlight and Birthday papers were not opened. The Searchlight formula in the rendered page was garbled and is not quoted.

## Fast formation from a cold start

The mechanisms found, in order of how often they appear:

1. **Listen before claiming.** AIS listens for one full frame. Thread scans every channel for beacons before it forms a network ([network discovery](https://openthread.io/guides/thread-primer/network-discovery)). RFC 8180 listens up to 180 s or until two neighbours are heard. The Rockwell Collins patent listens 100% of the time until a peer is found.
2. **Randomised claim.** 802.11 IBSS draws a random beacon delay and cancels if another beacon arrives first. openDSME promotes itself with probability one third per beacon interval when it hears fewer than two beacons. Bluetooth alternates at random between inquiry and scan.
3. **Weight order.** BlueStars lets the largest weight in each neighbourhood act first.
4. **Accept duplicates and repair.** Thread lets several routers become leaders after a timeout and relies on the merge rule, in which a singleton always yields, to clean up. The OpenThread maintainers note that this "can take longer to mend".
5. **Solicitation.** ISA100.11a lets a joining device ask for an advertisement. A beacon request in 802.15.4 does the same.

Measured numbers found: about 40 s for six DSME nodes in a line, 5 to 7 duty cycles of 10 minutes for 14 CottonCandy nodes, 120 s plus about 21 s for a Thread router to declare itself leader after losing its partition. No measured figure for Thread formation with simultaneous starters was found. The TSCH study gives the model (wait proportional to beacon period and channel count, inversely proportional to the number of beaconing neighbours) without text-readable numbers.

**Inference for two auto-configured nodes that start together.** The fastest safe pattern in the literature is a short solicitation followed by a randomised claim: each node sends one "is anyone there" frame, listens for a random time drawn from a window a few beacon airtimes wide, and the first to send a beacon becomes manager while the other cancels and joins. If both claim (they could not hear each other at that moment), the singleton rule resolves it on first contact, since two singletons fall through to the identifier comparison.

## Patterns that keep appearing

1. **A total order that both sides compute from beacon fields.** Thread (non-singleton, weight, partition ID), Motorola (fixed infrastructure, then ID or size), AIS (sync state, stations heard, lowest ID), 802.11 (larger timestamp), Vasudevan (higher leader ID), JGroups (lowest address), RPL (grounded, preference). Nobody negotiates. The last step is always a unique identifier, so ties are impossible.
2. **A class of network that always yields.** Thread singletons, RPL floating DODAGs, 6TiSCH nodes with priority 0xFF. And a class that never yields: Motorola's fixed-coordinator networks, AIS stations with direct UTC.
3. **The loser joins the winner as ordinary members.** Thread reattaches as a child. CottonCandy rejoins as new. RPL moves to another parent. No system found merges two coordinator states into one. The winner's state survives and the loser's state is discarded and rebuilt through normal joins.
4. **The switch starts at the border and travels inward.** Thread converts ring by ring. Vasudevan floods the new leader. Motorola relays a countdown so that the whole losing network switches at one instant. The countdown variant suits sleeping nodes because nobody is left listening on the old schedule.
5. **Guards against flapping and against bad input.** Minimum link margin, retries toward the own network first, conflict count thresholds, bounded jumps, rate limits, sequence freshness, parent switch thresholds. The Zigbee field failure shows what happens when a network-wide change is triggered by a bug in a neighbour.
6. **Detection is free only for always-on radios.** Every system with cheap merging (Thread, 802.11, OLSR, Babel, Meshtastic, JGroups) has receivers that listen continuously. Every duty-cycled system either gives up on merging or reports that it works badly (GMAC).
7. **A short identifier plus a long one.** Zigbee (16-bit PAN ID and 64-bit extended PAN ID), Thread (PAN ID, extended PAN ID and a separate partition ID), 802.11 (SSID and BSSID). The short one saves bytes in every frame and the long one settles doubts.
8. **Credentials define the network and radio contact defines the partition.** Thread says it in those words. Merging is only automatic between partitions of one credential domain. Zigbee, WirelessHART and ISA100.11a refuse everything else.
9. **Cold start is listen, then a randomised claim, then repair.** No system guarantees a single starter. All of them make duplicate starters cheap to fix.
10. **"Eventually one leader per connected component" is the strongest property anyone claims.** A window with two leaders is accepted and made harmless.

## What nobody solves

1. **Cheap detection between two networks that sleep on different schedules.** The Motorola patent assumes the foreign beacon is heard. GMAC shows that waiting for a chance overlap leaves networks separate for a long time and only proposes a periodic long listen as future work. Neighbour discovery theory gives worst-case bounds that are in the order of an hour for LoRa airtimes at 1%. No source gives a mechanism with a proven bound under a transmit duty cycle limit. The LoRaWAN relay pattern (CAD plus long preamble) is the nearest practical tool and it is specified for one hop with fixed roles.
2. **Merging two slot tables.** Every TDMA source either assumes a common clock from the start (USAP, FPRP, AIS with satellite time) or discards the loser's schedule and lets its nodes join one by one. Nobody describes how a coordinator absorbs N nodes at once, how the superframe grows to hold them, or what the join storm costs under a duty cycle limit. With a slot table derived from join order, the order in which the loser's nodes rejoin also decides their slots, and no source addresses that.
3. **Networks on different channels or spreading factors.** All merge mechanisms found assume both networks can demodulate each other's beacons. A LoRa receiver set to one spreading factor does not hear another. No source treats cross-parameter discovery.
4. **Proofs under concurrent change.** Malpani and others prove only the single-change algorithm. Vasudevan and others prove a "weak" form of self-stabilisation. Thread's rule is specified and tested without a published proof that was found. No source proves freedom from oscillation when three or more partitions meet at once, or when the border link is lossy and asymmetric.
5. **The losing coordinator's in-flight state.** JGroups states plainly that application state is the application's problem. Thread clears router tables. No source says what happens to queued messages, pending acknowledgements or address assignments of the losing network during the switch.
6. **Identifier collision between unrelated networks.** Zigbee detects it with the long identifier and runs away. Nobody describes two unrelated networks with the same short identifier that should stay separate while a third related partition should merge, all on one channel.
7. **Trust.** Automatic merge is only defined inside one credential domain. A beacon that claims a higher rank is an obvious attack on any "higher wins" rule. RFC 8180 notes that a node without keys "may mistake a fake EB for a legitimate one". Bluetooth Mesh bounds the damage with a jump limit and a rate limit. No source combines an authenticated merge decision with frames as small as 51 bytes.
8. **Energy fairness of the merge rule.** "Larger wins" minimises the number of nodes that must rejoin, and only Motorola (as an alternative embodiment) and AIS use size. Measuring size costs beacon bytes. No source compares decision rules by total energy or airtime spent on the merge.
9. **Time to merge on long superframes.** All measured figures come from systems with periods of seconds. With hop-by-hop relaying of one beacon per superframe, a countdown or flood through H hops takes at least H superframes, which at 15 minutes each is hours. No source studies this regime.
