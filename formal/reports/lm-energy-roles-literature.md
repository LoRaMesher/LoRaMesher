# Automatic roles and energy-aware routing: literature survey

Date: 2026-12-24. Scope: a LoRa mesh with one coordinator per network, a TDMA superframe, distance-vector routing with a link quality metric, battery nodes that sleep most of the time, a 1% duty cycle, frames of 51 to 242 bytes and tens of nodes.

Two questions:

- (A) How do protocols decide, with no user configuration, which nodes relay and which nodes are leaves that may sleep?
- (B) How is residual battery advertised and used in routing, and does it really extend network lifetime?

How to read the source notes. Each section says how the source was read:

- **full text** means the document itself was opened and read.
- **abstract only** means only the abstract or a landing page was readable.
- **secondary** means the claim comes from a survey or vendor document that describes the original.
- **not opened** means every attempt to open the source failed. Those items are marked and carry no mechanism claims beyond what a search result showed.

Research was done one page at a time. Several publisher sites refused automated reading (IEEE Xplore, HAL, PubMed Central, one university wiki). Where that happened the report says so.

## Summary table A: who relays and who sleeps

| System | Mechanism | Bits on the wire | Stability measure | Measured benefit | Lesson for us |
|---|---|---|---|---|---|
| Thread (REED) | Every router-eligible device attaches as a child. It asks the leader for a router ID when the network has fewer than 16 routers. A router steps down when there are more than 23 routers and it is redundant. | Router count comes from data that routers already advertise. Link quality has 4 levels. Route cost is capped at 16. | Random jitter of up to 120 s before any role change. Gap between 16 and 23. A router needs 7 good router neighbours and few children before it steps down. Hard cap of 32. | None published in the sources opened. | Two thresholds with a gap plus random jitter is the proven recipe. Battery plays no part. Eligibility is a build-time flag. |
| Zigbee | Coordinator, router or end device is fixed in firmware or at commissioning. Sleepy end devices poll one parent. | Link status every 16 s with a 3-bit incoming cost and a 3-bit outgoing cost per neighbour. | Neighbour ageing. One-way links are ignored. | None. | The fixed split is the baseline that users complain about. Nothing automatic to copy. |
| Zigbee Green Power | Green Power devices send special frames. A proxy that hears them forwards to a paired sink. | Pairing tables in proxy and sink. | Pairing at commissioning. | None in the source opened. | A leaf can be so poor that it never joins the mesh. A proxy speaks for it. |
| Bluetooth Mesh | Relay, Friend and Low Power are features switched on by configuration. A Low Power node chooses its Friend from offers. | Friend Request carries RSSIFactor and ReceiveWindowFactor (4 steps each, 1.0 to 2.5) and a minimum queue size. | Offer delay computed from receive window and RSSI. The better candidate answers first. | None in the sources opened. | A good relay candidate can win an election by answering earlier. The loser hears it and stays quiet. No election messages are needed. |
| Bluetooth Mesh directed forwarding | Path request floods through relays. Weak links are discarded by an RSSI threshold. Node-count metric. | Path request and path reply. | Path lifetime of 12 minutes to 10 days. Lanes for redundancy. | None numeric. | Relay choice per path is automatic. Which nodes may relay is still configured. |
| RPL | A node that cannot honour the mode of operation, or runs an unknown metric, joins as a leaf. A leaf advertises infinite rank and sends no metric container. | Mode of operation is a small code in the DIO (values 0 to 3 are defined). | Rank rule and a limit on rank increase. | None. | "Leaf" is a clean protocol state: the node is reachable and never offers a route. |
| OLSR multipoint relays | Each node picks the smallest set of neighbours that covers all two-hop neighbours. Willingness biases the choice. | Willingness has 8 levels (0 to 7) in every HELLO. | A node with willingness 7 is always chosen. A node with 0 is never chosen. | None in the RFC. | One small field lets a node say "do not relay through me" or "always use me". The RFC itself suggests lowering it as the battery drains. |
| Wu and Li marking, power-aware version | A node marks itself as gateway when two of its neighbours cannot hear each other. Pruning rules remove redundant gateways. The node with less energy is the one removed. | Neighbour list plus energy level in the periodic hello. | Priority order by energy level, then degree, then ID. | Energy-level rules gave the longest life span in simulation. No single headline figure. | The local test "do I connect two neighbours that cannot hear each other" needs only two-hop knowledge. |
| Span | A node becomes coordinator when two neighbours cannot reach each other directly or through one or two coordinators. Announcement is delayed by a backoff that shrinks with remaining energy and with utility. | HELLO with a coordinator flag, the list of coordinators and the list of neighbours. | Randomised backoff. Grace period after withdrawal. Forced rotation after some time as coordinator. | Network lifetime about 2 times longer than 802.11 with or without power save. Energy per node 3.5 times lower. Simulation only. | Energy can be used with no energy field at all: it only changes how long a node waits before it volunteers. |
| GAF, CEC, AFECA, ASCENT | Redundant nodes are found by grid position (GAF), by observed connectivity (CEC), by neighbour count (AFECA) or by measured loss (ASCENT). Redundant nodes sleep. | Discovery messages. | Timers and rotation. | Abstracts report longer lifetime in dense networks. No figures were readable. | They need density. In a sparse LoRa network most nodes are not redundant. |
| LEACH | Each node becomes cluster head with a probability that guarantees one turn every 1/P rounds. | Advertisement from the head. Join request. TDMA schedule from the head. | Round-based rotation. | First node death over 8 times later than direct transmission. Simulation in MATLAB. Assumes every node can reach the base station. | Rotation spreads the cost of an expensive role. The original has no energy term and no multihop. |
| Meshtastic | The user picks the role. Rebroadcast uses a contention window that is smaller for low SNR. Routers ignore suppression. | Hop limit of 3 bits. Next-hop byte since version 2.6. | Suppression when another rebroadcast is heard. | None numeric. | The project explains that a router in the wrong place harms the mesh. That is why they keep it manual and tell users to stay on CLIENT. |
| LoRaWAN relay | A relay is a configured device that serves up to 16 end devices. It wakes by channel activity detection. | Wake-on-radio frame and acknowledgment. 6 bytes of metadata on forwarded uplinks. | Forwarding limit state in the acknowledgment. | None in the page opened. | Single hop. Role is provisioned by the network server. |
| LoRa mesh research (EGAL, subterranean mesh) | The gateway or a server assigns parents from battery and load. Standby repeaters take over by overhearing. | EGAL: 4 bytes of battery value per report and 2 bytes per parent update. Subterranean mesh: battery percentage piggybacked when it drops one unit. | Subterranean mesh acts only at multiples of 10% and needs a margin of more than 10 levels. | EGAL: up to 457% lifetime in simulation and up to 70% less total energy on hardware. Subterranean mesh: 130 to over 160 minutes in one simulated scenario. | Both are centralised. Both show that battery balance matters in LoRa because airtime per packet is large. |

## Summary table B: energy-aware routing

