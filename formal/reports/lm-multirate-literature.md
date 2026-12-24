# Multi-rate slots and bulk transfer in low-power mesh networks: literature survey

Date: 2026-12-24. Scope: protocols that use different radio configurations (data rate, spreading factor, bandwidth, channel) in different slots, links or phases, and how low-power networks move large objects (images, firmware, files). The target is a LoRa mesh with one coordinator, a TDMA superframe with relayed sync beacons, a slot table, distance-vector routing, SX126x or SX127x radios, one fixed SF, bandwidth and frequency for the whole network, 1% duty cycle in EU868, sleeping battery nodes and frames of 51 to 242 bytes.

How to read the evidence labels:

- **[full]** means the full text was opened and the cited passage was read.
- **[page]** means a documentation or web page was opened and read through a summarising reader.
- **[abstract]** means only the abstract or a short extract was read.
- **[cited]** means the number comes from another paper that cites the original, and the original was not opened.

Every link in a section was opened during this survey. Sources that could not be opened are listed without a link in the Gaps section.

## Summary table

| System | What varies | How it is agreed | Safe fallback | Measured gain | Lesson for us |
|---|---|---|---|---|---|
| LoRaWAN ADR | SF and TX power per device | Network server decides from the last 20 uplinks and sends a command. Device follows | Device steps power then SF up after 64 uplinks with no downlink | Simulated convergence of about 3.3 h for 100 nodes and more than 50 h for 4000 nodes | Slow closed loops fail when links degrade. Keep a robust default and step down to it fast |
| LoRaWAN FUOTA (Class C or B session) | Data rate and frequency for one timed multicast session | Unicast setup commands, each acknowledged, plus clock sync. Session has start time and timeout | Timeout returns the device to Class A. FEC covers lost fragments. Status poll finds stragglers | Simulated: DR5 about 30 times faster and cheaper than DR0 but reaches 45% of devices in one pass. Hardware model: DR0 costs 167 times the energy of DR6 for 120 kB | Announce a bounded session in the robust mode. Run the bulk in a fast mode. Always carry a timeout |
| LoRaWAN fragmentation FEC | Redundancy ratio | Sender picks it. Receiver needs any M independent fragments | Systematic code. First M fragments are plain data | 10% redundancy tolerates roughly 10% loss | Erasure coding replaces per-fragment ACKs in multicast and under duty cycle |
| LoRaWAN relay (TS011) | Rate and frequency of the frame that follows a wake-up frame | Wake-on-radio frame announces them. Relay answers with WOR-ACK | Fixed default WOR channel and SF per region | None reported in the sources read | "Short robust announcement, then payload in the announced config" is standardised for LoRa |
| LR-FHSS | Carrier frequency inside one packet | Header replicas carry the hop seed. No prior agreement | Header sent 2 or 3 times | Simulated network capacity 15 to 36 times a LoRa DR0 network. Per-device rate does not rise | Self-describing headers remove the agreement problem. Uplink only and needs gateway hardware |
| Inter-SF interference | n/a | n/a | n/a | Co-SF capture near 0 dB. Inter-SF rejection about 16 dB on average | Different SFs on the same frequency are safe only within about 16 dB of each other. Near-far breaks it |
| LoRaBlink | Nothing. One SF | Beacon epoch with slots | Listen until a beacon is heard | 80% delivery over 2.3 h with 6 nodes | CAD reports false activity on adjacent SF and BW combinations |
| CottonCandy | Private channel per parent | Announced on a public channel at the start of each duty cycle | Public channel is always the rendezvous | Simulated delivery above 90% for 100 nodes | Common control channel plus private data channels |
| Meshtastic | Nothing inside one mesh | Out of band. QR code or URL carries the preset | Factory default LongFast | None | The largest deployed LoRa mesh keeps one preset per channel |
| 6TiSCH (6P + MSF) | Number of cells per link, channel offset | Two-step or three-step transaction with sequence numbers, committed on link-layer ACK | Autonomous cell from a hash of the address. Minimal cell. CLEAR on mismatch | None in the RFCs | Keep a hash-derived always-on cell so negotiation can never be locked out |
| Multi-PHY 6TiSCH (g6TiSCH, 6DYN) | PHY per cell and slot length per PHY | Three spare bits in the 6P cell options and in the beacon link options | Slowest, longest-range PHY carries beacons and autonomous cells | Single PHY testbed: FSK 100% delivery and 1.6 years, O-QPSK 98% and 15.1 years. g6TiSCH same reliability as FSK-only [cited] | A slow slot equals N fast slots. Beacons stay on the robust PHY |
| IEEE 802.15.4 DSME | Slot and channel per link | Three-message handshake. Response and notify are broadcast so neighbours learn | Expiration counter frees dead slots. Duplicate allocation notification | Simulated: about twice the traffic of CSMA/CA | Idle expiry is needed. A lost third message leaves half-open state |
| WirelessHART | Channel per slot, routes | Central network manager distributes schedule and graphs | Backup paths in shared slots | None in the source read | Central schedules are predictable and scale poorly |
| Wi-SUN FAN 1.1 mode switch | PHY of one unicast data frame | Capability list in an information element. A short mode-switch frame on the base PHY precedes the data frame | Receiver timeout returns to base PHY. Sender disables it per neighbour after repeated failure. Broadcast never switches | Vendor documentation only. No independent measurement found | Closest standard to "switch rate for a burst". Per-frame announce, per-neighbour capability, automatic disable |
| Bluetooth LE PHY update | PHY of a connection | Request, response, update indication that takes effect at a future event | Connections always start on LE 1M. Refusal keeps the current PHY | None in the sources read | Switch at an agreed future instant. Start robust |
| Bluetooth Mesh BLOB transfer | Push or pull mode, block and chunk size | Client reads each server's capabilities and takes the common minimum | Per-block checkpoint. Timeouts on both sides | Ideal 100 kB in 10 to 15 minutes | Pull mode lets sleeping nodes set the pace. Block-level checkpoints |
| Zigbee OTA | Request pace, block size | Client pulls blocks. Server answers | Client drives, so a sleeping client just asks later | 400 kB at one block per 5 s takes more than 4 hours | Receiver-driven pull suits sleepy nodes |
| Flush | Sending rate per hop | Rate fields snooped from forwarded packets | End-to-end selective NACK | Reliable bulk over 48 hops | On one channel a line carries at most 1/3 of the link rate |
| PIP and P3 | Channel per hop | Connection setup along the path | P3 adds sender diversity | PIP up to 63 kbps [cited]. P3 178.5 kbps against 31 kbps for PIP | Channel per hop removes the 1/3 limit. One bad hop stalls a pipeline |
| Deluge, MNP, Trickle | Advertisement rate | Trickle timers, page-by-page | Continuous background advertising | Deluge near 90 bytes/s [abstract] | Trickle for the "new version exists" signal. Pages for restart |
| ETT, WCETT, 802.11s airtime | Link rate in the route cost | Metric is airtime for a test frame at the link rate, divided by success probability | Not applicable | WCETT 89% above ETX and 254% above hop count with two radios | If rate varies per link the routing metric must be airtime |
| Delta updates | Size of the object | Patch built offline against a known base version | Full image | 2.5 to 18 times less time and energy for minor updates | Shrinking the object beats raising the rate |
| ETSI EN 300 220 | Sub-band and access rule | Regulation | Not applicable | 869.4 to 869.65 MHz allows 10% and 500 mW. Polite access allows 100 s per hour per 200 kHz | The cheapest tenfold gain is a different sub-band for the bulk phase |
| SX126x and SX127x | Frequency, SF, bandwidth | Register writes | Not applicable | Hop time 20 to 50 µs. Image calibration about 10 ms on SX127x | Switching cost is negligible next to LoRa airtime and to our guard times |