| System | Mechanism | Bits on the wire | Stability measure | Measured benefit | Lesson for us |
|---|---|---|---|---|---|
| Minimum total power (MTPR), Singh, Woo and Raghavendra | Minimise the energy spent per packet along the path. | Link energy cost. | None. | Tends to the same routes as hop count on good links. | Ignores who is nearly empty. |
| Minimum battery cost (MBCR) | Add up a per-node cost that grows as the battery empties. | Battery capacity per node on the route. | None. | Described as reducing energy use against shortest path. | Additive. A path with one nearly dead node can still win. |
| Min-max battery cost (MMBCR) | Choose the path whose weakest node is strongest. | Worst battery on the path. | None. | Avoids weak nodes. Total energy is not minimised. | Bottleneck metric. Longer paths are possible. |
| Conditional max-min (CMMBCR), Toh | Use minimum power among paths where every node is above a threshold. Fall back to max-min when no such path exists. | Battery fraction and a threshold. | The threshold is the only knob. | Kim et al. found MTPR better in dense networks and MMBCR better in sparse ones. Overhearing made all three behave alike. | "Ignore battery until somebody is low" is the oldest and most robust idea. The threshold is hard to choose. |
| Chang and Tassiulas | Link cost combines transmit energy, residual energy and initial energy with three exponents. Lifetime is a flow problem solved by linear programming. | Residual and initial energy per node. | Not discussed in the source read. | Close to the linear programming optimum in simulation. | The theoretical optimum splits traffic over several paths. Single-path routing can only approximate it. |
| RFC 6551 node energy object | Node type (mains, battery, scavenger) and an 8-bit estimate. Aggregated along the path with minimum. The best path has the largest minimum. | 2 bytes per sub-object plus a 4-byte object header. | The RFC asks for multi-threshold updates, low-pass filtering and hysteresis. | None. It is a format. | The estimate is defined as expected lifetime divided by wanted lifetime. That handles different battery sizes and harvesters. |
| RPL MRHOF (RFC 6719) | Switch parent only when the new path is better by a threshold. | No new field. | Threshold of 192 (1.5 transmissions in ETX units). Parent set of 3. | None. | Works only with additive metrics. Residual energy as a minimum along the path is outside its scope. |
| RPL with pure residual energy (Kamgueu et al.) | Path cost is the minimum energy on the path. Rank grows by an extra step as the node empties. | Energy on a scale of 0 to 255. | None beyond the rank rule. | Lifetime 40 days against 35 days for ETX (14%). Delivery fell from 97.8% to 94.7% at the higher rate. 20 nodes, Cooja simulation. | A modest gain with a delivery cost when link quality is ignored. |
| RPL composites (EAOF, L2AM, ELT and others) | ETX first and energy as tie-break. Or weighted sum. Or product. Or expected lifetime with several parents. | Varies. ELT needs data rate, retransmission count, throughput, power and residual energy. | EAOF adds a minimum energy difference before switching. One testbed design used 5% hysteresis. | Reported gains of 12%, 40%, 41% and 56% in the survey. Mostly simulation with 6 to 25 nodes. | Gains are real in simulation and small in scale. The survey itself warns about churn, herding and larger control messages. |
| OLSR | Willingness can follow battery state. Energy-aware variants pick relays and routes by residual energy. | Willingness (8 levels). Residual energy in HELLO and TC for the variants. | None specific. | Kunz: stale energy information costs up to 10% of the achievable performance. | Energy values that travel several hops are always old. Local use ages least. |
| Babel (RFC 8966) | No energy metric. Any metric is allowed if it is strictly monotonic. Left-distributivity is recommended. | Not applicable. | Feasibility condition. Hysteresis is a SHOULD. | Not applicable. | Gives the exact test a new metric must pass. A low-battery node may also use longer timers. |
| Thread, Zigbee, Bluetooth Mesh, Meshtastic | No battery term in routing. | None. | Not applicable. | Not applicable. | They solve energy by role: relays are assumed to have power and leaves sleep. |
| WirelessHART graph routing | A central manager computes graphs. Research adds lifetime as the objective. | Central reports. | Central computation. | Up to 60% longer lifetime. 37% on a physical testbed for the greedy heuristic. | A coordinator with a global view can balance load well. The exact problem is NP-hard. |
| Routing algebra (Sobrinho, Griffin) | States which metrics make vectoring protocols converge without loops. | Not applicable. | Strict monotonicity. Isotonicity. | Proofs. | A pure bottleneck metric is monotone and not strictly monotone. It needs an additive companion. |
| Battery estimation | Voltage shows full and low. About 80% of the energy sits in a flat part of the curve. | Not applicable. | Rest time before measuring. | Not applicable. | Report few levels. A fine scale would pretend to a precision the board does not have. |

## Part A: one section per system

### A1. Thread: router-eligible end devices

Sources: [OpenThread router selection guide](https://openthread.io/guides/thread-primer/router-selection) (full text), [OpenThread node roles and types](https://openthread.io/guides/thread-primer/node-roles-and-types) (full text), [OpenThread mle_router.cpp, an Android mirror](https://android.googlesource.com/platform/external/openthread/+/49b4f8468/src/core/thread/mle_router.cpp) (full text of the visible part), [OpenThread mle_constants.hpp, a Nest mirror](https://nest-open-source.googlesource.com/nest-guard/1.0/openthread/+/c49dabe037451f9dd90960f80fc536ff3c9e2048/src/core/thread/mle_constants.hpp) (full text), [current mle_types.hpp](https://raw.githubusercontent.com/openthread/openthread/main/src/core/thread/mle_types.hpp) (full text). The Thread specification itself is not public and was not read. Everything below comes from the reference implementation and its guides.

Mechanism. A device that could route attaches first as a child. That state is called REED (router-eligible end device). It keeps its radio on and can be promoted. A device that can never route is a minimal device. A sleepy end device turns its radio off and polls one parent for stored messages. A router can hold up to 511 children.

Decision rule for promotion. The code reads: if the active router count is below the upgrade threshold, become a router with reason "too few routers". The threshold is 16. The promotion is a request to the leader, which hands out a router ID. Other accepted reasons in the current code are a pending child attach request, a partition change at the parent and a border router request. The guide adds that a REED also promotes itself when it is the only node within reach of a device that wants to join.

Decision rule for demotion. A router arms a demotion timer only when all of these hold: the router count is above the downgrade threshold of 23, it has at least 7 neighbour routers (the constant is "minimum downgrade neighbours"), it has a small number of children, and one neighbour has comparable connectivity. When the timer fires and the count is still above 23, it becomes a child again.

Stability measures. Every role change waits a random time of 1 to 120 seconds (the router selection jitter). During that wait other nodes may act first, and the condition is checked again at expiry. The gap between 16 and 23 means a network with 16 to 23 routers does nothing. The hard maximum is 32. A released router ID cannot be reused for 100 seconds. A REED that waits for promotion sends an advertisement about every 570 seconds with 60 seconds of jitter, so its presence costs almost nothing.

Information on the wire. The decision uses the number of active routers, which every node already knows from routing advertisements. Link quality has four levels with costs 1, 2, 4 and 16. Route cost is capped at 16. The exact layout of the routing advertisement was not opened.

Battery. The guides do not mention battery anywhere in role choice. Routers keep the transceiver on at all times. Eligibility is fixed when the firmware is built.

Failure modes. The targets are global counts. They say nothing about where the routers are. The code compensates with the "only node in reach of a joiner" rule and with the connectivity checks before demotion.

What transfers. The pattern of a low threshold, a high threshold and a long random jitter. The idea that a node attaches as a leaf first and earns the router role. The checks before stepping down. What does not transfer. The numbers 16, 23 and 32 are sized for 802.15.4 and hundreds of devices. In a network of tens of nodes with a 1% duty cycle the target must be far smaller, and it should depend on coverage, since a global count is blind to location. A jitter of 120 seconds makes sense when listening is free. In a TDMA superframe the jitter has to be counted in superframes.

### A2. Zigbee and Zigbee Green Power

Sources: [Silicon Labs, end devices and polling](https://docs.silabs.com/zigbee/9.0.0/zigbee-concepts-network/end-devices) (full text), [Silicon Labs, Zigbee routing concepts](https://docs.silabs.com/zigbee/8.2.0/zigbee-fundamentals/04-zigbee-routing-concepts) (full text), [Silicon Labs, Green Power commissioning](https://docs.silabs.com/zigbee/8.2.0/green-power-fundamentals/04-commissioning-process) (full text). These are vendor documents that describe the specification. The Zigbee specification itself was not read.

Mechanism. There are three device types: coordinator, router and end device. End devices are leaves. They talk only through their parent, never relay and take no part in routing. A sleepy end device turns its radio off when idle. The parent buffers messages and signals pending data in the acknowledgment of a poll. The parent holds a message for 7.68 seconds by default. A child that stops polling is removed after the end device poll timeout.

Routing. Routers average the link quality indicator per neighbour and map it to an incoming cost from 1 to 7. Every 16 seconds, with 2 seconds of jitter, each router broadcasts a link status message that lists its neighbours with incoming and outgoing cost. Route requests from neighbours with unknown outgoing cost are dropped, so only two-way links are used. Path cost is the sum of link costs. Battery and energy are not mentioned anywhere in the routing document.

Green Power. A Green Power device sends special frames. A proxy that hears them forwards them to the paired sink as ordinary Zigbee messages. The pairing is stored in a proxy table and a sink table. The page opened covers commissioning only and does not say how several proxies that hear the same frame decide who forwards.

Why no battery in routing. The sources give no reason. The design answers the question by role: routers are expected to have power and everything on a battery is an end device.

What transfers. The parent as mailbox for a sleeping child, with a hold time and a child timeout. The two-way link check. What does not transfer. The fixed role. It is the behaviour the study wants to remove.

### A3. Bluetooth Mesh: relay, friend and low power features

Sources: [Silicon Labs, Bluetooth Mesh node power consumption](https://docs.silabs.com/btmesh/11.0.1/btmesh-power-consumption-measurements/01-bluetooth-mesh-node-power-consumption) (full text, vendor description of the specification), [Bluetooth SIG, mesh directed forwarding](https://www.bluetooth.com/mesh-directed-forwarding/) (full text), [Bluetooth SIG blog on mesh concepts](https://www.bluetooth.com/blog/the-fundamental-concepts-of-bluetooth-mesh-networking-part-2/) (full text, little detail), [Zenodo record of a paper on autonomous relay set-up](https://zenodo.org/records/8369291) (abstract only). The Aalborg paper on relay selection approaches was not opened (the site refused).

Mechanism. Relay, Proxy, Friend and Low Power are features that are enabled per node. The sources opened do not describe any automatic choice of which nodes relay under managed flooding. The directed forwarding page says that about 5% of nodes typically act as relays.

The friendship election is the automatic part. A Low Power node broadcasts a Friend Request. Every Friend that can serve it replies with a Friend Offer after a delay of

`ReceiveWindowFactor × ReceiveWindow − RSSIFactor × RSSI` milliseconds, combined with a 100 ms bound. The vendor page writes the bound as MIN(100, ...). It also says the Low Power node listens for offers only after the first 100 ms, which reads as a lower bound of 100 ms. The specification was not opened to settle it.

Each factor has four values from 1.0 to 2.5 and is chosen by the Low Power node. A Friend with a short receive window and a strong signal answers first. The Low Power node can filter offers by receive window, subscription list size and RSSI, and it can stop listening as soon as no better offer can arrive. The receive window is 1 to 255 ms. At 255 ms the Low Power node can use up to 25 times more power when no message arrives in time. The poll timeout runs from 1 second to 96 hours.

Directed forwarding (Mesh 1.1). A path origin floods a path request through nodes that have directed relay enabled. Relays drop requests that arrive below a configured RSSI threshold. The only metric defined is node count. Extra lanes are found by raising the metric of nodes already on the path. Path lifetimes are 12 minutes, 2 hours, 24 hours or 10 days. Battery does not appear.

Research on automatic relay selection. A search result describes work that compares centralised, decentralised and localised connected dominating set algorithms for relay selection (Reno et al., and Hansen et al. at ICUMT 2018). Those papers were not opened. The Zenodo abstract describes an algorithm in which each node selects its own parameters from one control message exchange. It gives no numbers.

What transfers. The offer delay is a clean way to run an election with no election protocol: the request carries the weights and the best candidate speaks first. In a slotted system the delay becomes a choice of slot or sub-slot. What does not transfer. Managed flooding. A 1% duty cycle cannot pay for it.

### A4. RPL: leaf mode and mode of operation

Source: [RFC 6550](https://www.rfc-editor.org/rfc/rfc6550.txt) (full text of sections 3, 6.3, 8.2.2, 8.3.1 and 8.5).

Mechanism. The root announces a mode of operation: 0 for no downward routes, 1 for non-storing, 2 for storing without multicast, 3 for storing with multicast. A node that cannot honour the mode "must only join as a leaf". RFC 6719 adds that a node that does not understand the metric in use must also join as a leaf.

A leaf must send no metric container. Its advertisements must carry infinite rank. It may suppress its advertisements unless an inconsistency or a direct solicitation triggers one. It may still announce itself as a destination. It must never advertise itself as a router.

Loop avoidance by rank. A node must advertise a rank greater than that of every parent. Within one version of the graph a node may not raise its rank beyond its lowest advertised rank plus a configured limit. Above that it must advertise infinite rank, which poisons its routes. A node may keep no parent that has infinite rank.

What decides leaf or router. Capability and configuration. RPL has no rule that makes a capable node choose leaf to save energy. The state itself is the useful part.

What transfers. A wire-level meaning of "leaf": the node advertises an unusable metric so nobody selects it as next hop, and it remains a valid destination. A distance-vector protocol can express that with an infinite advertised cost for transit and a normal entry for itself. What does not transfer. Trickle timers assume an always-listening channel.

### A5. OLSR multipoint relays

Source: [RFC 3626](https://www.rfc-editor.org/rfc/rfc3626.txt) (full text of sections 8.3.1 from step 4, 18.2 and 18.8).

Mechanism. Each node selects, among its one-hop neighbours, a set that reaches every two-hop neighbour. Only the selected relays retransmit that node's broadcasts. The heuristic computes for each neighbour its reachability (how many still uncovered two-hop neighbours it reaches) and picks the neighbour with the highest willingness among those with non-zero reachability. Ties go to higher reachability and then to higher degree. An optional last step removes relays whose two-hop neighbours stay covered without them, in increasing order of willingness.

Information on the wire. Willingness is an integer from 0 to 7 in the HELLO message. The named values are WILL_NEVER 0, WILL_LOW 1, WILL_DEFAULT 3, WILL_HIGH 6 and WILL_ALWAYS 7. HELLO also lists neighbours, which gives the two-hop view. The default HELLO interval is 2 seconds with a jitter of a quarter of the interval.

Energy. Section 18.8 gives this example: a node on permanent power with full batteries advertises WILL_ALWAYS, drops to WILL_DEFAULT when unplugged, and goes lower as the battery drains until WILL_NEVER. The text says "As battery capacity is drained, the willingness would be further reduced."

Failure modes. Relay selection is per selector, so different neighbours can choose different relays and the union can be large. A node with WILL_NEVER that is the only bridge disconnects part of the network. The RFC leaves the mapping from battery to willingness open.

What transfers. A 3-bit willingness field is a complete, standardised precedent for "battery lowers my attractiveness as relay". It is local, coarse and cheap. What does not transfer. A 2-second HELLO with full neighbour lists.

### A6. Connected dominating sets: Wu and Li, and the power-aware extension

Source: [Wu, Dai, Gao and Stojmenovic, Journal of Communications and Networks, 2002](https://cis.temple.edu/~jiewu/research/publications/Publication_files/jcn.pdf) (full text). The original Wu and Li paper was read through this paper's review of it.

Mechanism. The marking process: a node marks itself as gateway when it has two neighbours that are not connected to each other. The marked nodes form a connected dominating set. Two pruning rules then unmark redundant gateways. Rule 1 unmarks a gateway whose neighbourhood is covered by one other gateway with higher priority. Rule 2 does the same when two connected gateways together cover it.

Energy. The paper replaces the priority (node ID in the original) by node degree or by energy level. With energy level, the gateway with less energy is the one that steps down. Each node needs its neighbours' neighbour lists and their energy level, which has several discrete levels.

Result. In simulation of a 100 by 100 area, the two energy-level rule sets gave the longest life span, and the ID-based rules the shortest. The paper stops the simulation when 1% or 10% of nodes are depleted. The results are in figures and no single percentage is stated in the text read.

A variant from MIT quoted in the same paper is Span's rule (section A7), which costs more because it needs three-hop information.

What transfers. The marking test is the cheapest known local rule for "am I needed as a relay". With a coordinator-rooted network it can be made cheaper still: a node is needed when some neighbour has no better way to the coordinator. What does not transfer. The rules assume symmetric unit-disc links. LoRa links are lossy and asymmetric, so "connected" needs a quality threshold with hysteresis.

### A7. Span

Source: [Chen, Jamieson, Balakrishnan and Morris, MobiCom 2001](https://pdos.csail.mit.edu/papers/span:mobicom01/span.pdf) (full text).

Mechanism. Coordinators stay awake and forward. All other nodes sleep and wake periodically. Eligibility rule: a non-coordinator should become coordinator if two of its neighbours cannot reach each other directly or through one or two coordinators.

Decision rule with energy. A node that is eligible delays its announcement by

`delay = ((1 − Er/Em) + (1 − Ci / C(Ni,2)) + R) × Ni × T`

where Er/Em is remaining energy over maximum energy, Ci is the number of extra neighbour pairs the node would connect, Ni is its number of neighbours, R is uniform in [0,1] and T is the round-trip delay of a small packet. A node with more energy and more utility announces sooner. At the end of the delay it checks the eligibility rule again and announces only if it still holds. The authors tried exponential and inverse functions of Er/Em and report that the linear one worked best.

Withdrawal. A coordinator withdraws when every pair of its neighbours can reach each other through other coordinators. For fairness, after some time as coordinator it also withdraws when every pair could reach each other through other neighbours, even if those are not yet coordinators. It keeps forwarding for a grace period after it announces withdrawal.

Information on the wire. HELLO messages with the node's coordinator status, its current coordinators and its current neighbours. Energy is not transmitted at all.

Measured benefit. ns-2 simulation with 120 nodes and measured 802.11 card power (transmit 1400 mW, receive 1000 mW, idle 830 mW, sleep 130 mW). Network lifetime, defined as the time until delivery falls below 90%, was about 2 times that of 802.11 with or without power saving. Energy saving per node was a factor of 3.5 or more. Span elected more coordinators than the ideal hexagonal layout (about 6 to 8.5 against about 2.4 in the paper's coordinator density figure, values read from the plot). The saving barely grew with density because sleeping nodes still had to wake for broadcast traffic.

Failure modes named by the authors. Announcement collisions when the backoff fails. Too many coordinators in non-uniform density. A node that bridges two partitions is always coordinator and dies first. The cost of waking sleepers for broadcasts.

What transfers. The backoff formula is the most elegant result of the whole survey for question A. Energy shapes the election without being advertised. The eligibility rule gives coverage, which a global count cannot. The grace period on withdrawal and the forced rotation both apply. What does not transfer. The energy model. In 802.11 idle listening costs 830 mW against 1400 mW to transmit, so staying awake is the whole cost. In a TDMA LoRa network a relay sleeps between slots and the cost of the role is extra receive windows and extra airtime.

### A8. GAF, CEC, AFECA and ASCENT

Sources: [Xu, Bien, Mori, Heidemann and Estrin, technical report 2003, landing page](https://ant.isi.edu/~johnh/PAPERS/Xu03a.html) (abstract only), the related work section of the [Span paper](https://pdos.csail.mit.edu/papers/span:mobicom01/span.pdf) (full text). ASCENT: not opened. Three attempts failed (two dead links and an empty page). What follows for ASCENT is from a search result of its abstract.

GAF divides the area into fixed square grids from node positions and a conservative radio range. Nodes in a grid take turns to stay awake so one node per grid can route. CEC finds redundancy by observing connectivity directly, which the abstract says is more aggressive and more robust to fading. AFECA has each node count the nodes in range and sleep for a random time proportional to that count. The abstract reports that the protocols were evaluated by analysis, simulation and two testbeds and that they extend lifetime in dense networks. No figures were readable. A secondary search result says CEC used about half the energy of GAF with stationary nodes. That figure was not verified.

ASCENT (search result only). Each node assesses its connectivity and adapts its participation in the multihop topology. The abstract reports energy savings that grow linearly with density.

What transfers. The observation in CEC that measured connectivity beats assumed geometry. What does not transfer. All four exist to exploit redundancy in dense deployments. GAF needs positions.

### A9. LEACH and descendants

Source: [Heinzelman, Chandrakasan and Balakrishnan, HICSS 2000](https://www.cs.montana.edu/courses/csci566/HW/HW2/LEACH.pdf) (full text).

Mechanism. Time is divided into rounds. At the start of a round each node draws a random number and becomes cluster head if it is below a threshold that depends on the wanted fraction of heads P and on the round number, so that each node is head once every 1/P rounds. A head broadcasts an advertisement. Other nodes join the head they hear best. The head builds a TDMA schedule and tells each member when to transmit. Members sleep outside their slot. The head aggregates and sends to the base station.

Measured benefit. MATLAB simulation with 5% of nodes as heads. Over a factor of 7 less energy than direct transmission. First node death over 8 times later than with direct transmission, minimum-transmission-energy routing or static clustering. Last node death over 3 times later.

Limits stated in the paper. All nodes start with the same energy. The paper says an energy-based threshold is future work. The design assumes that a head can reach the base station in one hop and that aggregation compresses data.

Descendants. Later variants that add residual energy to the election probability were not read for this report. The original paper names that extension as future work, and Span's backoff (section A7) is one published way to do it.

What transfers. Rotation by rounds. A TDMA schedule handed out by the node that carries the role. What does not transfer. Single-hop reach to the sink and data aggregation.

### A10. Meshtastic roles

Sources: [Meshtastic device configuration](https://meshtastic.org/docs/configuration/radio/device/) (full text), [Meshtastic mesh algorithm](https://meshtastic.org/docs/overview/mesh-algo/) (full text), [Meshtastic blog, choosing the right device role](https://meshtastic.org/blog/choosing-the-right-device-role/) (full text).

Roles today. CLIENT rebroadcasts when no other node has done so. CLIENT_MUTE never rebroadcasts. CLIENT_HIDDEN transmits only when needed. CLIENT_BASE always rebroadcasts for its favourite nodes. ROUTER always rebroadcasts once with priority. ROUTER_LATE rebroadcasts once after everyone else. TRACKER and SENSOR sleep between their own reports. There are also TAK, TAK_TRACKER and LOST_AND_FOUND. ROUTER_CLIENT was deprecated in firmware 2.3.15. The configuration page no longer lists REPEATER. The blog still describes it as a router that sends no telemetry of its own.

The automatic part. Rebroadcast uses a contention window. The window is small for low SNR, so the receiver that is probably farthest transmits first. Nodes that hear that rebroadcast stay silent. The window also grows with channel utilisation. ROUTER and ROUTER_LATE are exempt from suppression. Since version 2.6, direct messages learn a next hop from the relay that carried the reply and store it in one header byte. The hop limit is 3 bits. Battery is not mentioned in the algorithm.

Why roles are manual. The blog gives three harms of a router in the wrong place: collisions between always-rebroadcasting neighbours, hops used up before the packet reaches a well-placed node, and asymmetric links that make users raise the hop limit. It recommends CLIENT as the safe choice and says a router belongs on a strategic, elevated site. Role selection is done in the app or the command line. The documentation describes no automatic selection.

What transfers. The SNR-ordered contention window is a second example, after Span and Bluetooth friendship, of deciding by timing. The harm list is a test list for any automatic scheme: it must not create adjacent always-on relays and must not prefer a poorly placed node. What does not transfer. Flooding as the base mechanism.

### A11. LoRaWAN relay and LoRa mesh research

Sources: [The Things Network, LoRaWAN relay](https://www.thethingsnetwork.org/docs/lorawan/lorawan-relay/) (full text, a description of the LoRa Alliance TS011 specification, which was not opened), [Udugampola et al., arXiv 2510.03714, 2025](https://arxiv.org/html/2510.03714v1) (full text), [Taj, Sabharwal and Chan, EGAL, SECON 2024](https://kanavsabharwal.github.io/files/EGAL_SECON_24.pdf) (full text).

LoRaWAN relay. A relay bridges one hop between an end device and a gateway. It sleeps and performs channel activity detection every 25 ms to 1 s (1 s by default). The end device sends a wake-on-radio frame with a preamble of up to 1 s. The relay answers with an acknowledgment that carries, among other fields, its current forwarding limitation state. A relay serves up to 16 end devices. It receives its keys from the network server, so the role is provisioned.

Subterranean LoRa mesh. A linear network of repeaters with an ALOHA-style access. A server learns distances from signal strength, runs Dijkstra and distributes next hops. Repeaters attach their battery level (100 levels) to a forwarded packet when it drops by one unit. A standby repeater that overhears takes over a route only when the active repeater's level is a multiple of 10 and both the standby and its own next hop are more than 10 levels above it. Simulation only. Energy-aware switching extended operation from about 130 to over 160 minutes in one scenario. Against flooding the scheme used 75% less energy, and repeater duty cycle fell from over 10% to between 0.7% and 3.7%.

EGAL. A LoRaWAN extension with TDMA in which nodes far from the gateway hand their data to a neighbour with more battery. Each parent computes a reward for the link from the battery levels of child and parent and from its queue. The gateway keeps a global reward table, estimates the battery of nodes it has not heard from, and reassigns parents each round. Overhead is 4 bytes per battery value and 2 bytes per parent update. The paper reports up to 457% longer lifetime than standard LoRaWAN in NS-3 and up to 70% less total energy on a hardware testbed.

What transfers. In LoRa a packet at a high spreading factor costs so much that who relays whom dominates battery life. A coordinator can estimate a node's battery from the traffic it has seen, which removes the need to report it often. Acting only at coarse battery steps with a margin is a simple anti-oscillation rule. What does not transfer. Both designs decide centrally and assume a star or a line.

## Part B: one section per system

### B1. Classic battery metrics

Source: [Karaliopoulos et al., Routing metrics for wireless mesh networks, Springer 2008, chapter](https://cgi.di.uoa.gr/~mkaralio/wp-content/uploads/papers/B1-Routing_metrics_for_Wireless_Mesh_Networks-Springer08.pdf) (full text, secondary). The original papers by Singh, Woo and Raghavendra, by Toh, and by Kim et al. were not opened (two sites refused and one returned an empty page).

Minimum total power routing. Minimise the sum of the energy needed per hop. On good, lightly loaded links it picks the same route as hop count. It does not look at remaining battery, so the nodes on the cheapest path carry everything.

Minimum battery cost routing. Each node gets a cost that is a function of its remaining battery fraction. The route cost is the sum. The chapter's own example shows the flaw: a path can win with one node that is almost empty.

Min-max battery cost routing. Choose the path that minimises the worst node cost. The chapter states that simulations showed a significant reduction of energy consumption against shortest path, and that nothing guarantees a minimum total energy.

Conditional max-min battery capacity routing. Use minimum total power among the paths on which every node is above a threshold in percent. If no such path exists use min-max. With the threshold at 0 it equals minimum power and at 100 it equals min-max. A search result notes that the original paper gives no clear method to choose the threshold.

Measured comparison quoted in the chapter (Kim et al.). Overhearing by neighbours had a significant impact and made all three metrics behave similarly. In dense networks minimum power let connections live longer. In sparse networks, where partition is the danger, min-max did better.

Information on the wire. These were designed for on-demand protocols in which the route request collects battery values along the way. No field sizes are given.

What transfers. The conditional idea: route by link quality as usual and bring battery in only when a node crosses a threshold. The finding about sparse networks matches a LoRa mesh of tens of nodes, where losing one relay can cut off a branch. What does not transfer. Collecting values along a discovered route. A distance-vector protocol sees only what the neighbour advertises.

### B2. Chang and Tassiulas: maximum lifetime routing

Sources: the same [Springer chapter](https://cgi.di.uoa.gr/~mkaralio/wp-content/uploads/papers/B1-Routing_metrics_for_Wireless_Mesh_Networks-Springer08.pdf) (full text, secondary). The paper itself was not opened (the host refused). Search results confirm that it formulates maximum lifetime routing as a linear program and uses a flow augmentation heuristic.

Mechanism. Two link costs are defined from the energy per packet on the link and the residual energy of the node. The refined form multiplies the transmit energy, the inverse of residual energy and the initial energy, each raised to a non-negative exponent. Shortest paths under that cost are recomputed as batteries drain. The chapter reports that both metrics came close to the lifetime predicted by linear programming, and that with reasonable exponents the maximum lifetime was well approximated.

Lesson. The optimum of the flow formulation generally sends traffic over several paths in fixed proportions. A single-path protocol reaches something similar only by changing path over time, which is exactly what creates churn. What transfers. Normalising by initial energy so a large battery and a small one compare fairly. What does not transfer. The centralised computation, and exponents tuned per scenario.

### B3. RPL: OF0, MRHOF, RFC 6551 and the energy objective functions

Sources: [RFC 6551](https://www.rfc-editor.org/rfc/rfc6551.txt) (full text), [RFC 6719](https://www.rfc-editor.org/rfc/rfc6719.txt) (full text), [Kamgueu, Nataf, Djotio and Festor, SENSORNETS 2013](https://www.scitepress.org/Papers/2013/43134/43134.pdf) (full text), [Ghaleb et al., survey of RPL limitations and enhancements, IEEE Communications Surveys and Tutorials, arXiv 1902.01888](https://arxiv.org/pdf/1902.01888) (full text of the objective function sections, secondary). OF0 (RFC 6552) was not opened. The survey names it as one of the two standard objective functions and reports one testbed in which it suffered excessive churn. The Iova, Theoleyre and Noel paper was not opened (HAL refused). It is described through the survey.

RFC 6551, node energy object. Each sub-object has a flags octet and an 8-bit estimate E_E. The flags hold an include bit for constraints, a 2-bit node type (0 mains, 1 battery, 2 scavenger) and an estimation bit. The object header is 4 bytes. For a battery node, "E_E is the current expected lifetime divided by the desired minimum lifetime, in units of percent". For a scavenger it is power in over power out, and values above 100 mean a surplus. Along a path the object is aggregated with minimum, and the best path is the one with the largest minimum. The RFC's own example is the maximum of the minimum over battery nodes subject to scavengers being at or above 100. It warns that percentages are hard to compare between nodes with very different storage.

Stability guidance in RFC 6551. Routing metrics "must be dynamic and techniques must be used to smooth out the dynamicity". An implementation should use a multi-threshold scheme and avoid fine granular metric updates. Low-pass filtering or hysteresis should be used to avoid rapid fluctuations. Instability can cause latency and loss "because of temporary micro-loops".

RFC 6719, MRHOF. Pick the parent with the lowest path cost, and keep the current parent unless the best alternative is better by PARENT_SWITCH_THRESHOLD. For ETX the recommended threshold is 192, about 1.5 transmissions, with a parent set of 3. MRHOF "can only be used with additive metrics". For any metric outside its table the rank is undefined and the node must join as a leaf. A path-minimum energy metric therefore does not fit MRHOF.

Kamgueu et al., pure energy metric. Energy is estimated on a scale of 0 to 255 by a battery model driven by time spent in each radio state. Path cost is the minimum of the parent's path cost and the node's own energy. A node picks the neighbour with the greatest path cost. Rank increases by a fixed minimum plus a step equal to maximum energy minus node energy, which keeps rank strictly increasing. Cooja, 20 nodes, grid, ContikiMAC with radios off about 99% of the time, 80% link success. Extrapolated lifetime was 40 days against 35 days for ETX, a gain of about 14%. Delivery dropped from 97.80% to 94.72% at 6 packets per minute and from 98.34% to 96.56% at 1 packet per minute. At 1 packet per minute 85% of nodes ended between 54% and 56% of energy, so balance improved clearly. The paper has no hysteresis and reports no count of parent changes.

Composite metrics reported in the survey.

- A weighted sum of residual energy and ETX (Chang et al.): lifetime up to 12% longer.
- L2AM (Capone et al.): an exponential function of transmit power and residual energy multiplied by ETX. Up to 56% longer lifetime than ETX. The survey notes the claim of unchanged reliability is unsupported.
- EAOF (Abreu et al.): take the subset of neighbours with the best ETX rank, limited by a MAX_ETX parameter, then choose the one with the most residual energy. A MIN_ENER parameter sets the energy difference needed to switch, "in order to ensure network stability". Cooja with 25 nodes. Better lifetime and balance with a slight loss of delivery.
- A testbed design that selects by battery voltage with a 5% hysteresis (Todolí-Ferrandis et al.): 7 nodes, lifetime up to 40% longer than the standard functions.
- ELT with multiple parents (Iova et al.): expected lifetime computed from traffic, retransmissions and transmit power. Bottleneck nodes are advertised and traffic is split among parents. Reliability close to ETX. Fewer sudden changes than standard RPL. The survey's criticism: several parameters must be exchanged, which enlarges the advertisement and raises the risk of fragmentation.

Problems the survey lists. Most evaluations are simulations with 6 to 25 nodes. Single-metric energy routing harms reliability. Schemes that keep changing parents suffer a herding effect. Composite metrics are under-specified, and the monotonicity of the combined metric must hold for loop freedom. With additive composition the components must share the same order relation. Lexical composition does not have that restriction.

What transfers. The lifetime-based definition of the energy value. Coarse thresholds. The EAOF shape: link quality decides the candidate set and energy decides inside it, with a margin before switching. What does not transfer. Metric containers of 6 bytes and more per advertisement are heavy when a frame is 51 bytes at the slowest data rate. Fine-grained 8-bit energy values invite churn.

### B4. OLSR, AODV, DSDV, BATMAN and Babel

Sources: [RFC 3626](https://www.rfc-editor.org/rfc/rfc3626.txt) (full text of the sections named in A5), [Kunz, Energy-efficient MANET routing: ideal vs. realistic performance](https://www.eecs.yorku.ca/course_archive/2013-14/F/6590/Papers/energy_routing_kunz.pdf) (full text), [RFC 8966, Babel](https://www.rfc-editor.org/rfc/rfc8966.txt) (full text up to section 6, appendices not read).

OLSR. The standard hook is willingness (section A5). Kunz took two energy-efficient OLSR variants that select relays and routes by residual energy and compared an ideal version, in which every node knows every other node's true energy, with a realistic version that learns it from HELLO and TC messages. For all mobility patterns, traffic loads and variants the realistic version was worse, and "the loss in performance can be as high as 10%". The inaccuracy grows with the age of the information and with traffic load. The paper had not yet tested whether more frequent messages would help.

Babel. The specification has no energy metric. It does state the conditions any metric must meet. The metric function M(c, m) must be strictly monotonic: "M(c, m) > m". It should be left-distributive: if m <= m' then M(c, m) <= M(c, m'). The text says a metric that breaks left-distributivity still converges without loops and may miss a global optimum. Loop freedom comes from the feasibility condition: accept an update only if its advertised metric is strictly smaller than the best metric this node has ever advertised for that source, with sequence numbers to recover. Route selection "SHOULD include some form of hysteresis". Section 1.1 notes that a node low on battery may choose larger hello and update intervals and still interoperate.

AODV, DSDV and BATMAN. No primary source on energy-aware variants was opened. The classic metrics in B1 were designed for on-demand protocols of the AODV and DSR family. The Span paper cites DSDV only as an example of a proactive protocol. Nothing in this report should be read as evidence about energy-aware BATMAN.

What transfers. Babel's two conditions are the acceptance test for any energy term added to a distance-vector metric (see B6). Its remark on timers suggests a second, independent lever: a tired node can slow its own control traffic. Kunz's 10% is a warning against using energy values that have travelled several hops.

### B5. Thread, Zigbee, Bluetooth Mesh, WirelessHART and 6TiSCH

Sources: those of A1, A2 and A3, plus [Wu et al., Maximizing network lifetime of WirelessHART networks under graph routing, IoTDI 2016](https://conferences.computer.org/iotDI/prev/2016/papers/9948a176.pdf) (full text).

Thread, Zigbee and Bluetooth Mesh do not use battery in routing in any source opened. Thread routes on link quality in four levels with an additive cost. Zigbee routes on link cost from 1 to 7. Bluetooth Mesh floods, or uses node count in directed forwarding. Their answer to energy is structural: routers are assumed powered, and battery devices are children that poll.

WirelessHART. A central network manager collects the topology and distributes graph routes and the TDMA schedule. Slots are 10 ms. Graph routing gives each node several next hops for reliability, which costs energy. Wu et al. define network lifetime maximisation under graph routing, prove it NP-hard, and give an integer program, a linear programming relaxation and a greedy heuristic. On a physical testbed the greedy heuristic gave an expected lifetime 37% longer than shortest path. Across experiments and simulation the gain was up to 60%. On a small topology the heuristics reached a median of 83% and 85% of the optimum. In the paper's model the access points and the gateway are wired.

6TiSCH. It uses RPL for routing, so section B3 applies. No source on battery-powered relays specific to 6TiSCH was opened.

What transfers. With one coordinator that already owns the schedule, a central balancing step is possible and has measured value. A greedy heuristic is enough. What does not transfer. Collecting the full topology at the coordinator costs airtime that a 1% duty cycle may not allow.

### B6. Routing algebra: which metric combinations are safe

Sources: [Sobrinho, An algebraic theory of dynamic network routing, IEEE/ACM Transactions on Networking 2005](https://www.di.ens.fr/~busic/mar/projets/sob05.pdf) (full text), [Griffin and Sobrinho, Metarouting, SIGCOMM 2005](https://mae.engr.ucdavis.edu/dsouza/metarouting.pdf) (full text of sections 2 and 3), [index record of Sobrinho, Algebra and algorithms for QoS path computation and hop-by-hop routing in the Internet, 2002](https://search.isc.ac/inventory/49/802664.htm) (abstract only), [RFC 8966](https://www.rfc-editor.org/rfc/rfc8966.txt) (full text of section 3.5.2).

Definitions. A metric is monotone when extending a path by a link never makes it better. It is strictly monotone when extending a path always makes it strictly worse. It is isotone when the order between two paths from the same origin is kept when both are extended by the same link.

Results.

- Sobrinho 2005: "Monotonicity implies protocol convergence in every network, and isotonicity assures convergence onto optimal paths." With strict monotonicity every network is free of problematic cycles and the path-vector protocol always converges. The paper says the convergence results "bear as well to distance-vector protocols".
- Metarouting: for vectoring algorithms, generalisations of distributed Bellman-Ford, "the important algebraic property is strict monotonicity". A vectoring algorithm that uses a strictly monotone algebra will always be correct, and the property also shows there are no forwarding loops in the resulting paths.
- The widest-path algebra, which is the bottleneck metric (capacity of a path is that of its weakest link), "is both monotone and isotone". It is not strictly monotone, and Sobrinho shows that all its cycles are non-free. Convergence then needs an extra rule: each node must prefer the lowest-order route among those of equal capacity.
- Sobrinho 2002 (abstract): without strict isotonicity, hop-by-hop routing over optimal paths can produce loops. Shortest-widest paths cannot be routed hop by hop. Loop-free hop-by-hop routing over widest and widest-shortest paths generally requires every node to compute lexicographic-optimal paths.
- Metarouting's lexical product compares the first component and uses the second only on ties. Its design pattern states that a monotone component combined with a strictly monotone one yields a strictly monotone whole.
- The composite metric of IGRP is given by Sobrinho as an example that is monotone and not isotone: the protocol converges and the paths are not optimal.

Reading for battery. "Maximise the minimum battery on the path" is the widest-path algebra with battery in the place of capacity. Three consequences follow.

1. Alone it is unsafe for distance-vector routing. Extending a path through a node with more battery than the current bottleneck leaves the metric unchanged, so a cycle costs nothing and count-to-infinity has nothing to count.
2. Battery first and hop count or ETX as tie-break is the shortest-widest order. It is strictly monotone as a whole, so it converges without loops. It is not isotone, so nodes can settle on paths that are not the best ones, and Sobrinho 2002 says such paths cannot be routed hop by hop in general.
3. ETX or hop count first and battery as tie-break is the widest-shortest order. The strictly monotone part leads, so loop freedom is inherited from plain shortest path. Battery then has an effect only among near-equal paths. EAOF widens that with its MAX_ETX band.

A third family avoids the bottleneck altogether: add a positive per-node penalty that grows as the battery empties (the MBCR shape, and the rank step in Kamgueu et al.). An additive metric with strictly positive increments is strictly monotone and isotone. It passes Babel's two conditions directly. The price is the MBCR flaw: a long path of healthy nodes can cost more than a short path through one weak node, so the penalty for the lowest class must be large against a typical link cost.

A point no source addresses. All these results assume the metric of a link or node is fixed while the protocol converges. A battery class that changes during convergence is a topology change. The feasibility condition of Babel, or sequence numbers in the DSDV style, are the known tools for that case.

### B7. Does energy-aware routing help in practice?

Sources: all of the above, plus [the Springer chapter](https://cgi.di.uoa.gr/~mkaralio/wp-content/uploads/papers/B1-Routing_metrics_for_Wireless_Mesh_Networks-Springer08.pdf) for the Kim et al. finding, and [Sivagami et al., arXiv 1005.1739](https://www.arxiv.org/abs/1005.1739) (abstract only). A testbed paper by Grobler, Marais and Krige was not opened (PubMed Central refused). A search result says it found real-world performance of energy-aware protocols significantly lower than simulation predicted. That statement is unverified.

Evidence for a benefit.

- Kamgueu et al.: 14% lifetime in a 20-node simulation at a duty cycle near 1%, with 2 to 3 points less delivery.
- The RPL survey: 12% to 56% in simulations and 40% on a 7-node testbed.
- WirelessHART: 37% on a testbed with central computation.
- EGAL: very large gains in LoRa, where one hop at a high spreading factor is expensive.
- Sivagami et al. (abstract): adding remaining energy to parent selection in the Collection Tree Protocol gave better load distribution in simulation and on IRIS motes. No figures in the abstract.

Evidence for limits and harm.

- Kim et al., quoted in the chapter: once overhearing is counted the classic metrics behave alike.
- Span: forwarding traffic was a small part of energy in 802.11. The idle and sleep columns alone predicted the energy remaining.
- Kunz: stale energy information costs up to 10%.
- Kamgueu et al.: lower delivery when link quality is ignored.
- The survey: churn, herding, larger advertisements, tiny networks in the evaluations.
- RFC 6551 itself asks for coarse thresholds because fine updates destabilise routing.

When it helps. When forwarding is a large part of a relay's budget, when there are real alternative paths of similar quality, and when the energy value is coarse and slow. When it hurts. When it replaces link quality, when it is fine-grained, when it is old, and when the network is so sparse that there is no alternative path and the metric only adds control traffic.

Position of the described LoRa protocol. Radios sleep outside their slots, so idle listening does not dominate as in Span. A LoRa frame at a slow data rate stays on the air for a long time (EGAL notes that each step up in spreading factor nearly doubles the energy per packet), so forwarding load is a large part of a relay's budget. The 1% duty cycle caps how much a relay can forward at all. These three facts put the protocol in the region where the literature finds a benefit. The small size of the network limits the number of alternative paths, which caps the gain.

### B8. Battery estimation on cheap boards

Source: [Battery University, BU-903, how to measure state of charge](https://batteryuniversity.com/article/bu-903-how-to-measure-state-of-charge) (full text). It is a general reference and not a measurement of a specific board.

Findings. Voltage is distorted by any load, which the article calls the most blatant error of the method. A proper open-circuit reading needs rest, "at least four hours". For lithium iron phosphate, lithium manganese and NMC, about 80% of the stored energy sits in a flat part of the voltage curve. Voltage shows full and low, and "the important middle section cannot be estimated accurately". Coulomb counting works better for lithium-ion and still needs calibration. The article gives real examples of gauges that were wrong by 10 to 25 points. It gives no recommended granularity.

Other evidence in this survey. Kamgueu et al. did not use voltage. They ran a battery model fed by the time spent in each radio state. EGAL's gateway estimates each node's battery from the traffic it relayed and the spreading factor used. One RPL testbed design used battery voltage directly and its authors claimed it is a good indicator. The survey reports that claim without endorsing it.

Reading. Voltage can separate "plenty", "low" and "critical" for lithium-ion if it is read just after wake-up and before the transmitter loads the cell. For LiFePO4 it can separate only "not low" from "low". A node that knows its own airtime and receive time can count energy out far better than it can measure energy left. This paragraph is an inference from the source. No source read here gives a figure for the accuracy of an ESP32 or nRF52 analogue input on a battery divider. That measurement is missing from this report.

## Patterns that keep appearing

1. **Join as a leaf, earn the relay role.** Thread, RPL and LEACH all start a node in the cheap state. The relay role is granted by a rule and can be taken away.
2. **Two thresholds with a gap.** Thread uses 16 and 23. MRHOF uses a switch threshold. EAOF uses MIN_ENER. The subterranean mesh acts only at 10% steps with a margin of 10 levels. Every scheme that works has a dead band.
3. **Random delay before a role change, then check again.** Thread waits up to 120 s. Span waits by its backoff formula. Both re-evaluate the condition at expiry.
4. **Decide by timing.** Span (energy and utility shorten the wait), Bluetooth friendship (receive window and RSSI shorten the offer delay) and Meshtastic (low SNR shortens the contention window) all let the best candidate speak first and let the others hear it and stay quiet. None of them adds a field for the election.
5. **Local coverage tests beat global counts.** Wu and Li, Span and OLSR all ask "do I connect neighbours that would otherwise be apart". Thread's count needs extra rules to cover location.
6. **Check redundancy before stepping down, and overlap the handover.** Thread requires 7 router neighbours and comparable connectivity. Span keeps forwarding during a grace period.
7. **Coarse energy values.** OLSR has 8 willingness levels. RFC 6551 asks for multi-threshold updates. Wu et al. use discrete energy levels. The subterranean mesh acts at 10 levels. Battery physics agrees.
8. **Link quality first, energy second.** EAOF, CMMBCR and widest-shortest all keep the reliable metric in charge and let energy choose among acceptable paths. Routing algebra explains why that order is the safe one.
9. **Energy as expected lifetime.** RFC 6551 and ELT define the value as time left under current load. That makes mains power, big batteries and harvesters comparable.
10. **The node with the global view can do more.** WirelessHART, EGAL and the subterranean mesh all balance centrally and report the largest gains.
11. **The leaf sleeps and one parent holds its mail.** Thread, Zigbee, Bluetooth Mesh and LoRaWAN relay all do this.

## What is contested or unproven

1. **Size of the lifetime gain.** Reported gains run from 12% to 457%. Almost all are simulations with 6 to 25 nodes. The two hardware results read here are 37% (WirelessHART, central) and 70% less energy (EGAL, central, LoRa). No distributed energy-aware scheme was found with a hardware lifetime measurement of comparable quality.
2. **Whether routing load matters at all.** Span and Kim et al. found that listening and overhearing swamp forwarding in 802.11. Kamgueu et al. and EGAL found a clear effect in duty-cycled and LoRa networks. The answer depends on the radio and the MAC. For a TDMA LoRa network it has to be computed from the slot plan.
3. **Bottleneck or additive.** RFC 6551 and Kamgueu et al. use the path minimum. MBCR, Chang et al. and MRHOF-style composites add. The algebra favours additive or link-quality-first for loop freedom. Nobody in the sources read compared the two families under the same conditions with stability measured.
4. **Fine or coarse values.** Kamgueu et al. use 256 levels and report no instability, in a 20-node simulation with no count of parent changes. RFC 6551 and the survey warn against fine values. No source measured churn as a function of the number of levels.
5. **Voltage as a battery gauge.** One testbed paper relies on it. The battery reference says the middle of the curve is unreadable.
6. **Definition of lifetime.** First node death (Kamgueu, LEACH, ELT), delivery below 90% (Span), 1% or 10% of nodes dead (Wu et al.). Schemes that balance energy look best under first node death and can look worse under delivery, because nodes then die together.
7. **Automatic relay choice against placement.** Meshtastic's experience is that placement decides whether a router helps. No automatic scheme read here uses elevation or coverage area directly. Span's utility term and Meshtastic's SNR window are the nearest proxies.
8. **Stale information.** Kunz measured up to 10% loss in mobile networks with 2-second hellos. For a static network with slow battery drain the staleness should matter far less. That expectation was not found tested.

## Gaps where something new could be done

Each gap below is named only after a search for prior work. The searches are described so the gap can be challenged. A single pass of web search cannot prove absence, so each one is a candidate that needs a deeper literature check before it is claimed in a paper.

1. **Remaining duty-cycle budget as a routed resource.** Searched: LoRa mesh routing metrics with duty cycle, airtime budget, relay load and duty-cycle-aware routing. Found: a preprint with a cost of hop count, relay load and link quality. A paper that measures how the duty cycle lowers delivery because relays must wait. A cooperative relaying paper that notes a relay may be unable to forward everything it hears. The subterranean mesh, which reports relay duty cycle as a result. Not found: a routing metric in which a relay advertises how much of its regulatory airtime budget is left and routes avoid relays that are near the limit. In a 1% network this budget can run out long before the battery does. It is a bottleneck resource with the same algebra as battery, and it recovers by itself as the regulatory time window moves on, which battery does not.

2. **A coarse energy class inside a distance-vector metric with a machine-checked proof.** Searched: residual energy metrics with loop-freedom proofs, strict monotonicity, lexicographic ETX and energy, formal verification. Found: the general theory (Sobrinho, Griffin, Babel's conditions). RPL schemes that rely on the rank rule. The survey's remark that monotonicity of composites must hold. Not found: an energy-aware distance-vector metric whose strict monotonicity and convergence are proved for the exact encoding on the wire, including the case in which the class changes during convergence. The pieces exist. The assembly, with a proof assistant, was not found.

3. **Distributed router or leaf self-election for a LoRa TDMA mesh.** Searched: LoRa mesh automatic relay selection, role assignment, battery-aware relay. Found: EGAL (the gateway assigns), the subterranean mesh (a server computes and standby nodes take over), LoRaWAN relay (provisioned), Meshtastic (manual roles, automatic rebroadcast timing). Not found: a LoRa mesh in which each node decides by itself to be router or sleeping leaf from local coverage and its own battery, with Thread-style thresholds or a Span-style backoff mapped onto slots. Bluetooth Mesh has a research line on automatic relay selection that was not opened, so the idea is not new in general. Its application to a slotted, duty-cycle-limited LoRa network appears open.

4. **Role cost expressed in the slot plan.** Searched together with gap 3. In every system read, the cost of being a relay is either "radio always on" (Thread, Zigbee, Span, Bluetooth relay) or left implicit. Not found: an election rule whose input is the marginal cost of the role in receive windows and airtime per superframe, which a TDMA node can compute exactly. This follows from Span's formula once the energy model is replaced. It is listed as a gap with lower confidence because no search was run on that exact phrasing.

5. **Coordinator-side battery estimation feeding a distributed metric.** EGAL estimates batteries at the gateway from observed traffic and then decides centrally. Kunz shows that advertised values go stale. Not found in the searches for gaps 1 to 3: a hybrid in which the coordinator's estimate only sets coarse classes or thresholds, and the nodes keep routing by distance vector. This is a design observation more than a searched gap. It is listed for completeness and should be treated as unverified.

Items that looked like gaps and are not. Using energy to bias a relay election without sending it (Span, 2001). Lowering willingness to relay as the battery drains (OLSR, 2003). Link quality first with energy as tie-break and a switching margin (EAOF). Acting only at coarse battery steps (subterranean mesh, RFC 6551). A proxy that speaks for a device too poor to join (Zigbee Green Power). All of these are prior art and can be used freely.

## Source list

Opened and read in full or in the sections named: OpenThread guides and source files, Silicon Labs Zigbee and Bluetooth Mesh documents, Bluetooth SIG directed forwarding page, RFC 3626, RFC 6550, RFC 6551, RFC 6719, RFC 8966, Span, Wu et al. 2002, LEACH, Kamgueu et al., the RPL survey by Ghaleb et al., the Springer chapter on routing metrics, Sobrinho 2005, Metarouting, Kunz, Wu et al. on WirelessHART, EGAL, Udugampola et al., Meshtastic documentation and blog, The Things Network relay page, Battery University BU-903.

Abstract or landing page only: Xu et al. (GAF and CEC), Sobrinho 2002, the Zenodo record on Bluetooth relay set-up, Sivagami et al.

Not opened, described through others or through search results only: the Thread specification, the Zigbee specification, LoRa Alliance TS011, Toh 2001, Singh, Woo and Raghavendra 1998, Kim et al., Chang and Tassiulas 2004, Iova et al., ASCENT, the Bluetooth relay selection papers by Reno et al. and Hansen et al., Grobler et al., Lassouaoui et al., RFC 6552.