## LoRaWAN

### Data rates and ADR

Mechanism. Each device has its own data rate (an SF and bandwidth pair) and transmit power. The gateway demodulates all SFs at once, so no slot or frame needs to announce the SF. The network server looks at recent uplinks, computes the margin between the measured SNR and the SNR needed at the current rate, and commands a faster rate or lower power. The Things Stack uses the 20 most recent uplinks and the best gateway's SNR for each ([TTN ADR page](https://www.thethingsnetwork.org/docs/lorawan/adaptive-data-rate/), [page]).

Agreement and missed agreement. The server sends a MAC command and the device applies it. The device protects itself with a backoff. After a number of uplinks with no downlink (64 by default per the TTN page) it asks for a reply, and with continued silence it raises power to maximum and then raises SF step by step ([Li, Raza, Khan, GLOBECOM 2018](https://ar5iv.arxiv.org/html/1808.09286), [full]).

Measured behaviour. Li et al. simulated the standard algorithm with one packet per 10 minutes. Convergence took about 200 minutes for a 100-node network, which is the floor set by needing 20 packets, and more than 3000 minutes for 4000 nodes. The slowest case is a link that got worse, because the node must lose many packets before it steps up. The gateway's 1% duty cycle also blocks the downlink commands in large networks. Reducing the delay between backoff steps helped the most.

Failure modes. ADR is a slow loop. The TTN page tells mobile devices to switch ADR off. A rate chosen under good conditions strands the device when conditions change, and recovery is measured in hours.

What transfers. A mesh has no always-listening multi-SF gateway, so per-device ADR as designed for LoRaWAN does not apply directly. The lesson that does apply: the downward move to a faster rate may be slow and conservative, and the move back to the robust rate must be fast and local, with no message required.

### Class B, Class C and the FUOTA stack

Mechanism. Firmware update over the air is built from three application-layer packages on top of Class A, described and evaluated in [Abdelfadeel, Farrell, McDonald, Pesch, 2020](https://arxiv.org/abs/2002.08735) ([full]):

1. Clock synchronisation. The device sends its time, the server returns a correction. Accuracy is about one second.
2. Remote multicast setup. `McGroupSetupReq` delivers group keys. `McClassCSessionReq` then defines a session: start time (GPS epoch seconds), timeout, data rate and channel. A Class B variant adds the ping slot periodicity. Each command is unicast and acknowledged.
3. Fragmented data block transport. `FragSessionSetupReq` gives the number of fragments, fragment size, coding algorithm and padding.

At the declared time every device in the group opens a continuous receive window on the announced data rate and channel. The server sends all fragments, then the redundancy. A device that has reconstructed the block returns to Class A. Class B uses beacons every 128 s and ping slots of 30 ms, with a period of 0.96 × 2^p seconds.

The FEC. The [fragmentation specification v1.0.0](https://lora-alliance.org/wp-content/uploads/2020/11/fragmented_data_block_transport_v1.0.0.pdf) ([full]) defines a systematic parity-check code after Gallager. The first M fragments are the plain data. Later fragments are XORs of pseudo-random subsets of the data fragments, built from a PRBS so both sides derive the same matrix from the fragment index. The receiver needs M linearly independent fragments. The specification's own wording is that 10% redundancy lets the receiver lose roughly 10% of frames. A `FragSessionStatusReq` can be sent unicast or multicast. Devices spread their answers over a random delay set by `BlockAckDelay`, and the answer reports how many fragments are still missing.

Agreement and missed agreement. The session parameters are agreed one device at a time, with an ACK each, before the session starts. The start time must be far enough in the future for every device to finish setup. A device that missed the setup simply does not take part. A device that loses sync or misses fragments is covered by the redundancy, then by the session timeout that sends it back to Class A, and finally by the status poll.

Measured results.

- Motivation number from Abdelfadeel et al.: a 50 kB image at DR2 with 51-byte payloads needs about 1004 downlinks and about 17 hours for one device under 1% duty cycle with Class A only.
- Simulation (FUOTASim, 100 devices, one gateway, the 10% downlink channel). Update time and device energy at DR0 are almost 30 times the DR5 values. The paper's conclusion paragraph says "30% reduction", which contradicts its own figures and section text. The figures support the factor of 30. DR5 reaches only 45% of the devices in one pass because the rest are out of range at SF7, where DR0 reaches all. The authors still judge about 30 sessions at the fastest rate to be better than one session at the slowest.
- Class B takes 17% longer than Class C and uses up to 550 times less device energy, because Class C keeps the receiver on for the whole session.
- The setup phase is the bottleneck. 97.8% of setup losses came from the gateway's own duty cycle limit, and a device in a 100-device network sent about 94.7 uplinks where 7 would be the minimum.
- Hardware-based model ([van Nieuwamerongen, TU Delft MSc thesis, 2021](https://repository.tudelft.nl/file/File_2967359a-7b16-44f9-88fe-d2e50cc3e0e2), [full, conclusions and key tables]). Power model from real measurements, scaling experiments with 15 to 100 devices. For a 120 kB image DR0 used 167 times the energy of DR6, a difference of 337 J. Even at DR0 that is 0.73% of a 12.96 Wh battery. Multicast at a 10% duty cycle made the gateway lose almost 20% of downlinks meant for devices that were not being updated, because one radio cannot serve both. The thesis recommends a dedicated gateway for updates and a session start time so devices can sleep until the data begins.
- Analysis and MATLAB simulation ([Borkotoky, 2025](https://arxiv.org/html/2508.10588v1), [page]). A 10 kB image as 200 fragments of 50 bytes to 100 devices within 1 km takes 15 to 36 hours on average depending on the SF strategy. A scheme that sweeps several SFs was fastest on average (15.3 h). A fixed SF12 is up to 23 times slower for devices near the gateway.

What transfers.

- The shape "agree a bounded session over the normal robust channel, run the bulk in a different configuration, fall back on a timer" is the standard LoRa answer and maps onto a superframe directly.
- Erasure coding is what makes multicast bulk workable under duty cycle. Per-fragment ACKs cost uplink airtime from every receiver.
- The setup phase costs more than expected. Any design should fold the setup into as few messages as possible.
- A fast rate reaches fewer nodes. In a mesh this turns into a per-hop question: the bulk session can only use a rate that the specific link supports.
- While a node is in a bulk session it is deaf to normal traffic. The Delft measurement of 20% lost downlinks is the single-radio cost made visible.

### LR-FHSS

Mechanism. An uplink-only modulation that hops inside one packet across 488 Hz subcarriers of a 137 kHz or 336 kHz channel. The header is sent 2 or 3 times (0.233 s each) and carries a 9-bit seed. The gateway hashes the seed with the fragment number to get each hop frequency. Payload fragments last about 50 ms ([Boquet et al., 2020](https://ar5iv.arxiv.org/html/2010.00491), [page]).

Agreement. None in advance. The frame describes itself. A receiver that misses every header copy loses the packet.

Gain. Simulation, ideal channel. Physical rates are 162 and 325 bit/s, so a single device sends fewer packets per hour than with LoRa DR5. Network capacity for the whole EU band rises 15 to 36 times over a LoRa DR0 network because hundreds of packets overlap without loss.

What transfers. Little for a mesh of SX126x nodes. Nodes can transmit LR-FHSS and cannot receive it. The idea worth keeping is the self-describing header.

### LoRaWAN relay (TS011)

Mechanism. A battery relay sleeps and runs channel activity detection periodically. An end device first sends a wake-on-radio (WOR) frame with a long preamble (up to 1 s). The WOR frame carries the frequency and data rate that the following uplink will use. The relay answers with a WOR-ACK that carries its CAD period, a timing offset, its crystal accuracy and the data rate it will use to forward. The device then sends the real uplink, and the relay forwards it wrapped in a normal LoRaWAN frame. In EU868 the WOR and WOR-ACK channels sit in the 865 MHz range at SF9 and 125 kHz ([TTN relay page](https://thethingsnetwork.org/docs/lorawan/lorawan-relay), [page]).

Agreement and missed agreement. The WOR exchange is a per-frame two-way handshake on fixed default channels. The page does not say what the device does when no WOR-ACK arrives. A relay serves at most 16 devices.

What transfers. This is a standardised LoRa instance of "a short robust frame announces the radio configuration of the next frame". The WOR-ACK also shows which facts the receiver must return for the sender to hit its window later: period, offset and clock accuracy.

## Multi-SF and multi-channel LoRa research

### Quasi-orthogonality and its limits

Finding. Signals with different SFs on the same frequency do not fully ignore each other. [Croce et al., IEEE Communications Letters 2018](https://zenodo.org/record/2571611) ([abstract]) showed by analysis and with commercial devices and software radios that a packet can be lost to an interferer on another SF when the interferer is strong enough, and concluded that giving higher SFs to distant users may fail to improve their capacity in a congested network. [Afisiadis et al.](https://ar5iv.arxiv.org/html/1905.11252) ([page]) summarise the thresholds from that work as 0 dB for the same SF and an average of minus 16 dB for different SFs.

Meaning. A receiver decodes its own SF as long as a foreign-SF signal is no more than about 16 dB stronger. In a mesh, a neighbour 10 m away transmitting on another SF can easily be 30 dB or more above a wanted signal from 2 km away. Different SFs in the same slot on the same frequency are therefore unsafe unless the scheduler knows the geometry. Different frequencies do not have this problem.

A second limit comes from [Bor, Vidler, Roedig, EWSN 2016](https://www.ewsn.org/file-repository/ewsn2016/361_366_bor.pdf) ([full]). On an SX1272, CAD detected a carrier on the correct SF and BW at least 97% of the time with a false positive rate of 0.092% on a silent channel. CAD also fired on transmissions using adjacent SF and BW combinations, up to 99% of the time for some pairs. A network that mixes SF and BW combinations and uses CAD to decide whether a slot is busy will wake up for traffic it cannot decode.

### LoRaBlink

Mechanism. Beacons flood from the sink and mark an epoch of N slots. The first slots carry beacons, the rest carry data. Nodes transmit concurrently in a slot and rely on capture. One SF for the whole network. Measured: one of two concurrent transmissions is received with high probability when their offset is within 3 symbol periods. Six nodes, SF12, 125 kHz, 5 minute epoch, 80% delivery over 2.3 hours ([Bor et al.](https://www.ewsn.org/file-repository/ewsn2016/361_366_bor.pdf), [full]).

What transfers. It is the closest published relative of a beacon-relayed slotted LoRa mesh and it does not vary the rate. A node that has no beacon listens until it hears one, which is the simplest fallback that exists.

### CottonCandy

Mechanism. A tree rooted at a gateway. Nodes hibernate between scheduled duty cycles. Each node picks a private channel for talking to its children. At the start of every duty cycle, nodes announce the cycle timing and their private channel on a public channel shared by all. A new node listens on the public channel, learns both facts, sleeps to the next cycle and then contacts its parent on the private channel ([Liebeherr et al., magazine article](https://www.comm.utoronto.ca/~jorg/archive/papers/CottonCandy-Magazine.pdf), [full, text extraction was poor]).

Result. The article reports simulated delivery above 90% for all nodes in a 100-node network over several hundred square kilometres.

What transfers. The public channel is the invariant. Every node can always return to it. Per-parent configuration is learned there and never assumed.

### Reviews of multi-hop LoRa

[Cotrim and Kleinschmidt, Sensors 2020](https://www.mdpi.com/1424-8220/20/15/4273) ([page]) review about twenty multi-hop LoRa proposals. Only one in their list makes SF a scheduling dimension: Zhu et al. split a mesh into subnets by SF so the subnets transmit in parallel. The review gives no numbers for it. The others keep one configuration or do not state it.

### Meshtastic

The [radio settings documentation](https://meshtastic.org/docs/overview/radio-settings/) ([page]) lists nine standard presets from Short Turbo (SF7, 500 kHz, 21.88 kbps, 140 dB link budget) to Long Moderate (SF11, 125 kHz, 0.34 kbps, 156 dB). The default is LongFast (SF11, 250 kHz, 1.07 kbps, 153 dB). Nodes must share the frequency slot to hear each other, and the channel URL or QR code carries the LoRa settings so a group configures them identically. In EU868 the default slot is 869.525 MHz.

The page does not give a reason for one preset per channel. The practical reason follows from the radio: a LoRa receiver listens for one SF and bandwidth at a time, a flooding mesh has no schedule that could tell a node which preset to listen for, and so a node on another preset is deaf. Note also the frequency choice. 869.525 MHz lies in the sub-band that allows 10% duty cycle and 500 mW (see the regulation section).

## IEEE 802.15.4 TSCH and 6TiSCH

### 6P: adding cells on demand

Mechanism ([RFC 8480](https://www.rfc-editor.org/rfc/rfc8480.html), [page]). Two neighbours add, delete or relocate cells with a transaction. In the two-step form A sends a request with a list of candidate cells and B answers with the cells it accepts. In the three-step form B proposes and A confirms. Commands are ADD, DELETE, RELOCATE, COUNT, LIST, SIGNAL and CLEAR. Cell options mark a cell as TX, RX or shared.

Agreement and missed agreement.

- Each side locks the candidate cells during the transaction. B commits when it gets the link-layer ACK for its response.
- A per-neighbour sequence number increases by one per transaction. It resets to 0 on reboot and after CLEAR. A request with an unexpected number is an inconsistency, answered with `RC_ERR_SEQNUM`.
- A timeout cancels a transaction on the side where it expires.
- Only one transaction per direction at a time.
- CLEAR removes all cells with that neighbour and is never refused for sequence reasons.

### MSF: the scheduling function

Mechanism ([RFC 9033](https://www.rfc-editor.org/rfc/rfc9033.html), [page]).

- Autonomous cells. Every node keeps one receive cell whose slot and channel offset come from a hash of its own address. A sender installs a matching transmit cell on demand by hashing the destination address. No negotiation is needed, and CLEAR must not remove the receive cell.
- Negotiated cells. Added with 6P toward the routing parent. Counters run over 100 elapsed cells. More than 75 used means add one cell. Fewer than 25 used means delete one.
- Collision housekeeping. Once a minute, a cell whose delivery ratio is more than 50 points below the best cell to the same neighbour is relocated.
- Inconsistency. On a sequence number error the node sends CLEAR and removes every cell with that neighbour. On other errors it quarantines the neighbour for 5 minutes or waits 30 to 60 s and retries.
- A joining node listens on a random channel for beacons, joins through an autonomous cell, then negotiates its first dedicated cell.

What transfers. The autonomous cell is the important idea. There is always one rendezvous per node that depends on nothing except the node's address and the slotframe length, so a failed negotiation can never isolate a pair. The 75 and 25 thresholds give hysteresis for adding and removing capacity. "On doubt, clear everything with that neighbour and start again from the autonomous cell" is a blunt and provably terminating recovery rule.

### Multi-PHY TSCH

Single-PHY baseline. [Rady, Lampin, Barthel, Watteyne, Sensors 2020](https://www.mdpi.com/1424-8220/20/17/4989) ([page]) ran 6TiSCH on 42 OpenMote B boards in an office building, 90 minutes per PHY, the same 40 ms slot for all three:

| PHY | Rate | End-to-end delivery | Latency (90% of data) | Formation (90% joined) | Battery life (2 AA, computed) |
|---|---|---|---|---|---|
| O-QPSK 2.4 GHz | 250 kbps | 98.08% (min 73.3%) | 35 s | 11 min | 15.1 years |
| FSK 868 MHz | 50 kbps | 100% | 10 s | 7 min | 1.6 years |
| OFDM 868 MHz | 800 kbps | 99.84% (min 93.8%) | 25 s | 9 min | 6.9 years |

The long-range slow PHY wins on reliability, latency and formation time because the network is shallower. It loses battery life by a factor of nine because every frame takes longer on air. The authors conclude that the best network mixes PHYs per frame.

Mixing PHYs. [6DYN, Rady et al., Sensors 2021](https://www.mdpi.com/1424-8220/21/5/1611) ([page]) describes both their earlier g6TiSCH and the refinement:

- g6TiSCH uses all three PHYs with one slot length of 40 ms, sized for the slowest. That wastes 30 ms of each OFDM slot and 20 ms of each O-QPSK slot. It is reported to match the reliability of an FSK-only network while using FSK on only 20% of links ([cited] through the 6DYN paper).
- 6DYN sets the slot to the fastest PHY's need (10 ms). A slower PHY takes consecutive slots: 20 ms for O-QPSK, 40 ms for FSK. Durations are multiples of each other on purpose.
- Agreement. The three spare bits of the 6P cell options byte carry the PHY index when a cell is negotiated. The same three bits in the beacon's link information tell a joining node which PHY each minimal cell uses.
- Fallback. Beacons and autonomous cells always use FSK 868 MHz, the slowest and longest-range PHY. A node that has not joined listens there.
- The neighbour table holds one row per (address, PHY) pair, so routing sees each PHY as a separate neighbour with its own cost.
- Cost. 5 kB more flash. The paper shows logic analyser traces of a 4-node network and gives no performance numbers. The evaluation is listed as future work. It also does not describe what happens when the two ends disagree about a cell's PHY.

Also cited in 6DYN: Brachmann et al. (2019) ran TSCH in sub-GHz with beacons at 1.2 kbps and data at 1000 kbps, with a channel duty cycle of 2% for beacons against 0.1% for data ([cited]).

What transfers. This is the nearest published design to "slots with different SF in one superframe". Three rules carry over almost unchanged: the control plane stays on the most robust configuration, the PHY is an attribute of a negotiated cell and travels in the negotiation message, and a slow slot is an integer number of fast slots. The single-PHY measurement also carries a warning: in a multi-hop network the slow long-range PHY gave the best latency because it needed fewer hops.

## IEEE 802.15.4 DSME

Mechanism ([Kauer, Köstler, Turau](https://ar5iv.arxiv.org/html/1806.10521), [page]). A superframe has a beacon slot, a contention period of 8 slots and 7 guaranteed time slots (GTS) that can sit on different channels. A multi-superframe repeats 2^(MO−SO) superframes. With "CAP reduction" only the first superframe keeps its contention period.

Agreement. A three-message handshake per hop, carried in the contention period:

1. Request from A to B with a bitmap of the slot and channel pairs A sees as free.
2. Response from B, broadcast, so B's neighbours record the choice.
3. Notify from A, broadcast, so A's neighbours record it too.

Missed agreement. If a response or notify is lost and a neighbour later picks the same slot, a "duplicate allocation notification" undoes it. Each end counts idle occurrences of a slot (missed receptions or missed ACKs) and deallocates at a threshold. The default threshold of 7 was too small in practice and the authors used 50. The paper lists open problems: a lost notify leaves the slot recorded at one end only, a node that dies leaves slots blocked at its neighbours, and removing a slot can wrongly free it in a neighbour's bitmap.

Measured. In simulation DSME with CAP reduction carried about twice the traffic at which CSMA/CA degrades. At a larger multi-superframe order the remaining contention period became too small for the management traffic and delivery collapsed. On a testbed a 6-node line formed in about 40 s.

What transfers. A distributed slot handshake needs idle expiry at both ends and a rule for the half-open case. The control period must be sized for the management traffic that a larger data period generates. Shrinking it to make room for data broke the network in this study.

## WirelessHART and ISA100

Mechanism ([Wu et al., IoTDI 2016, network model section](https://cps-cse.media.uconn.edu/wp-content/uploads/sites/2687/2019/11/WirelessHART-intro.pdf), [full, model section]). A central network manager collects the topology, computes routes and the transmission schedule and sends them to every device. Time is divided into 10 ms slots. Up to 16 channels are used and only one transmission is scheduled per channel per slot across the network. Graph routing gives each node on the primary path a backup next hop. The manager assigns two dedicated slots per primary link (one transmission, one retry) and a shared slot for the backup link.

Agreement and fallback. The schedule is pushed from the centre. A device that lost it has to be reprogrammed by the manager. The paper states the trade: predictability and visibility at the cost of scalability.

What transfers. Our network already has a coordinator, so centrally granted bulk slots are natural. The redundancy pattern (dedicated slot, dedicated retry, shared backup) is a reference for how much slack an industrial standard reserves per link. ISA100 was not researched from a primary source (see Gaps).

## Wi-SUN FAN mode switch

This is the closest standardised mechanism to "switch rate for a burst".

Mechanism, from the vendor documentation of an implementation ([Silicon Labs Wi-SUN mode switch](https://docs.silabs.com/wisun/latest/wisun-mode-switch/), [RAILtest mode switch procedure](https://docs.silabs.com/wisun/2.11.0/wisun-phy-mode-switch-with-railtest/03-railtest-script-to-use-mode-switch), [introduction](https://docs.silabs.com/wisun/2.8.0/wisun-phy-mode-switch-with-railtest/01-introduction), all [page]):

1. The network runs on a base PHY, which is FSK (for example 50 kbps). Every node is always able to receive on it.
2. Each node advertises the list of PHY modes it supports in an information element (POM-IE). A node works out which modes it shares with each neighbour.
3. To send one unicast frame faster, the sender first transmits a mode switch PPDU on the base PHY. It consists of a special PHY header that names the new PHY mode. It is sent in broadcast manner with no address.
4. The data frame must follow on the new PHY within 1.5 ms.
5. The receiver, on getting the mode switch header, retunes and waits for the data frame.

Rules.

- Mode switch applies to unicast only. "Broadcast always uses Base PHY."
- Both peers must advertise the target PHY.
- Supported switches are FSK to a faster FSK and FSK to OFDM. Candidate rates in the documentation go from 100 kbps to 2400 kbps.
- The Wi-SUN mode switch differs from the mode switch in IEEE 802.15.4-2020.
- FAN 1.1 also defines a MAC-level negotiation (MDR). The pages read only name it.

Missed agreement.

- The receiver ends the switch when no data frame arrives in time, when the frame has a CRC error or when the frame is addressed to someone else. It then goes back to the base PHY.
- The sender keeps per-neighbour statistics. When retries are four times the successes over time, mode switch is disabled for that neighbour, the node falls back to the base PHY and the application gets a fallback indication.

Gain and cost. No independent measurement was found. The cost is one extra short frame per data frame plus the settling time, and every neighbour that hears the mode switch header may retune for a frame that is not for it.

What transfers.

- Capability is advertised per node and intersected per neighbour. No network-wide agreement is needed.
- The announcement is per frame and travels on the base configuration, so a receiver never has to remember state to be reachable.
- Failure handling is local and needs no message: a receiver timeout and a sender-side counter.
- Broadcast, discovery and sync never leave the base configuration.
- The 1.5 ms gap is possible because FSK and OFDM frames are short. With LoRa the announcement frame itself costs tens of milliseconds at the robust SF, so a per-frame announcement only pays off before a long burst.

## Bluetooth

### LE PHY update procedure

Mechanism ([TI BLE5 stack guide](https://software-dl.ti.com/lprf/simplelink_cc2640r2_latest/docs/ble5stack/ble_user_guide/html/ble-stack-5.x/phy-2mbps.html), [page]). A connection always forms on the LE 1M PHY. Either side may then ask for 2M. The two exchange their PHY preferences (request and response) and the central sends an update indication. The change happens only when both preferences allow it. When the peer does not support it, the initiator gets a completion event with an error and the connection keeps its PHY. The same guide notes that 2M has a lower link budget at the same power. The update takes effect at a connection event counter value announced in the indication. That detail comes from search results on vendor forums and was not confirmed in a page opened here.

What transfers. Start robust, negotiate, switch at an announced future instant, and keep the old configuration when the answer is no. The future instant is what a superframe number gives us for free.

### Bluetooth Mesh BLOB transfer

Mechanism ([Zephyr BLOB transfer models](https://docs.zephyrproject.org/latest/services/connectivity/bluetooth/api/mesh/blob.html), [page]). A binary object is split into blocks, and each block into chunks that fit one message.

- Push mode. The client sends all chunks of a block unacknowledged to all servers, then asks each server what is missing and resends. It moves to the next block only when every server has the current one.
- Pull mode. Each server asks for a few chunks at a time at its own pace. It is meant for Low Power Nodes.
- Before the transfer the client reads every server's capabilities and uses the largest block and chunk sizes that all of them accept.
- Timeouts on both sides derive from one shared base value: 10 × (base + 1) seconds on the server.

Numbers. The documentation gives an ideal rate of up to 1 kbps, about 10 to 15 minutes for 100 kB, and warns that real networks can be several orders of magnitude slower.

What transfers. Two-level framing (block as checkpoint, chunk as unit) bounds the bitmap a node has to keep and report. Pull mode is the answer for a node that sleeps: it asks when it is awake. A capability query before the transfer sets the parameters to the weakest member.

## Zigbee OTA

Mechanism ([Espressif Zigbee SDK, OTA Upgrade cluster](https://docs.espressif.com/projects/esp-zigbee-sdk/en/latest/esp32c6/user-guide/zcl_ota_upgrade.html), [page]). The server may announce an image with Image Notify. The client asks with Query Next Image, then pulls the file with Image Block Requests. Each response carries one block (223 bytes in the example). After verifying the whole image the client sends Upgrade End. A query jitter value makes only a random share of clients respond to a broadcast notify. The image has a header with manufacturer, type and version, and optional signature and integrity elements.

Pace. The client's block request carries a delay field in milliseconds. In a [Nordic developer thread](https://devzone.nordicsemi.com/f/nordic-q-a/53383/the-block-request-delay-and-maximum-data-size-attributes-for-the-zigbee-ota-upgrade) ([page], forum quality) a developer estimates more than four hours for a 400 kB image at one block per 5 seconds. Espressif reports about 8.1 kB/s after tuning on a direct link.

What transfers. Receiver-driven pull works for sleepy devices without any session state on the sender. Jitter on the reply to a broadcast announcement avoids a storm. Thread OTA was not researched (see Gaps).

## Bulk transfer in sensor networks

### Flush

Mechanism ([Kim et al., Berkeley tech report 2006](https://www2.eecs.berkeley.edu/Pubs/TechRpts/2006/EECS-2006-169.pdf), [full, design sections]). One flow at a time toward a sink. The sink requests an object. The source sends all packets at the highest rate that avoids interference along the path. The sink then returns the sequence numbers it is missing in a NACK, and the source resends. Link-layer retransmissions (up to five attempts) keep end-to-end loss low so that the expensive end-to-end round is rare.

Rate control. The paper's model of a line of nodes on one channel: with one node the rate is 1, with two it is 1/2 because a relay cannot send and receive at once, and with three or more nodes and an interference range of one hop it is 1/3. A longer interference range lowers it further. Each node measures its own send time and learns its successors' delays by overhearing their forwarded packets, and the source ends up sending at the slowest interval on the path.

Measured. Reliable transfer over a 48-hop outdoor path with a 3.9% end-to-end loss rate before the NACK phase.

Finding on recovery. Hop-by-hop retransmission does the bulk of the repair. End-to-end selective NACK is kept for node failures and residual loss. Both layers are used together.

### PIP and P3

PIP assigns a different channel to each hop of a path and runs a TDMA pipeline over it, so hops transmit in parallel without interfering. It is the "pipeline" design. The original paper was not opened. [Doddavenkatappa and Chan (P3)](https://www.comp.nus.edu.sg/~chanmc/papers/p203-doddavenkatappa.pdf) ([full, introduction and related work]) report these facts about it:

- PIP reaches up to 63 kbps when every hop has a good channel ([cited]).
- "The existence of even a single bad channel on one of the hops can completely stall" the pipeline. In their 139-node testbed their own faster reimplementation of PIP averaged 31 kbps and dropped to zero goodput in 65% of cases.
- In existing pipelines the source sends only every second cycle, because a half-duplex relay alternates between receive and send.
- P3 adds several concurrent senders and receivers per stage and reached 178.5 kbps average with a minimum near 149 kbps.

What transfers. Multiple channels remove the 1/3 limit and leave the half-duplex limit of 1/2. A pipeline is as good as its worst hop and needs per-hop channel quality knowledge. For a LoRa mesh the per-hop "channel" can be a frequency. The 1/3 limit is the right planning number for a single-frequency network: an end-to-end bulk flow across three or more hops gets at most a third of one slot stream.

### Deluge, MNP and Trickle

Trickle ([RFC 6206](https://www.rfc-editor.org/rfc/rfc6206.html), [page]). Each node keeps an interval I between Imin and Imax. It picks a random time in the second half of the interval and transmits its summary only if it has heard fewer than k consistent summaries. The interval doubles each round. Hearing an inconsistent summary resets it to Imin. The rate scales with the logarithm of density, and new information spreads at link-layer speed while a quiet network sends a few messages per hour.

Deluge and MNP ([Arakadakis et al., survey](https://ar5iv.arxiv.org/html/2009.02260), [page, first 100k characters]). Deluge splits the image into pages and pages into packets. Nodes advertise the pages they hold with Trickle and fetch pages in order from a neighbour. MNP makes sure that at most one node per neighbourhood acts as a source at a time (the node with the most requesters wins) and lets the others sleep. Rateless Deluge replaces per-packet requests with random linear codes so a receiver reports only how many packets it still needs. The Deluge abstract (seen in search results only) gives nearly 90 bytes per second on Mica2dot.

What transfers. Trickle is the right tool for "a new object version exists" because it costs almost nothing when nothing changes. Page-level progress gives restart after a reboot. Sender selection matters in a dense area. Fetch, RCRT and the original PIP and Deluge papers were not opened (see Gaps).

## Rate adaptation and routing metrics in multi-hop meshes

ETT and WCETT ([Draves, Padhye, Zill, MobiCom 2004](https://www.ianakyildiz.com/bwn/CR15/reading/Routing_in_Mesh.pdf), [full, key sections]). ETT is a "bandwidth-adjusted ETX": the expected number of transmissions times the packet size divided by the link rate. WCETT adds a term for the busiest channel on the path so that paths reusing one channel are penalised. The paper opens with the problem in plain words: 802.11b radios reach further than 802.11a radios, so shortest-path routing puts most traffic on the slower links. On a 23-node testbed with two radios per node the median throughput with WCETT was 89% higher than with ETX and 254% higher than with shortest path.

802.11s airtime link metric ([Zogkou, Sgora, Vergados](https://scitepress.org/publishedPapers/2013/46343/pdf/index.html), [page], a secondary description of the standard). The default metric of HWMP is c = [O + Bt / r] × 1 / (1 − ef), with O the channel access overhead, Bt a test frame of 8192 bits, r the data rate and ef the frame error rate at that rate. The path metric is the sum over links.

The range problem. A link at a higher rate is a shorter-range link. Two things follow.

- A hop-count metric measured at the robust rate picks long hops that cannot carry the fast rate. A bulk flow would then either run slowly on the control-plane route or need a different route with more and shorter hops.
- More hops on one frequency run into the 1/3 limit. Halving the airtime per hop while doubling the hop count can make the end-to-end transfer slower.

The 6TiSCH testbed above shows the same effect from the other side: the slow PHY had the best latency because of fewer hops.

What transfers. If the rate becomes a per-link variable, the route cost has to be airtime. The neighbour table needs a quality estimate per (neighbour, rate) pair, as in 6DYN. That is the largest single change to a distance-vector design that stores one cost per neighbour.

## Fountain codes, erasure codes and delta updates

Erasure codes. The LoRaWAN code is described above. [RaptorQ, RFC 6330](https://www.rfc-editor.org/rfc/rfc6330.html) ([page, first 100k characters]) is a systematic fountain code: the encoder can produce as many symbols as needed, the source symbols are among them, and "in most cases, a set of cardinality equal to the number of source symbols is sufficient". It supports up to 56403 source symbols per block. Borkotoky's FUOTA analysis assumes a Raptor-style code and gives decoding failure probabilities of about 0.85 with exactly k fragments for his construction, so a few extra fragments are needed.

Why they matter here. With a code, the sender needs one number from each receiver (how many more fragments) in place of a bitmap, a broadcast serves receivers with different loss patterns with the same extra fragments, and the receiver can sleep through any subset of slots. The cost is XOR work and a matrix in RAM. The LoRaWAN specification has a status code for "not enough matrix memory".

Delta updates. [De Simone, Turvani, Riente, 2025](https://arxiv.org/html/2505.13764v2) ([page]) built an in-place patcher (bpatch) for an STM32WL55 node at SF9 with 112-byte fragments. Per-fragment current and reconstruction energy were measured on the node. The totals are extrapolated from fragment counts and are not end-to-end runs.

- Minor updates of a roughly 100 kB firmware compress 9 to 18 times. A full rewrite compresses 2 to 3 times at best, and the plain variant can produce a patch larger than the image.
- Full image: 975 to 1276 fragments, 114 to 149 minutes, 12.2 to 15.9 mAh. Patch: 69 to 395 fragments, 8 to 46 minutes, 0.86 to 4.93 mAh. Time reduction 2.47 to 18.1 times.
- Reconstruction on the node takes about 5 s and about 16 µAh, three orders of magnitude below the radio energy.
- bsdiff patches are near the size of the firmware before bzip2 compression, which a small MCU cannot afford to undo.

What transfers. For firmware the measured gain of a delta (2.5 to 18 times) is of the same order as the gain from moving SF12 to SF7 and has no range penalty. It does nothing for images and sensor files.

## Regulation

### ETSI EN 300 220, 863 to 870 MHz

Source: the official texts, [EN 300 220-2 V3.2.1](https://www.etsi.org/deliver/etsi_en/300200_300299/30022002/03.02.01_60/en_30022002v030201p.pdf) (annex B band table) and [EN 300 220-1 V3.1.1](https://www.etsi.org/deliver/etsi_en/300200_300299/30022001/03.01.01_60/en_30022001v030101p.pdf) (clause 5.21.3), both [full, cited clauses]. The band table was read from a text extraction that lost its column layout, so the row assignments below are my reconstruction and should be checked against the PDF before any compliance decision.

| Band | Frequencies | Max power | Access rule |
|---|---|---|---|
| K | 863 to 865 MHz | 25 mW e.r.p. | 0.1% duty cycle or polite spectrum access |
| L | 865 to 868 MHz | 25 mW e.r.p. | 1% duty cycle or polite spectrum access |
| M | 868.0 to 868.6 MHz | 25 mW e.r.p. | 1% duty cycle or polite spectrum access |
| N | 868.7 to 869.2 MHz | 25 mW e.r.p. | 0.1% duty cycle or polite spectrum access |
| P | 869.4 to 869.65 MHz | 500 mW e.r.p. | 10% duty cycle or polite spectrum access |
| Q | 869.7 to 870.0 MHz | 5 mW with no duty cycle requirement, or 25 mW with 1% or polite spectrum access | |

Duty cycle is assessed over 1 hour across the operational band unless stated otherwise (EN 300 220-1).

Polite spectrum access (listen before talk plus adaptive frequency agility) replaces the duty cycle where the table allows it. Table 48 of EN 300 220-1 gives the limits:

- Minimum clear channel assessment interval 160 µs. Dead time between listening and transmitting at most 5 ms.
- Maximum single transmission 1 s. Maximum transmission dialogue or polling sequence 4 s.
- Maximum cumulative on-time 100 s per hour per 200 kHz of spectrum.
- Minimum off time on the same frequency 100 ms.
- A note states that longer accumulated transmission time is possible with more AFA channels.

Consequences.

- 100 s per hour is 2.8%, against 36 s per hour at 1%. Spread over several 200 kHz channels the total grows with the channel count.
- The 1 s cap on a single transmission excludes long frames at high SF. A LoRa frame of a few tens of bytes at SF11 or SF12 and 125 kHz already exceeds 1 s (the LoRaBlink paper gives 991 ms for a 10-byte payload at SF12). Polite access is therefore a tool for the fast rates.
- LoRa's below-noise reception means a plain RSSI check is a weak listen-before-talk. The standard sets a threshold test, and whether CAD satisfies it was not researched.
- Band P gives ten times the airtime and twenty times the power of band M in a single 250 kHz channel. Meshtastic's EU868 default and the LoRaWAN RX2 downlink channel (869.525 MHz) both sit there.

### FCC 15.247, 902 to 928 MHz

Source: the regulation text at [Cornell LII, 47 CFR 15.247](https://www.law.cornell.edu/cfr/text/47/15.247) ([page]).

- Frequency hopping with a 20 dB bandwidth under 250 kHz: at least 50 channels, and on any channel no more than 0.4 s within a 20 s period. With 250 kHz or more: at least 25 channels and 0.4 s within 10 s. Maximum hopping channel bandwidth 500 kHz. Power 1 W with 50 or more channels, 0.25 W with fewer.
- Digital modulation: 6 dB bandwidth of at least 500 kHz, 1 W, and at most 8 dBm in any 3 kHz.
- Hybrid systems must meet the 0.4 s rule with the digital modulation off and the density rule with hopping off.

Consequence. In the US a 125 kHz LoRa network must hop and may dwell 400 ms per channel. A 500 kHz LoRa channel has no dwell limit. A rate switch to 500 kHz for bulk is therefore also a regulatory simplification there.

## Radio switching time

SX1261 and SX1262 ([datasheet rev. 1.1, table 3-7 and transmit table](https://datasheet.chipsmall.com/SX1262IMLTRT/249951.pdf), [full, tables], a distributor copy of the Semtech datasheet whose text extraction was partial). Typical values: synthesizer wake-up from STDBY_XOSC 40 µs, synthesizer hop time 30 µs for a 10 MHz step, crystal oscillator wake-up from STDBY_RC 150 µs, transmitter wake-up 36 µs plus the PA ramp, which is programmable from 10 to 3400 µs. The datasheet recommends a TCXO where heat or temperature swing would move the crystal.

SX1276 to SX1279 ([datasheet rev. 4](https://cdn-shop.adafruit.com/product-files/3179/sx1276_77_78_79.pdf), [full, tables]). Synthesizer hop time 20 µs for steps up to 1 MHz and 50 µs for steps of 5 to 25 MHz. Transmitter wake-up 120 µs with the synthesizer running. The image and RSSI calibration takes about 10 ms, and the datasheet recommends disabling the automatic temperature-triggered calibration "to avoid unexpected packet losses".

Consequence. Changing frequency costs tens of microseconds. Changing SF or bandwidth is a register write over SPI in standby, bounded by the host MCU and well under a millisecond in practice (the datasheets give no dedicated figure, see Gaps). Against LoRa symbol times of 1 ms (SF7, 125 kHz) to 33 ms (SF12, 125 kHz) and typical slot guard times of milliseconds, the radio is not the constraint. The constraints are the airtime of the announcement and the clock error over the time between the announcement and the burst.

## Patterns that keep appearing

1. **A robust base configuration that never changes.** Wi-SUN base PHY, Bluetooth LE 1M, the FSK cells of 6DYN, LoRaWAN Class A with its RX2 default, the CottonCandy public channel, the fixed WOR channel of the relay. Sync, discovery, joining, broadcast and negotiation stay there. No system surveyed moves its control plane to the fast mode.

2. **The fast mode is opt-in per link and per transfer.** It is an attribute of a unicast frame (Wi-SUN), a connection (Bluetooth), a negotiated cell (6DYN) or a timed session (LoRaWAN FUOTA). Broadcast stays on the base mode everywhere, with the one exception of the FUOTA multicast session, which pays for it by reaching only the devices in range of the fast rate.

3. **Capability first, then the choice.** Nodes advertise what they support (POM-IE, PHY preferences, BLOB capabilities) and the sender takes the intersection or the minimum.

4. **The agreement is small, explicit and bounded in time.** Either a per-frame announcement immediately before the frame (Wi-SUN, relay WOR) or a session with a start time and a timeout (FUOTA) or a future instant (Bluetooth). Open-ended "from now on use X" appears only in LoRaWAN ADR, and ADR is the one with documented stranding.

5. **Fallback needs no message.** Receiver timeout back to base (Wi-SUN, FUOTA session timeout). Sender-side failure counter that disables the fast mode per neighbour (Wi-SUN 4 to 1 rule, ADR backoff). Idle expiry of allocated slots (DSME, MSF). Clear everything and restart from the autonomous cell (MSF).

6. **A rendezvous that depends on nothing negotiated.** MSF autonomous cells from an address hash, the minimal cell, the public channel. It guarantees that a failed negotiation is recoverable.

7. **Slow slots are integer multiples of fast slots.** 6DYN: 10, 20 and 40 ms. This keeps one slot counter for the whole network.

8. **Bulk transfer separates three concerns.** Announcement (Trickle, Image Notify), transport with two-level framing (page or block, then chunk) and repair. Repair is hop-by-hop first and end-to-end as a backstop (Flush), or erasure coding in broadcast (LoRaWAN, Rateless Deluge), or receiver pull for sleepy nodes (Zigbee, BLOB pull mode).

9. **Multi-hop bulk on one channel is capped at one third.** Channel diversity per hop lifts it to one half. Every pipeline design that got high throughput used several channels (PIP, P3, WCETT with two radios).

10. **When the rate varies, the routing metric becomes airtime.** ETT, the 802.11s airtime metric, per-PHY neighbour entries in 6DYN.

## What is contested

- **Are SFs orthogonal enough to share a slot and frequency?** Bor et al. found perfect separation in a two-transmitter bench test. Croce et al. found losses once the interferer is strong enough, with a threshold near 16 dB. Both are right for their geometry. In a mesh the near-far ratio is not controlled, so the pessimistic reading applies.

- **Is the fastest rate always the best for bulk?** Abdelfadeel et al. and the Delft thesis say yes for energy and time, by factors of 30 to 167, and accept several sessions or a mobile gateway to fix coverage. Borkotoky finds that a sweep over several SFs gives the best average. Rady et al. find that in a multi-hop network the slow PHY gave the lowest latency and the fast PHYs gave the longest battery life. The answer depends on whether extra hops are needed to use the fast rate.

- **Central or distributed slot allocation.** WirelessHART is central and predictable. 6P and DSME are distributed and carry documented inconsistency cases (half-open allocations, blocked slots). 6TiSCH chose distributed with a brutal recovery rule.

- **ACKs, NACKs or coding.** Flush uses link ACKs plus end-to-end NACK. LoRaWAN uses coding plus a status poll. Bluetooth Mesh uses per-block missing-chunk queries. No source compared them under a 1% duty cycle, where the return channel is as expensive as the forward one.

- **Per-frame announcement or negotiated cell.** Wi-SUN announces every frame and keeps no state at the receiver. 6DYN stores the PHY in the schedule and has no announcement overhead. With LoRa airtimes the per-frame announcement is costly and the stored schedule is fragile when one side forgets.

- **Does ADR-style adaptation belong in the network at all?** Li et al. show it is slow and brittle. LoRaWAN operators still use it everywhere because the gains at scale are large. For a small mesh the gain is unproven.

- **Whether mode switching pays off in practice.** For Wi-SUN no independent measurement was found, only vendor claims that were not opened in full. For multi-PHY TSCH the authors themselves list the evaluation as future work.

## What the measurements say about whether it is worth it

For.

- Airtime is energy and duty-cycle budget, and the rate changes it by large factors. Measured or modelled on hardware: 167 times less energy at the fastest LoRaWAN rate than at the slowest for 120 kB (Delft). Simulated: 30 times less time and energy (Abdelfadeel). The Meshtastic table gives the raw ratio: 21.88 kbps at SF7 and 500 kHz against 0.34 kbps at SF11, 125 kHz and CR 4/8, a factor of 64.
- At a robust SF under 1% duty cycle, large objects are out of reach. 50 kB at SF10 takes about 17 hours for one device (Abdelfadeel). 10 kB takes 15 to 36 hours on average in Borkotoky's model. An image of several hundred kB over several hops is days.
- A mixed-PHY network matched the reliability of the slow-PHY network while using the slow PHY on a fifth of the links (g6TiSCH, as cited in 6DYN).
- With several channels a pipeline moves 5 to 10 times more than a single-channel flow (PIP against Flush as cited, P3 measured).
- The radio switches in tens of microseconds. Nothing in the hardware argues against it.

Against.

- The fast rate has less range. At SF7 only 45% of a real deployment's devices were reachable in one hop (Abdelfadeel). In a mesh this means more hops, and more hops on one frequency are capped at one third of the link rate (Flush). The net end-to-end gain can be small or negative. No source measured this for LoRa.
- The simplest multi-rate system that is widely deployed for LoRa mesh, Meshtastic, does not do it. The largest multi-rate LoRa system, LoRaWAN, can do it only because the gateway hears all SFs at once and the hard decisions sit in a server.
- Agreement machinery has a real failure surface. ADR convergence takes hours to days and strands nodes. DSME has half-open and blocked slots. 6P needs sequence numbers, locks, timeouts and a clear-all rule. The FUOTA setup phase needed 12.5 times the ideal number of uplinks at 100 devices.
- A single-radio node in a fast session is deaf to the base configuration. The Delft thesis measured almost 20% loss of unrelated downlinks during a 10% duty cycle multicast.
- Inter-SF isolation is about 16 dB and CAD fires on neighbouring SF and BW combinations. A network that mixes configurations loses some of the sleep efficiency it has today.
- Cheaper alternatives give comparable factors with no protocol change in the data plane. Moving the bulk phase to 869.4 to 869.65 MHz gives ten times the duty cycle. Polite spectrum access gives 2.8% per 200 kHz channel. Delta updates give 2.5 to 18 times for firmware. Erasure coding removes most of the return traffic.

Reading. The evidence supports a narrow form: a bounded, per-link, opt-in bulk session announced on the base configuration, with the base configuration untouched for everything else. The evidence does not support per-slot SF diversity for ordinary traffic. Before any rate work, the sub-band move and delta or coded transfer deserve to be measured first, because their gain is certain and their failure surface is small.

## Gaps

Not opened or not found.

- LoRaWAN TS005 (remote multicast setup), TS003 (clock sync) and TS011 (relay) specification texts. Their content here comes from the Abdelfadeel paper and the TTN pages. The Semtech FUOTA guide redirected and was not read.
- A FUOTA field measurement with end-to-end durations on real devices in Class C. The Delft thesis is a hardware-derived power model plus scaling experiments. A Sensors paper on Class B and C FUOTA and a paper on combining unicast and broadcast were blocked by the publisher's bot protection.
- The full Croce et al. letter with the per-pair SIR table. Only the abstract was read, and the 0 dB and 16 dB figures come from a paper that cites it.
- Zhu et al. (SF-based clustering for parallel subnets in a mesh) and Liao et al. (CT-LoRa, concurrent transmission flooding with timing offsets). Both were seen only as search-result abstracts. Chime was not found under the description given and may be a different kind of system.
- TDMA LoRa mesh proposals with multiple channels beyond CottonCandy. None was opened.
- SF allocation schemes for LoRaWAN cells (for example equal-airtime or distance-ring allocation). Not opened.
- The g6TiSCH paper itself and Brachmann et al. on multi-band TSCH. Both blocked. Their numbers are cited through 6DYN.
- The IEEE 802.15.4 standard text for TSCH, DSME and SUN PHYs, and the 802.15.4-2020 mode switch. Paywalled. TSCH channel hopping is described here only through the RFCs.
- The Wi-SUN FAN 1.1 and PHY specifications. Members only. The description rests on one vendor's implementation documentation. Whether the ACK returns on the new or the base PHY was not established. No independent measurement of mode switch gain was found.
- ISA100.11a. Not researched from any primary source.
- Bluetooth Core specification text for the PHY update instant and for Coded PHY. Only a vendor guide for 1M and 2M was read.
- Zigbee Cluster Library text for server-side rate limiting and for the page request. Thread OTA. Not found in an openable primary source.
- The original PIP, Deluge, MNP, Fetch and RCRT papers. PIP is described through P3, Deluge and MNP through a survey.
- LT codes and the RaptorQ decoding probabilities. The RFC text read did not contain them.
- Semtech figures for the time to change SF or bandwidth, and the SX126x image calibration time. The datasheet copy read had only the synthesizer and oscillator timings.
- Whether LoRa CAD satisfies the EN 300 220 clear channel assessment threshold for polite spectrum access.

Not measured by anyone, as far as this survey found.

- End-to-end bulk throughput over a multi-hop LoRa path with a per-hop choice of SF, against the same path at one robust SF.
- The cost of a missed rate agreement in a sleeping TDMA LoRa mesh: how long a node stays deaf and how it finds the network again.
- Inter-SF capture between LoRa mesh neighbours with realistic near-far ratios.
- Any comparison of NACK, pull and erasure-coded repair under a 1% duty cycle on both directions.
