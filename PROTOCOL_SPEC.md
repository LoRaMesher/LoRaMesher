# LoRaMesher Protocol Specification

**Version**: 3.0
**Last Updated**: 2026-12-28
**Protocol Type**: Distance-Vector Mesh Routing with Power-Aware TDMA and Sponsor-Based Joining

This document provides the complete technical specification for the LoRaMesher protocol, a distance-vector routing protocol designed for LoRa mesh networks with TDMA coordination. Unimplemented and disabled features are described in [Section 10](#10-future-work-and-research-directions).

**Compatibility.** All nodes of a network run the same release. A node of release 2.x cannot read the frames of release 3.0.0, and a 3.0.0 node refuses the sync beacon of 2.x (Section 3.2, receiver rules of the sync beacon). A network with a key and a node without that key do not read each other's frames ([Section 3.4.7](#347-mixed-networks)).

## Table of Contents

1. [Protocol Overview](#1-protocol-overview)
   - 1.1 [Design Principles](#11-design-principles)
   - 1.2 [Network Architecture](#12-network-architecture)
   - 1.3 [Protocol Stack](#13-protocol-stack)
2. [State Machine Specification](#2-state-machine-specification)
   - 2.1 [Protocol States](#21-protocol-states)
   - 2.2 [State Descriptions](#22-state-descriptions)
   - 2.3 [State Transition Triggers](#23-state-transition-triggers)
3. [Message Format Specification](#3-message-format-specification)
   - 3.1 [Message Type Organization](#31-message-type-organization)
   - 3.2 [Core Message Types](#32-core-message-types)
   - 3.3 [Message Serialization](#33-message-serialization)
   - 3.4 [Authenticated Mode](#34-authenticated-mode)
4. [Routing Algorithm](#4-routing-algorithm)
   - 4.1 [Distance-Vector Algorithm](#41-distance-vector-algorithm)
   - 4.2 [Loop Prevention](#42-loop-prevention)
   - 4.3 [Route Aging](#43-route-aging)
   - 4.4 [Network Topology Examples](#44-network-topology-examples-and-routing-behavior)
   - 4.5 [Routing Table Architecture](#45-routing-table-architecture)
   - 4.6 [Routing Table Broadcast Slicing](#46-routing-table-broadcast-slicing)
5. [Network Synchronization (TDMA)](#5-network-synchronization-tdma)
   - 5.1 [Superframe Structure](#51-superframe-structure)
   - 5.2 [Timing Parameters](#52-timing-parameters)
   - 5.3 [Synchronization Protocol](#53-synchronization-protocol)
   - 5.4 [Slot Allocation](#54-slot-allocation)
   - 5.5 [Multi-Hop Synchronization Strategy](#55-multi-hop-synchronization-strategy)
   - 5.6 [Control Slot Allocation Strategy](#56-control-slot-allocation-strategy)
   - 5.7 [TX Guard Time Mechanism](#57-tx-guard-time-mechanism)
   - 5.8 [Power-Aware Slot Allocation](#58-power-aware-slot-allocation)
   - 5.9 [Network Manager Election Sequence](#59-network-manager-election-sequence)
   - 5.10 [Application Data Slot Timing API](#510-application-data-slot-timing-api)
     - 5.10.5 [Silent Window Accessor](#5105-silent-window-accessor)
6. [Network Discovery & Joining](#6-network-discovery--joining)
   - 6.1 [Network Discovery Process](#61-network-discovery-process)
   - 6.2 [Discovery Messages](#62-discovery-messages)
   - 6.3 [Join Process](#63-join-process)
   - 6.4 [Sponsor-Based Join Protocol](#64-sponsor-based-join-protocol)
   - 6.5 [Warm Restart](#65-warm-restart)
7. [Packet Structure](#7-packet-structure)
   - 7.1 [Physical Layer Frame](#71-physical-layer-frame)
   - 7.2 [LoRaMesher Frame Structure](#72-loramesher-frame-structure)
   - 7.3 [Header Field Descriptions](#73-header-field-descriptions)
   - 7.4 [Maximum Frame Sizes](#74-maximum-frame-sizes)
8. [Error Handling](#8-error-handling)
   - 8.1 [Error Classification](#81-error-classification)
   - 8.2 [Error Recovery Mechanisms](#82-error-recovery-mechanisms)
9. [Performance Characteristics](#9-performance-characteristics)
   - 9.1 [Timing Requirements](#91-timing-requirements)
   - 9.2 [Scalability Limits](#92-scalability-limits)
   - 9.3 [LoRa Air Time Calculations](#93-lora-air-time-calculations)
   - 9.4 [Memory Usage](#94-memory-usage)
   - 9.5 [Duty Cycle Ledger](#95-duty-cycle-ledger)
10. [Future Work and Research Directions](#10-future-work-and-research-directions)
    - 10.1 [Open Research Questions](#101-open-research-questions)
    - 10.2 [Implementation and Testing Requirements](#102-implementation-and-testing-requirements)
    - 10.3 [System Architecture Evolution](#103-system-architecture-evolution)
    - 10.4 [Protocol Extensions](#104-protocol-extensions)
    - 10.5 [Performance Optimization](#105-performance-optimization)
    - 10.6 [Planned Message Types and Protocols](#106-planned-message-types-and-protocols)
11. [Conclusion](#11-conclusion)

---

## 1. Protocol Overview

### 1.1 Design Principles

LoRaMesher is designed around these core principles:

- **Distance-Vector Routing**: Each node maintains routing tables with hop counts and link quality metrics
- **TDMA Coordination**: Time-division multiple access prevents collisions and enables network synchronization
- **Service-Oriented Architecture**: Protocol functionality is separated into distinct services
- **Hierarchical Network Management**: Special network manager nodes coordinate timing and topology
- **Adaptive Link Quality**: Multiple metrics determine optimal routing paths

### 1.2 Network Architecture

```mermaid
graph TB
    subgraph "Mesh Network"
        NM[Network Manager]
        N1[Node 1]
        N2[Node 2]
        N3[Node 3]
        N4[Node 4]
        N5[Node 5]
    end
    
    NM -.->|Sync/Coord| N1
    NM -.->|Sync/Coord| N2
    N1 <-->|Data/Route| N2
    N1 <-->|Data/Route| N3
    N2 <-->|Data/Route| N4
    N3 <-->|Data/Route| N4
    N4 <-->|Data/Route| N5
    N5 <-->|Data/Route| N3
    
    style NM fill:#ff9999
    style N1 fill:#99ccff
    style N2 fill:#99ccff
    style N3 fill:#99ccff
    style N4 fill:#99ccff
    style N5 fill:#99ccff
```

#### 1.2.1 Address Space

The 16-bit `AddressType` is partitioned:

| Range | Meaning |
|-------|---------|
| `0x0000` | Reserved / invalid |
| `0x0001 – 0x7FFF` | Unicast node addresses |
| `0x8000 – 0xFFFE` | Group / multicast addresses |
| `0xFFFF` | Broadcast |

Node addresses are generated into the unicast range so a node never self-assigns a group or broadcast address, and configuration validation rejects a configured node address outside it (`0` still requests auto-assignment). A received frame whose source is not a unicast address is dropped before any handler sees it. Reliable (acknowledged) unicast accepts only unicast destinations. Group membership is local state and is not propagated across the mesh.

### 1.3 Protocol Stack

```mermaid
graph TB
    App[Application Layer]
    Msg[Message Layer]
    Route[Routing Service]
    Net[Network Service]
    Sync[Synchronization Service]
    Radio[Radio Hardware Layer]
    
    App --> Msg
    Msg --> Route
    Route --> Net
    Net --> Sync
    Sync --> Radio
    
    style App fill:#e1f5fe
    style Msg fill:#f3e5f5
    style Route fill:#e8f5e8
    style Net fill:#fff8e1
    style Sync fill:#fce4ec
    style Radio fill:#f1f8e9
```

---

## 2. State Machine Specification

### 2.1 Protocol States

The LoRaMesher protocol operates in seven distinct states:

```mermaid
stateDiagram-v2
    [*] --> INITIALIZING
    INITIALIZING --> DISCOVERY : Start
    INITIALIZING --> NETWORK_MANAGER : Start (role NETWORK_MANAGER)
    DISCOVERY --> JOINING : Sync beacon received
    DISCOVERY --> NETWORK_MANAGER : Discovery timeout (role AUTO)
    DISCOVERY --> FAULT_RECOVERY : Winner silent (role NETWORK_MANAGER)
    JOINING --> NORMAL_OPERATION : Join accepted
    JOINING --> FAULT_RECOVERY : Join rejected or timeout
    NORMAL_OPERATION --> FAULT_RECOVERY : Sync beacons missed
    NORMAL_OPERATION --> JOINING : Another manager of the network stays
    NETWORK_MANAGER --> DISCOVERY : Yield or demotion
    NETWORK_MANAGER --> JOINING : Own network under a lower-address manager
    FAULT_RECOVERY --> JOINING : Sync beacon received
    FAULT_RECOVERY --> NM_ELECTION : Election backoff expired
    FAULT_RECOVERY --> DISCOVERY : No election or stronger claim
    FAULT_RECOVERY --> NETWORK_MANAGER : No election (role NETWORK_MANAGER)
    NM_ELECTION --> NETWORK_MANAGER : Window closed
    NM_ELECTION --> DISCOVERY : Stronger claim
    NM_ELECTION --> JOINING : Sync beacon received
```

A member never becomes manager directly: it passes through `FAULT_RECOVERY` and `NM_ELECTION`.
A manager never becomes a member directly: it passes through `JOINING`, and through `DISCOVERY`
first unless a sync beacon made it yield.
No state ends the protocol. `Stop()` does, and it returns the node to `INITIALIZING`.

Two events act from several states and are left out of the diagram:
- **Promotion at run time** (`SetNodeRole(NETWORK_MANAGER)`, Section 6.1.2): from `INITIALIZING`,
  `DISCOVERY`, `FAULT_RECOVERY` or `NM_ELECTION` the node creates a network and enters
  `NETWORK_MANAGER`.
- **Warm restart** (Section 6.5.2): a member resumes in `NORMAL_OPERATION`, a manager listens in
  `DISCOVERY` before it resumes in `NETWORK_MANAGER`.

### 2.2 State Descriptions

#### INITIALIZING
- **Purpose**: System startup and hardware configuration
- **Duration**: 1-5 seconds
- **Activities**: 
  - Initialize radio hardware
  - Load configuration parameters
  - Start protocol services
- **Transitions**: 
  - Start, role AUTO or NODE_ONLY → `DISCOVERY`
  - Start, role NETWORK_MANAGER → `NETWORK_MANAGER` (discovery is skipped, Section 6.1.2)
  - Failure → `Start()` returns an error and the protocol does not run

#### DISCOVERY
- **Purpose**: Find existing networks or create new one
- **Duration**: 10-30 seconds (configurable)
- **Activities**:
  - Listen for network beacons
  - Broadcast discovery messages
  - Evaluate network options
- **Transitions**:
  - Sync beacon received → `JOINING`
  - Timeout with no networks, role AUTO → `NETWORK_MANAGER`. A NODE_ONLY node stays in
    `DISCOVERY`. A node that surrendered in an election first listens through
    `kMaxSurrenderDiscoveryRetries` further discovery windows.
  - Role NETWORK_MANAGER, surrendered, winner silent through all those windows → `FAULT_RECOVERY`
    (a new election backoff starts)

#### JOINING
- **Purpose**: Connect to discovered network
- **Duration**: 5-15 seconds
- **Activities**:
  - Send join request to network manager (Section 6.3.3)
  - Negotiate slot assignment
  - Synchronize with network timing
- **Transitions**:
  - Join successful → `NORMAL_OPERATION`
  - Join rejected, or no response within the join timeout (13 superframes) → `FAULT_RECOVERY`.
    The round counts as failed and the next one waits (Section 6.3.3, join rounds)

#### NORMAL_OPERATION
- **Purpose**: Standard data communication and routing
- **Duration**: Indefinite
- **Activities**:
  - Process and forward data messages
  - Maintain routing tables
  - Participate in network synchronization
- **Transitions**:
  - The missed-beacon counter reaches `kMaxNoReceivedSyncBeacons` (5), which is five consecutive
    superframes that ended without a sync beacon (Section 5.9) → `FAULT_RECOVERY`
  - Sync beacon of the node's own `network_id` under another manager that stays by the order of
    Section 5.9.1 → `JOINING` with that manager

#### NETWORK_MANAGER
- **Purpose**: Coordinate network timing and topology
- **Duration**: Indefinite
- **Activities**:
  - Broadcast synchronization beacons
  - Manage slot allocations
  - Handle join requests
  - Coordinate routing updates
- **Transitions**:
  - NM_CLAIM for its own network received from a claimant that outranks it (Section 5.9), or
    demotion at run time (`SetNodeRole(NODE_ONLY)` or `SetNodeRole(AUTO)`) → `DISCOVERY`. The node stops sending
    beacons and joins the next network it hears like any other node.
  - Sync beacon received that carries the node's own `network_id` and names another manager that
    stays by the order of Section 5.9.1 → `JOINING`. The node stops sending beacons and joins that manager
    with the beacon it heard.

#### FAULT_RECOVERY
- **Purpose**: Handle connection loss and network failures
- **Duration**: 30-60 seconds
- **Activities**:
  - Attempt to reconnect to known networks
  - Clear stale routing information
  - Reset synchronization state
- **Transitions**:
  - Election backoff expires (role AUTO or NETWORK_MANAGER, Section 5.9) → `NM_ELECTION`
  - NM_CLAIM received from a claimant that outranks the node (Section 5.9) → `DISCOVERY`
  - Sync beacon received, for every role → `JOINING`: the node joins the manager named in the
    beacon with that beacon, as it does in `NM_ELECTION`. A pending election is cancelled
  - No election pending (NODE_ONLY node, also one that took that role during the backoff, or entry
    from `JOINING`) → discovery restarts: `DISCOVERY`, or `NETWORK_MANAGER` for the NETWORK_MANAGER
    role

#### NM_ELECTION
- **Purpose**: Election backoff expired; node has broadcast NM_CLAIM and is waiting for counter-claims before calling CreateNetwork().
- **Transitions**:
  - → `NETWORK_MANAGER` : timeout (2 × slot_duration) expires with no higher-priority claim received
  - → `DISCOVERY` : higher-priority NM_CLAIM received; surrender and seek to join winner
  - → `DISCOVERY` : role changed to NODE_ONLY at run time; the election is cancelled
  - → `JOINING` : sync beacon received, so a manager is alive and the node joins its network

### 2.3 State Transition Triggers

| From State | To State | Trigger | Condition |
|------------|----------|---------|-----------|
| INITIALIZING | DISCOVERY | Start | Role AUTO or NODE_ONLY |
| INITIALIZING | NETWORK_MANAGER | Start | Role NETWORK_MANAGER |
| DISCOVERY | JOINING | Network Found | Valid sync beacon received |
| DISCOVERY | NETWORK_MANAGER | Timeout | Role AUTO, no network found after the timeout (after the surrender windows if the node surrendered) |
| DISCOVERY | FAULT_RECOVERY | Winner Silent | Role NETWORK_MANAGER, surrendered, no beacon through the surrender windows |
| JOINING | NORMAL_OPERATION | Join Success | JOIN_RESPONSE with status ACCEPTED |
| JOINING | FAULT_RECOVERY | Join Failed | JOIN_RESPONSE with a rejection, or no response within the join timeout. The failed round starts a pause before the next one (Section 6.3.3) |
| NORMAL_OPERATION | FAULT_RECOVERY | Connection Lost | Missed-beacon counter at `kMaxNoReceivedSyncBeacons` (five consecutive missed beacons) |
| NORMAL_OPERATION | JOINING | Manager Changed | Sync beacon with its own `network_id` that names another manager than the one the node follows, when that manager stays by the order of Section 5.9.1 or the node's own manager went silent (Section 5.9). The node gives back its control slot index |
| NETWORK_MANAGER | DISCOVERY | Yield | NM_CLAIM for its own network from a claimant that outranks it, or demotion at run time |
| NETWORK_MANAGER | JOINING | Yield | Sync beacon with its own `network_id` that names a manager that stays (Section 5.9.1) |
| FAULT_RECOVERY | JOINING | Network Found | Valid sync beacon received, any role |
| FAULT_RECOVERY | NM_ELECTION | Backoff Expired | Election backoff ran out, NM_CLAIM sent |
| FAULT_RECOVERY | DISCOVERY | Surrender | NM_CLAIM from a claimant that outranks the node |
| FAULT_RECOVERY | DISCOVERY | Restart Discovery | No election pending, role AUTO or NODE_ONLY |
| FAULT_RECOVERY | NETWORK_MANAGER | Restart Discovery | No election pending, role NETWORK_MANAGER |
| NM_ELECTION | NETWORK_MANAGER | Window Closed | 2 × slot_duration without an NM_CLAIM from a claimant that outranks the node |
| NM_ELECTION | DISCOVERY | Surrender | NM_CLAIM from a claimant that outranks the node |
| NM_ELECTION | DISCOVERY | Election Cancelled | `SetNodeRole(NODE_ONLY)` at run time |
| NM_ELECTION | JOINING | Network Found | Valid sync beacon received |
| INITIALIZING, DISCOVERY, FAULT_RECOVERY, NM_ELECTION | NETWORK_MANAGER | Promotion | `SetNodeRole(NETWORK_MANAGER)` at run time |

---

## 3. Message Format Specification

### 3.1 Message Type Organization

Messages use a bit-field organization for systematic categorization and efficient parsing:

#### 3.1.1 Bit-Field Structure

```cpp
/**
 * Message Type Organization (8-bit field):
 * - Bits 7-4 (high nibble): Main message category
 * - Bits 3-0 (low nibble): Subtype within the category
 *
 * The byte has room for 16 main categories with 16 subtypes each. A node accepts
 * the four categories below with subtypes 1 to 15 and discards a frame with any
 * other type value
 */
enum class MessageType : uint8_t {
    // Main categories (high nibble)
    DATA_MSG = 0x10,     // 0001 xxxx: Data message category
    CONTROL_MSG = 0x20,  // 0010 xxxx: Control message category
    ROUTING_MSG = 0x30,  // 0011 xxxx: Routing message category
    SYSTEM_MSG = 0x40,   // 0100 xxxx: System message category

    // Complete message types with categories + subtypes
    // Data messages (0x1x)
    DATA = 0x11,           // 0001 0001: Regular data message
    DATA_BROADCAST = 0x12, // 0001 0010: Network-wide broadcast
    DATA_RELIABLE = 0x13,  // 0001 0011: Acknowledged (reliable) data message
    DATA_GROUP = 0x14,     // 0001 0100: Group (multicast) data message

    // Control messages (0x2x)
    ACK = 0x21,          // 0010 0001: Acknowledgment of a reliable/group message
    // 0x23 and 0x24 are reserved.

    // Routing messages (0x3x)
    HELLO = 0x31,        // 0011 0001: Hello packet (reserved, not currently used)
    ROUTE_TABLE = 0x32,  // 0011 0010: Routing table update

    // System messages (0x4x)
    SYNC = 0x41,         // 0100 0001: Multi-hop sync beacon (SYNC_BEACON, Section 3.2.4)
    JOIN_REQUEST = 0x42, // 0100 0010: Request to join network
    JOIN_RESPONSE = 0x43,// 0100 0011: Response to join request
    SLOT_REQUEST = 0x44, // 0100 0100: Request slot allocation
    SLOT_ALLOCATION = 0x45, // 0100 0101: Slot allocation response
    SYNC_BEACON_LEGACY = 0x46,  // 0100 0110: Sync beacon of release 2.0.0. Never sent, refused when received
    NM_CLAIM = 0x47,     // 0100 0111: Broadcast during NM election to claim the Network Manager role

    // Bulk transfer (0x5x): reserved for release 3.1, never sent by 3.0.0 (Section 3.1.3)
    BULK_MSG = 0x50,            // 0101 xxxx: Bulk transfer category
    BULK_SESSION_OFFER = 0x51,  // 0101 0001: Reserved
    BULK_SESSION_ANSWER = 0x52, // 0101 0010: Reserved
    BULK_DATA = 0x53,           // 0101 0011: Reserved
    BULK_ACK = 0x54,            // 0101 0100: Reserved
};
```

#### 3.1.2 Category Benefits

**Efficient Parsing**: Nodes can quickly determine message category using bit masking:
```cpp
MessageType main_type = static_cast<MessageType>(message_type & 0xF0);
if (main_type == MessageType::SYSTEM_MSG) {
    // Handle system message
}
```

**Systematic Extension**: New message types can be added systematically within existing categories or by creating new categories.

**Protocol Evolution**: Of the 256 values of the type byte, 16 are defined. The validity check (`message_type::IsValidType`) accepts 60: the four categories `0x1x` to `0x4x` with subtypes 1 to 15. A new subtype in one of these categories passes the check as it is and is dropped by nodes that have no handler for it. A new category, or subtype 0, needs a change of the check on every node.

#### 3.1.3 Types Reserved for Bulk Transfer

Release 3.1 is planned to add a bulk transfer mode: sessions between two nodes that send images, firmware and files with radio settings of their own. Release 3.0.0 sends none of its frames. It reserves the room so that 3.1 nodes can run in a network that still has 3.0.0 nodes.

| Type | Plain | With a network key | Meaning in 3.1 |
|------|-------|--------------------|----------------|
| `BULK_SESSION_OFFER` | `0x51` | `0xD9` | A node offers a session |
| `BULK_SESSION_ANSWER` | `0x52` | `0xDA` | The other node accepts or refuses |
| `BULK_DATA` | `0x53` | `0xDB` | A block of the transfer |
| `BULK_ACK` | `0x54` | `0xDC` | Which blocks arrived |

The form with a key is the plain value with the protected bit `0x80` and the encrypted bit `0x08`, as for every type.

**What a 3.0.0 node does with one.** Its radio layer drops the frame before it reaches the protocol, whatever the destination and with or without a key. The node does not answer, does not forward the frame and does not log above DEBUG. It counts the frame in `ProtectedFrameDrops::reserved_type` (`IHardwareManager::GetProtectedFrameDrops()`). `IsValidType()` refuses the four values, so a 3.0.0 node cannot build or send such a frame.

**Capability bit.** Bit `0x02` of the capabilities byte of a routing table entry (Section 3.2.3) is `BULK_TRANSFER`. A 3.0.0 node never sets it for itself: `setNodeCapabilities()` clears it. Every node stores the capabilities byte another node announces and passes it on in its own routing frames as it came, all eight bits, so the bit of a 3.1 node reaches every node of the network through 3.0.0 nodes.

**Rule for a 3.1 node.** A 3.1 node must not open a session with a node that does not announce `BULK_TRANSFER`, and must not send a bulk frame that such a node would have to forward. A route for bulk frames therefore needs the bit on every hop. Towards 3.0.0 nodes a 3.1 node behaves as a 3.0.0 node. A node whose capabilities are not known yet (byte 0, Section 3.2.3) counts as not capable.

### 3.2 Core Message Types

#### 3.2.1 Join Messages
```cpp
// Join process messages with sponsor support
JOIN_REQUEST  = 0x42,  // Request to join network (with sponsor support)
JOIN_RESPONSE = 0x43,  // Response to join request (with routing semantics)
```

**JOIN_REQUEST Format**:
```cpp
struct JoinRequestHeader {
    // Standard message header (6 bytes)
    AddressType destination;        // Network Manager or next hop (2 bytes)
    AddressType source;             // Requesting node address (2 bytes)
    MessageType type = JOIN_REQUEST; // Message type 0x42 (1 byte)
    uint8_t payload_size;           // Size of join request payload (1 byte)

    // Join request specific fields (6 bytes)
    uint8_t requested_slots;        // Number of data slots requested (1 byte)
    AddressType next_hop;           // Next hop for message forwarding (2 bytes)
    AddressType sponsor_address;    // Sponsor node address (0 = no sponsor) (2 bytes)
    uint8_t hop_count;              // Hops from joining node (incremented on forward) (1 byte)
};
```

**JOIN_RESPONSE Format**:
```cpp
struct JoinResponseHeader {
    // Standard message header (6 bytes)
    AddressType destination;         // Sponsor address (immediate routing) (2 bytes)
    AddressType source;              // Network Manager address (2 bytes)
    MessageType type = JOIN_RESPONSE; // Message type 0x43 (1 byte)
    uint8_t payload_size;            // Size of response payload (1 byte)

    // Join response specific fields (9 bytes)
    uint16_t network_id;             // Network identifier (2 bytes)
    uint8_t allocated_slots;         // Number of allocated data slots (1 byte)
    ResponseStatus status;           // Response status code (1 byte)
    AddressType next_hop;            // Next hop for message forwarding (2 bytes)
    AddressType target_address;      // Final recipient (joining node) (2 bytes)
    uint8_t control_slot_index;      // Assigned control slot index (1 byte)

    // Optional superframe info in payload
};
```

**Control Slot Index**:
The Network Manager assigns each joining node a unique `control_slot_index` tracked in-memory in the NM's routing table:
- NM itself has `control_slot_index = 0`
- New joining nodes get the **lowest available** index not currently assigned
- **Re-joining nodes** reuse their previously assigned index (looked up from NM's routing table)
- Departed nodes' indices are recycled for future joiners
- Valid indices are `0 .. max_network_nodes - 1`, so a network holds at most `max_network_nodes` nodes, the NM included. When no index is free the NM answers `REJECTED`
- Value `0xFF` indicates unassigned (used for non-ACCEPTED responses)

**Receiver validation**: A joining node drops a response, whatever its status, whose `network_id` differs from the network of the beacon it answered with its request. It acts on an `ACCEPTED` response only when `control_slot_index` is one a member can hold: not 0 (the NM's index), not `0xFF`, below `max_network_nodes`, and inside the slot table after the sync band. Any other `ACCEPTED` response is dropped as a whole and counted. The node stays in JOINING and retries as if no response had arrived.

This ensures collision-free CONTROL slot allocation, prevents index inflation on re-join, and recycles indices from departed nodes. Each node's CONTROL_TX slot position is: `sync_beacon_slots + control_slot_index`.

**JOIN_RESPONSE Status Codes**:
- `ACCEPTED = 0x00`: Join request accepted, slot allocated
- `REJECTED = 0x01`: Join request rejected due to constraints
- `CAPACITY_EXCEEDED = 0x02`: Network at capacity
- `AUTHENTICATION_FAILED = 0x03`: Authentication failed
- `RETRY_LATER = 0x04`: Temporarily rejected, retry after delay
- `RESERVED = 0x05`: Reserved for future use

**Key Routing Semantics**:
- **destination**: the Network Manager in a JOIN_REQUEST; the sponsor, then the joining node, in a JOIN_RESPONSE
- **next_hop**: Immediate next hop for message routing
- **target_address**: Final recipient for end-to-end delivery
- **sponsor_address**: Intermediate node facilitating join for nodes beyond Network Manager range

**Sponsor-Based Join Flow**:
1. Joining node selects sponsor (first sync beacon sender)
2. JOIN_REQUEST routed via sponsor to Network Manager
3. Network Manager sends JOIN_RESPONSE to sponsor with target_address=joining_node. It answers only a JOIN_REQUEST whose next_hop is 0 or its own address. A request it hears with another next_hop is still on its way to that node and is ignored, so the answer leaves after the sponsor has sent its forward and the sponsor is listening when it arrives.
4. Sponsor forwards response to final target (joining node)

#### 3.2.2 Routing Messages
```cpp
// Routing protocol messages
HELLO = 0x31,        // Hello packet (reserved, not currently implemented)
ROUTE_TABLE = 0x32,  // Routing table exchange (implemented)
```

**HELLO Message** *(Planned - see Section 10 Future Work)*:

The HELLO message type (0x31) is reserved for future neighbor discovery and link quality assessment functionality. The message type is defined in the enum but the HelloMessage struct is not yet implemented.

**Usage**:
- **ROUTE_TABLE messages**: Used for distance-vector routing table exchange (see section 3.3.3)

#### 3.2.3 Routing Table Messages
```cpp
// Routing table exchange messages
ROUTE_TABLE = 0x32,  // Distance-vector routing table exchange
```

**ROUTING_TABLE Format**:
```cpp
struct RoutingTableHeader {
    // Standard message header (6 bytes)
    AddressType destination;         // Target for routing table (2 bytes)
    AddressType source;              // Node sending table (2 bytes)
    MessageType type = ROUTE_TABLE; // Message type 0x32 (1 byte)
    uint8_t payload_size;            // Size of routing entries payload (1 byte)

    // Routing table specific fields (7 bytes)
    AddressType network_manager;     // Network Manager address (2 bytes)
    uint8_t table_version;           // Sequence of the sender, +1 per frame it builds (1 byte)
    uint8_t entry_count;             // Number of full entries in message (1 byte)
    uint8_t source_capabilities;     // Source node capability flags (1 byte)
    uint8_t source_allocated_slots;  // Source node's allocated data slots (1 byte)
    uint8_t source_control_slot_index; // Source's own control slot, 0xFF=unassigned (1 byte)
};

struct RoutingTableEntry {
    AddressType destination;         // Route destination (2 bytes)
    uint8_t hop_count;               // Hops to destination (1 byte)
    uint8_t link_quality;            // Combined route quality metric 0-255 (1 byte)
    uint8_t allocated_data_slots;    // Data slots for this node (1 byte)
    uint8_t capabilities;            // Node capability flags (1 byte)
    uint8_t control_slot_index;      // Assigned control slot, 0xFF=unassigned (1 byte)
    uint8_t reception_quality;       // Sender's raw EWMA reception quality (1 byte)
    AddressType next_hop;            // Sender's next_hop for loop prevention (2 bytes)
    uint8_t sequence;                // table_version the destination last sent (1 byte)
};

struct RoutingRefreshEntry {
    AddressType destination;         // Route destination (2 bytes)
    uint8_t sequence;                // table_version the destination last sent (1 byte)
    uint8_t hop_count;               // Hops to destination (1 byte)
};
```

The payload is the 7 header bytes, `entry_count` full entries of 11 bytes and then refresh entries of
4 bytes up to the end of the payload. There is no count of refresh entries: what is left after the
full entries must be a whole number of them, otherwise the frame is refused.

**Sequence**: `table_version` of a frame is the sequence of its sender. A node stores it with the
route to that neighbour and passes it on in the `sequence` byte of its entries for that
destination, so every node knows how recent the news of a destination is that a path brings.
A receiver uses it in four ways (`DistanceVectorRoutingTable`):

- From the next hop of a route any sequence other than the stored one is news. This covers a
  destination that restarted and counts from 0 again.
- From another neighbour only a sequence ahead of the stored one is news (ahead by 1 to 127,
  the counter wraps at 256).
- An inactive route comes back only on news. An active route can move to another neighbour
  whose sequence is behind the stored one, which is what a longer path brings, when that path
  is better by the usual comparison. The route then holds the sequence of the new path, and the
  move does not refresh it: it is refreshed when the new path brings its next sequence.
- An entry with the stored sequence refreshes the route once more (`kSequenceRepeatsAllowed`).
  After that the route ages until news arrives. Routes that only repeat old news to each other,
  a ring around a node that left, stop being refreshed and time out together.

**Refresh entry**: stands for a full entry whose other fields the receiver already holds. It acts
only on a stored route whose next hop is the sender of the frame, and it is applied as that
route's full entry with the new sequence and hop count. A receiver that holds no such route
ignores it and waits for the full entry. A refresh entry that names the receiver itself keeps
the reception quality the sender last reported for it.

A sender puts a destination in a refresh entry when it has sent the full entry before, the route
has a sequence, and next hop, data slots, capabilities and control slot index are unchanged and
both qualities are within 25 of the values sent (and on the same side of zero). After 3 refresh
entries in a row (`kRefreshEntriesPerFullEntry`) the destination goes as a full entry again, so a
neighbour that missed the full entry gets it within 4 turns of that destination.

**Routing Table Message Benefits**:
- **Versioned Updates**: Table version enables efficient change detection
- **Modular Architecture**: Clean separation from legacy ROUTING_UPDATE format
- **Bidirectional Link Quality**: Separate `link_quality` (route cost) and `reception_quality` (raw EWMA) fields prevent circular feedback in quality estimation
- **Compact Format**: 11 bytes per full entry (max 22 per message) and 4 bytes per refresh entry (max 60)
- **Loop Prevention**: `next_hop` field enables receiver-side split horizon on broadcast updates

**Source control slot index**: `source_control_slot_index` carries the sender's
own NM-assigned control slot index. Receivers store it on the sender's routing
entry. For active direct neighbours this self-report takes precedence over the
`control_slot_index` relayed in other nodes' entries, because the data band
(§5.1) assigns a neighbour's data slots by that index.

**Network filter**: a node in JOINING, NORMAL_OPERATION or NETWORK_MANAGER state
discards a ROUTE_TABLE whose `network_manager` is non-zero and differs from the
manager it follows. The sender belongs to another network, or to the other half
of a split network, and runs on another schedule: it does not become a
neighbour, its control slot index and its routes are not stored, and it does not
count as a node of this network. After a manager change inside one network a
member follows the new manager from the first sync beacon it accepts, and takes
the routing tables of the nodes that already follow it from then on. Nodes
without a network (DISCOVERY, FAULT_RECOVERY, NM_ELECTION) accept every
ROUTE_TABLE.

**Usage in Distance-Vector Protocol**:
1. Each node broadcasts routing table during CONTROL_TX slots
2. Version increments enable delta updates and loop detection
3. Link quality metrics prepare for future advanced routing algorithms
4. Entry count allows variable-length route advertisements

**Capability Propagation**:

Node capabilities (e.g., GATEWAY, custom flags) are propagated through the network using a **next-hop-based trust model**:

```cpp
// Capability update rule:
// Only accept capability updates from the next hop on the optimal path
if (routing_entry.capabilities == 0 && new_capabilities != 0) {
    // Always accept if current capabilities unknown
    update_capabilities();
} else if (next_hop == message_source && new_capabilities != 0) {
    // Trust capabilities only from our next hop to this destination
    update_capabilities();
}
```

**Benefits of Next-Hop Verification**:
- **Loop Prevention**: Stale capability information from non-optimal paths is rejected
- **Automatic Convergence**: When routes change, capability sources automatically update
- **Multi-hop Propagation**: Capabilities propagate through chains via optimal paths
- **No Extra State**: Leverages existing `next_hop` field in routing table
- **Trust Optimal Path**: Only information from best route is considered authoritative

**Example Capability Propagation**:
```
Network: Node1 ← Node2 ← Node3 (chain topology)
Node1 capabilities = GATEWAY (0x01)

1. Node2 receives routing table from Node1:
   - Node1: hop=1, caps=0x01 (direct neighbor)
   - Node2's next hop to Node1: Node1 ✓
   - Accept: Node2 stores caps=0x01

2. Node3 receives routing table from Node2:
   - Node1: hop=2, caps=0x01 (via Node2)
   - Node3's next hop to Node1: Node2 ✓
   - Accept: Node3 stores caps=0x01

3. Stale update: Node2 receives old info from Node3:
   - Node1: caps=0x00 (outdated)
   - Node2's next hop to Node1: Node1 (not Node3!) ✗
   - Reject: Node2 keeps caps=0x01
```

#### 3.2.4 Synchronization Messages
```cpp
// Network synchronization messages
SYNC_BEACON = 0x41,  // Multi-hop synchronization beacon
```

**SYNC_BEACON format**: 24 bytes in all, a 6-byte base header and 18 bytes of sync fields.

| Offset | Size | Field | Notes |
|--------|------|-------|-------|
| 0 | 2 | destination | 0xFFFF |
| 2 | 2 | source | Current transmitter |
| 4 | 1 | type | 0x41 |
| 5 | 1 | payload_size | 18. A beacon with any other value is refused. |
| 6 | 1 | `ver_flags` | Bits 7 to 5: `wire_version`, 2 for this format. Bits 4 to 0: `layout_flags`. |
| 7 | 1 | `config_hash` | Hash of the shared slot configuration. 0 means "not checked". |
| 8 | 2 | network_id | |
| 10 | 2 | total_slots | |
| 12 | 2 | slot_duration_ms | |
| 14 | 2 | network_manager | |
| 16 | 1 | `hops` | Bits 7 to 4: hop_count. Bits 3 to 0: max_hops. Both 0 to 15. |
| 17 | 3 | propagation_delay_ms | 24 bits, little-endian. Patched just before transmission. |
| 20 | 1 | node_count | |
| 21 | 1 | `superframe_counter` | Counter of the manager, one step per beacon, 0 to 233 or 0 to 239. A forwarder copies it. |
| 22 | 1 | `manager_priority` | Election priority of the manager, lower wins (Section 5.9). A forwarder copies it. |
| 23 | 1 | `nm_term` | Term of the manager. 0 means "no term". A forwarder copies it. |

The superframe duration is not transmitted: it is `total_slots * slot_duration_ms`.

**Node Count**: The `node_count` field carries the Network Manager's authoritative count of control slots needed. All nodes use this value to determine `allocated_control_slots` in their slot frame, replacing the previous independent computation `max(routing_table.size(), my_control_slot_index + 1)`. This ensures all nodes agree on the slot frame structure regardless of their routing table view. The NM computes this as `max_assigned_control_slot_index + 1`.

**`superframe_counter`**: the manager adds one for every beacon it sends and returns to 0 after 233 when `max_network_nodes` is at most 27, and after 239 otherwise (Section 5.5.3). Every node of the network therefore holds the same number in the same superframe, whatever the superframe in which it joined. A forwarder picks its place in the sync band from it (Section 5.5.3). The byte carries no security: in authenticated mode the network time of Section 3.4.3 orders the beacons.

**`manager_priority`** and **`nm_term`**: what a node needs to order two managers of one network when it hears both (Section 5.9.1). `manager_priority` is the value the manager used in its election. `nm_term` is 0 in this release, which counts no terms outside authenticated mode.

**`wire_version`**: 0 is never sent. 1 was the 21-byte beacon that ended after `node_count`, used during the development of 3.0.0 and in no release. 2 is this format. 7 is reserved.

**`layout_flags`**: bit 0 is `DATA_BAND_ORDER`, bit 1 is `PROTECTED`, bit 2 is `BEACON_TAG8` and bit 3 is `ENCRYPTED` (Section 3.4.3), bit 4 is reserved. A node refuses a network that sets a bit it does not implement. A node in authenticated mode refuses a beacon without all three of `PROTECTED`, `BEACON_TAG8` and `ENCRYPTED`, and a node with the mode off refuses a beacon with one of them.

`DATA_BAND_ORDER` carries a setting of the manager: it is set when the manager lays its data band out in the `INTERLEAVED` order (Section 5.1). A member lays its data band out in the announced order, whatever its own `data_band_order` says, in the same way as it takes `total_slots` from the beacon. A different order is therefore no reason to refuse a network, and the order is no part of `config_hash`.

- The manager uses its configured order from the moment it creates or resumes a network until it stops. It does not change the order while it runs.
- The order of a network changes when its manager starts again with another configuration, or when another manager takes the network. A member takes the new order from the first beacon it follows and rebuilds its slot table while it handles that beacon, before the data band of that superframe.
- A member that misses that beacon keeps the old order until it follows a beacon again. In those superframes it can transmit in a data slot that now belongs to another node.
- A member keeps the order it follows across a deep sleep and a warm restart (Section 5.8.4).

**`config_hash`**: CRC-8 (polynomial 0x07, initial value 0) over `default_data_slots`, `max_data_slots`, `max_network_nodes`, `discovery_slots_per_hop` and `min_superframe_slots` (2 bytes, little-endian), in that order. A result of 0 is sent as 0xFF. The hash detects a configuration mistake. It gives no protection against a sender that wants to deceive: two different configurations have the same hash with a chance of about 1 in 255.

**Network depth**: `max_hops` is limited to 15. `Validate()` refuses a larger value.

**Depth**: The `max_hops` field of a beacon carries the depth of the network, which sets the sync band (`max_hops + 1` slots) and with it the superframe length. The Network Manager computes it at every superframe start from one counted hop count per node with an active route:

- A node that has no counted hop count yet counts with the hop count of its route at once, and so does a node whose route got shorter.
- A node whose route got longer keeps its counted hop count until the route has been longer for `R` superframe starts in a row, where `R = route_timeout_ms / superframe duration + 1`, at least 4 and at most 32. A route to a node that is out of reach climbs for about one route timeout before it is removed (Section 4.1.2), so this is the time after which a longer route is a node that moved.
- A node whose route expired keeps its counted hop count for `R` superframe starts without counting towards the depth, so the same node coming back is not taken for a new one.
- An entry that holds the manager's own control slot index is the entry of a previous manager and does not count.

The depth is the largest counted hop count. A larger depth is announced at once. A smaller depth is announced after it has been smaller for 8 superframe starts in a row, at the largest value seen in that time. The counted hop counts are kept in RAM and start empty when a node creates or takes over a network.

**Receiver rules**. A node synchronises to a beacon only if all of these hold. Otherwise it changes no state, counts the beacon and reports the network once to the callback set with `SetIncompatibleNetworkCallback()`:

| Check | Reported reason |
|-------|-----------------|
| The type is 0x41 | `kLegacyFormat` for a beacon of type 0x46, the sync beacon of release 2.0.0 |
| `payload_size` is 18 | `kSize` |
| `wire_version` is 2 | `kWireVersion` |
| No unsupported bit in `layout_flags` | `kLayoutFlags` |
| `config_hash` is 0 or equals the node's own hash | `kConfigHash` |

From a beacon of type 0x46 a node reads only `network_id` and `network_manager` for the report, never the timing.

**Receiver validation**: A node also discards a received beacon as a whole, adopting none of its fields, when `slot_duration_ms` is 0, when `network_manager` is 0 or the broadcast address, when `hop_count` exceeds `max_hops`, when `total_slots` exceeds the largest superframe the node can schedule (Section 5.1), or when `total_slots` is non-zero and smaller than `max_hops + 1 + node_count`, the sync band and the control band the beacon itself announces. Every bound comes from the beacon or from a fixed size, none from the `SlotConfig` of the receiver. A discarded beacon is counted.

**Forwarding**: a relay rebuilds the beacon and copies `ver_flags`, `config_hash`, `node_count`, `superframe_counter`, `manager_priority` and `nm_term` unchanged. It never forwards a beacon it refused.

**Release 2.0.0**: a 2.0.0 node has no handler for type 0x41. It logs an unknown message type and changes no state, so it does not see a 3.0.0 network and a 3.0.0 node does not join a 2.0.0 network. A node that hears only refused beacons still creates its own network after the discovery timeout, as it does when it hears nothing. Frames other than the beacon carry no version.

#### 3.2.5 NM Election Messages
```cpp
// Network Manager election messages
NM_CLAIM = 0x47,  // Broadcast during NM election to claim the Network Manager role
```

**NM_CLAIM payload** (4 bytes after BaseHeader):
```cpp
struct NMClaimPayload {
    uint8_t  election_priority;    // lower = higher priority
    uint8_t  network_node_count;   // nodes claimant knows
    uint16_t network_id;           // stable network identifier
};
```

See Section 5.9 for the full election algorithm.

#### 3.2.6 Data Messages
```cpp
// Implemented data messages
DATA = 0x11,            // Regular data message (point-to-point)
DATA_BROADCAST = 0x12,  // Network-wide broadcast (TTL-based flooding)
DATA_RELIABLE = 0x13,   // Acknowledged data message (point-to-point)
DATA_GROUP = 0x14,      // Group multicast (TTL-based flooding, member-gated)
```

`DATA`, `DATA_RELIABLE`, and `ACK` share the DataHeader wire format and the
same next-hop forwarding path. `DATA_BROADCAST` and `DATA_GROUP` share the flood
forwarding path.

**DATA Message Wire Format** (10 bytes header + payload):
```
BaseHeader (6 bytes):
  destination     (2 bytes) - Final destination address
  source          (2 bytes) - Original sender address
  type            (1 byte)  - 0x11
  payload_size    (1 byte)  - Size of extension + user data

DataHeader Extension (4 bytes):
  next_hop        (2 bytes) - Immediate next hop for routing
  ttl             (1 byte)  - Time-to-live (decremented at each hop, default = 2 × max_hops)
  seq_num         (1 byte)  - Per-source sequence number for de-duplication

User payload: up to 245 bytes (255-byte frame - 6 BaseHeader - 4 extension),
less when `max_packet_size` is lower (Section 7.4)
```

**DATA_BROADCAST Message Wire Format** (same structure as DATA):
```
BaseHeader (6 bytes):
  destination     = 0xFFFF (broadcast address)
  source          (2 bytes) - Original sender address
  type            = 0x12
  payload_size    (1 byte)  - Size of extension + user data

Extension (4 bytes):
  next_hop        = 0xFFFF (broadcast, received by all neighbors)
  ttl             (1 byte)  - Time-to-live (default 10)
  seq_num         (1 byte)  - Per-source sequence number for de-duplication

User payload: up to 245 bytes, less when `max_packet_size` is lower
```

**Broadcast Behavior**:
- Each receiving node delivers to the application layer AND re-broadcasts with TTL-1
- De-duplication: 32-entry circular cache keyed on `(source, seq_num)` prevents duplicate delivery. An entry counts for the duplicate lifetime only (see below)
- A single per-node sequence counter numbers every link-layer packet a node originates (DATA, DATA_BROADCAST, DATA_GROUP and each DATA_RELIABLE attempt)
- The counter starts at a random value on a cold start, so a restarted node rarely reuses a number its neighbours still cache. A warm restart continues the stored count
- Messages with TTL ≤ 1 are delivered but not forwarded

**Loop Prevention** (applies to both DATA and DATA_BROADCAST):
- TTL prevents infinite forwarding loops during routing convergence
- Sequence number + de-duplication cache detects messages already seen
- Own messages heard back are silently dropped (source == self check)

**Duplicate Lifetime** (link-level de-duplication of DATA, DATA_BROADCAST and DATA_GROUP):
- `seq_num` has 8 bits and one counter numbers every packet a node originates. A node records only the packets it is a next hop of. A sender can therefore come back to a number while a neighbour still holds the entry of the earlier packet with that number, since the cache evicts an entry only after 32 newer ones.
- Each entry keeps the tick count at which it was recorded. It counts as seen while `now − recorded ≤ L`, with `L = initial_TTL × queue_depth × superframe_duration`. An entry of exactly `L` still counts. An older entry is ignored, and removed when the next packet is recorded.
- Derivation of `L`, the longest time a copy of a packet can still arrive after the first copy: a packet is transmitted at most `initial_TTL` times, because every hop decrements the TTL (`initial_TTL = 2 × max_hops`, or 10 when `max_hops` is 0). Before each transmission it waits in a TX queue that holds at most `queue_depth` packets (`message_queue_size`, default 10), and a node sends at least one queued packet per superframe, so it waits at most `queue_depth` superframes per hop. With the defaults `L` is 10 × 10 = 100 superframes.
- A node computes `L` from its own `max_hops`, queue depth and current superframe duration, at every received frame. The nodes of a network are expected to share the first two. While the superframe duration is unknown, or when the queues have no limit, there is no lifetime and an entry counts until it is evicted. `L` is capped at 2^31 − 1 ms.
- The tick count is 32 bits wide and wraps after about 49.7 days. The age is the difference of two tick counts, so it is right across a wrap. An expired entry is removed at the next record, so it is gone long before the tick count comes round to its time again. A member that deep-sleeps saves the time of each entry and continues its tick count (Section 5.8.4), so the ages go on through the sleep.
- Not covered: (1) a sender that uses 256 numbers in less than `L` (with the defaults, more than 2.56 packets per superframe on average, which needs more than two data slots). The entry is still alive when the number comes back and the packet is dropped, as before. (2) A copy that arrives later than `L`, because a relay sent less than one queued packet per superframe (duty-cycle limit, a message put back in the queue because it did not fit its slot). It is taken for a new packet: delivered again, and forwarded with its remaining TTL.
- The delivery windows of reliable messages have no age (see Reliable Delivery Behavior): a retransmission can come later than any bound that would still expire before the stream wraps.
- Cost: 8 bytes per entry in RAM (256 bytes for the cache, was 128) and 7 bytes per entry in a resume snapshot (was 3).

**DATA_RELIABLE Message Wire Format** (DataHeader + 6-byte reliable prefix):
```
BaseHeader (6 bytes):
  destination     (2 bytes) - Final destination address
  source          (2 bytes) - Original sender address
  type            = 0x13
  payload_size    (1 byte)  - Size of extension + prefix + user data

DataHeader Extension (4 bytes): next_hop, ttl, seq_num (as DATA)
  seq_num is the link-layer sequence of this transmission attempt

Reliable framing prefix (6 bytes):
  msg_seq         (1 byte)  - Message sequence in the sender's stream to this
                              destination, identical in every attempt
  stream_epoch    (1 byte)  - Run of the sender's sequence streams: changes when
                              the sender starts its streams anew (restart)
  send_timestamp  (4 bytes) - Send time of this attempt, echoed in the ACK for RTT

User payload: up to 239 bytes (255-byte frame - 6 BaseHeader - 4 extension -
6 prefix), less when `max_packet_size` is lower
```

The prefix was 5 bytes before 3.0.0 (`msg_seq`, `send_timestamp`). A node with the 5-byte prefix
does not reject a 6-byte one, and the other way round: each reads the other's timestamp and
payload one byte off. All nodes of a network must use the same prefix.

**DATA_GROUP Message Wire Format** (flood with group destination):
```
BaseHeader (6 bytes):
  destination     (2 bytes) - Group address (0x8000-0xFFFE)
  source          (2 bytes) - Original sender address
  type            = 0x14
  payload_size    (1 byte)  - Size of extension + user data

Extension (5 bytes):
  next_hop        = 0xFFFF (flood, received by all neighbors)
  ttl             (1 byte)  - Time-to-live (decremented at each hop)
  flags           (1 byte)  - bit0 = request_acks
  seq_num         (1 byte)  - Per-source sequence number for de-duplication

User payload: up to 244 bytes (255-byte frame - 6 BaseHeader - 5 extension),
less when `max_packet_size` is lower; when request_acks is set,
the payload begins with the same 6-byte reliable prefix as DATA_RELIABLE
(`msg_seq` from the sender's group stream; `seq_num` is new in every attempt).
```

**ACK Message Wire Format** (DataHeader + 6-byte ACK payload):
```
BaseHeader (6 bytes):
  destination     (2 bytes) - Original message's source (routed unicast)
  source          (2 bytes) - Acknowledging node
  type            = 0x21
  payload_size    (1 byte)

DataHeader Extension (4 bytes): next_hop, ttl, seq_num

ACK payload (6 bytes):
  acked_seq       (1 byte)  - msg_seq of the message being acknowledged
  flags           (1 byte)  - bit0 = was_group
  echo_timestamp  (4 bytes) - Timestamp echoed from the acked message, for RTT
```

**Reliable Delivery Behavior** (DATA_RELIABLE):
- The sender tracks the message and retransmits up to `max_retries` times until an ACK arrives.
- **Sequence streams:** `msg_seq` is allocated from a per-destination counter (and one counter shared by all acknowledged group sends), starting at a random value. A message is identified by `(source, msg_seq, destination)`. A new message is refused while an unacknowledged message of the same stream is 32 or more sequences older, so every retransmission stays inside the receiver window.
- Every attempt is a distinct link-layer packet with a new `seq_num`. Relays de-duplicate on `(source, seq_num)`, so they forward every attempt; a relay records a packet as seen only after queuing its forward.
- The final destination auto-generates an ACK (`acked_seq = msg_seq`) on every reception, so a retransmit after a lost ACK is still acknowledged, and delivers to the application once per message.
- **Delivery de-duplication:** the destination keeps, per `(source, stream)`, the highest `msg_seq` seen and a 32-sequence bitmap before it. A sequence ahead of the highest is new; one inside the window is new unless already seen; one 32 or more behind, or a `send_timestamp` that went back by more than the maximum retransmission timeout (sender restart), restarts the stream. A `send_timestamp` more than twice the maximum retransmission timeout ahead of the newest one seen on the stream also restarts it: every attempt of the messages the window remembers was sent before that, so the frame is a new message even when its `msg_seq` is remembered. This is what tells a new message from a retransmission after the sender's 8-bit `msg_seq` came round while the destination heard none of the messages in between (225 to 256 of them). The rule relies on two attempts of one message being at most that far apart, which holds for the default timeouts. A timeout override or group window that spaces attempts further apart can have a late attempt delivered a second time. Up to 32 streams are kept, least recently used replaced. Best-effort DATA stays de-duplicated on `(source, seq_num)`.
- **Stream epoch (sender restart):** a sender that restarts without its streams numbers them anew from random values, so a new message can carry a sequence the destination still remembers. Every reliable message therefore carries the sender's `stream_epoch`, one value for all its streams during one run. The destination stores the epoch with each stream. A message whose epoch differs from the stored one restarts that stream and is delivered, whatever its sequence. The comparison is for equality only, so an epoch that wraps from 255 to 0 is another epoch. A `send_timestamp` that went back by more than the maximum retransmission timeout restarts the stream as well. That older rule is kept because it costs no bytes (the timestamp is needed for the RTT) and it still tells a restart when the new epoch happens to equal the stored one.
- **How the epoch is chosen:** a start with stored state takes a counter, a start without draws a value. After a warm restart (Section 6.5) the epoch is the stored epoch plus one, modulo 256, so two starts in a row never share an epoch. A member that resumes after a deep sleep continues its streams and keeps its epoch. A cold start has nothing stored and takes one byte of the platform random source, combined by XOR with the bytes of the persistent clock, so a cold start repeats the previous epoch about once in 256 times. Then the timestamp rule and the window decide as before.
- **What the epoch does not cover:** (1) a cold start that draws the stored epoch, as above. (2) A destination that kept a stream while the sender restarted a multiple of 256 times sees the old epoch again. (3) A copy of the previous run that arrives after the first message of the new run restarts the stream twice. Each restart forgets what was delivered, so a retransmission can be delivered a second time. A message is never acknowledged and dropped for this reason. (4) The ACK does not carry the epoch: an ACK for a message of the previous run still matches an open message of the new run with the same sequence and destination.
- An attempt that cannot be queued locally does not consume a retry; it is re-tried one superframe later, and the message fails when 9 consecutive attempts could not be queued.
- **Retransmission timeout:** each ACK yields a round-trip sample (`now − echo_timestamp`) for the acknowledging node, including ACKs that arrive after the message was given up on. Samples update a per-destination estimate (RFC 6298: `SRTT ← 7/8·SRTT + 1/8·R`, `RTTVAR ← 3/4·RTTVAR + 1/4·|SRTT − R|`; first sample `SRTT = R`, `RTTVAR = R/2`) stored on the destination's routing entry and cleared when the route's next hop or hop count changes. The timeout is `SRTT + 4·RTTVAR`, or `(2 × hop_count + 1) × superframe` before the first sample, clamped to `[500 ms, max_hops × 4 × superframe]`, and doubles on each retransmission up to that bound. A caller-supplied timeout override is used unchanged for every attempt.
- The sender reports a per-message outcome (delivered with RTT, or failed after exhausting retries).
- ACKs are unicast back to the source over the normal routing table and are not entered into the data de-duplication cache. The source matches a unicast ACK on `(acker, acked_seq)` and a group ACK (`was_group=1`) on the open group window with that sequence.

**Group Delivery Behavior** (DATA_GROUP):
- Flooded like DATA_BROADCAST but carries a group address; every node relays (subject to TTL), and a node delivers to the application only if it is a member of the group.
- A node discards a received DATA_GROUP frame whose destination is outside the group range (`0x8000`–`0xFFFE`): it neither delivers nor relays it.
- With `request_acks`, each member unicasts an ACK (`was_group=1`) back to the source for every copy it receives and delivers the message once (delivery de-duplication on the group stream). A sender numbers its acknowledged messages to all groups from one counter, so a node that has joined at least one group records the `msg_seq` of every acknowledged DATA_GROUP frame it hears from that sender, also for groups it has not joined, and acknowledges and delivers only for its own groups; the source reports each distinct responder and a window-closed outcome with the responder count.
- The source collects ACKs for an ACK window. By default the window is `(R + 2 × D + 1)` superframes, where `R` is `max_retries` and `D` is the current network depth in hops (at least 1): one superframe per re-flood, then a round trip across the network plus one superframe of slot-phase guard. The application may set a fixed window instead.
- With `max_retries = R`, the source re-floods the message R times: one superframe apart with the default window, or spread evenly over a fixed window and at least one superframe apart. Retries do not stop early (the member set is unknown), so a reliable group send costs R+1 floods plus up to (R+1) ACKs per member.
- At most 8 acknowledged messages (unicast and group together) are tracked at once. An acknowledged group send also holds one of 8 ACK windows; it is refused while all windows are open, and its window is released when the window closes or the send fails.
- A network reset (protocol stop) abandons every tracked message and reports it as failed (a group send as window-closed). Sequence streams and receive de-duplication state are kept, so a restarted node neither reuses a sequence its peers still hold nor re-delivers a message.

### 3.3 Message Serialization

All messages use little-endian byte order and are serialized using the following process:

1. **Header Creation**: The 6-byte BaseHeader (destination, source, message type, payload size)
2. **Payload Serialization**: The message-specific fields followed by the application data. The `payload_size` byte of the BaseHeader is the only length field and counts both
3. **Integrity**: The frame carries no checksum of its own. It relies on the CRC of the LoRa physical layer (enabled by default in `RadioConfig`)
4. **Size Validation**: Ensure total size ≤ 255 bytes (LoRa constraint)

### 3.4 Authenticated Mode

Authenticated mode adds an authentication tag to every frame, 8 bytes on a sync beacon and 4 bytes on every other frame, and encrypts every frame. Tag and encryption are made with a 16-byte network key that is installed on every node. The encryption adds no byte to a frame. A node that has a network key runs in the mode. A node without one sends and accepts the frames of the sections above, byte for byte. It makes no tag and checks none. It only reads bit 7 of the type to drop tagged frames, and counts them when an event callback is set. There is no other switch. The code of the mode is part of every build unless the library is compiled with `LORAMESHER_ENABLE_AUTHENTICATED_MODE=0`, which leaves it out to save flash. In such a build the functions that take a network key do not compile.

The mode authenticates every frame and encrypts it. Of a frame on the air only the type byte, the size byte and the tag are readable without the key, and of a sync beacon the byte with the wire version and the layout flags as well (Section 3.4.2.1). Every node that holds the key reads everything. Section 3.4.9 lists what a listener still learns and what the mode does not do.

#### 3.4.1 Key and tag

| Item | Value |
|------|-------|
| Network key `K_net` | 16 bytes, the same on every node of a network |
| Tag key | `K_tag = AES-CMAC(K_net, "LMT1" ‖ 0x00)` |
| Seed key | `K_seed = AES-CMAC(K_net, "LMV1" ‖ 0x00)` |
| Keystream key | `K_enc = AES-CMAC(K_net, "LME1" ‖ 0x00)` |
| Tag | The first 4 bytes of `AES-CMAC(K_tag, context ‖ frame ‖ extra)`. The first 8 bytes for a sync beacon. |
| `frame` | The whole frame before it is encrypted, without the tag: the 6-byte header with the type as sent and the final `payload_size`, then the payload |
| `extra` | Empty, except for the final JOIN_RESPONSE (Section 3.4.6) |

The 13-byte `context` is never sent. Sender and receiver each build it from their own state:

| Offset | Size | Field | Notes |
|--------|------|-------|-------|
| 0 | 1 | domain | 0x01 ordinary frame, 0x02 sync beacon, 0x03 final JOIN_RESPONSE |
| 1 | 2 | network_id | Little-endian, as all fields |
| 3 | 2 | owner | Address of the network manager |
| 5 | 4 | net_time | Network time of the superframe (Section 3.4.3) |
| 9 | 2 | slot | Slot of the superframe in which the frame is sent. 0 for a beacon. |
| 11 | 2 | tx | 0 |

A frame is therefore valid in one slot of one superframe of one network. The same bytes heard in another slot or another superframe fail the check.

#### 3.4.2 Frame format

| Offset | Size | Field | Notes |
|--------|------|-------|-------|
| 0 | 2 | destination | Encrypted |
| 2 | 2 | source | Encrypted |
| 4 | 1 | type | The plain type with bit 7 (tag) and bit 3 (encrypted) set: `DATA` 0x11 is sent as 0x99, `SYNC_BEACON_VERSIONED` 0x41 as 0xC9. Not encrypted. |
| 5 | 1 | payload_size | Counts the plain payload and the bytes of the tag. Not encrypted. |
| 6 | n | payload | Encrypted. The content is unchanged. |
| 6 + n | 4 | tag | 8 bytes on a sync beacon (Section 3.4.3). Not encrypted. |

The largest frame on the air stays `max_packet_size`, so slot durations do not change. The largest application payload is 4 bytes smaller. `GetMaxDataPayloadSize()` reports it.

A node with the mode off refuses every frame whose type has bit 7 set, before any other parsing. A node with the mode on refuses every frame without bit 7, and every frame with bit 7 and without bit 3, with an unknown type or with a length that does not match `payload_size`. Both bits are part of the tagged bytes, so a frame cannot be moved from one layout to the other.

##### 3.4.2.1 Encryption

A sender makes a frame in this order:

1. It sets the two type bits and the final `payload_size` and computes the tag over the frame as it is, nothing encrypted (Section 3.4.1).
2. It computes the seed: `seed = AES-CMAC(K_seed, context ‖ type ‖ payload_size ‖ tag)`, 16 bytes, and sets byte 15 to 0. `context` is the 13 bytes of the tag. For a sync beacon it is the domain byte 0x02 followed by 12 zero bytes.
3. It makes the keystream: block `i` is `AES(K_enc, seed with byte 15 = i)`, from `i = 0`. This is AES-128 in counter mode with the seed as the first counter block. A frame needs at most 16 blocks.
4. It XORs the keystream over the destination and the source (bytes 0 to 3) and then, going on in the keystream, over the bytes from offset 6 up to the tag. In a sync beacon it starts at offset 7.

What stays readable, and why:

| Bytes | Why not encrypted |
|--------|--------|
| type (offset 4) | The receiver needs it before any key operation: it tells a tagged frame from a plain one, gives the length of the tag (8 bytes for a sync beacon, 4 bytes otherwise) and tells the beacon domain 0x02 from the others, and lets a node with the mode off drop the frame. The type does not tell domain 0x03 from domain 0x01: a `JOIN_RESPONSE` is the last hop of a join answer, with domain 0x03, when the frame is 25 bytes long, and an ordinary frame of domain 0x01 when it is 19 bytes long (Section 3.4.6). The length of a tag is fixed by the domain, 8 bytes with domain 0x02 and 4 bytes with the two others, and a tag of another length is not computed or checked. |
| payload_size (offset 5) | The receiver checks it against the length of the frame before any key operation. The LoRa header carries the length of the frame in clear anyway. |
| tag (last 4 or 8 bytes) | It is the input of the seed, so it must be readable before the frame is decrypted. |
| `ver_flags` of a sync beacon (offset 6) | A receiver refuses another wire version and another layout without any key operation, and a later layout can change what follows. |

Everything else is encrypted in every frame type: destination and source, next hop, hop limit and sequence numbers, the payload of the application, routing entries, every field of the join and slot frames, the claim, the acknowledgement, and in a sync beacon the network id, the manager, the slot table, the hop count, the delay and the network time.

A receiver handles a tagged frame in this order: length and type bits, the checks on time, slot and marks that use only the receiver's own state (Section 3.4.4), the cap on checks per slot, then it decrypts the frame, then it checks the tag over the decrypted frame. Only a frame whose tag verified is parsed, filtered by destination, counted in the statistics of the network or written to the log with its addresses. A frame that is not accepted leaves no decrypted byte behind: it is overwritten when its tag fails, and also when its tag verified and the frame is then refused for its content.

A sync beacon is decrypted from its own bytes, because its seed uses no field of the network. A node that knows nothing of the network therefore reads a beacon with the key alone. It then takes the network id, the manager and the network time from the decrypted beacon and checks the tag with them. These three fields are the only decrypted bytes that are read before a tag has verified, and they are used for nothing but the context of that check. A beacon costs a key operation as soon as its length, type and `ver_flags` fit. The `config_hash` is encrypted and is compared after the tag.

**Why the tag is computed first and the keystream from the tag.** The context of a frame names the network, its manager, the superframe and the slot. It does not name the transmitter, whose address is in no frame, and several nodes send in one slot in the subslots of the sync and discovery slots. A keystream made from the context alone would be the same for all of them, and the XOR of two frames encrypted with one keystream is the XOR of their contents. The seed therefore also takes the tag, which depends on every byte of the frame. Two frames get the same keystream only when context, type, size and tag are all the same:

| Case | Keystream |
|--------|--------|
| The same payload sent again in a later slot or superframe | New: the context differs |
| A relay forwards a frame | New: the relay decrypts the frame it accepted and seals it again in its own slot |
| Two nodes send different frames in one slot (subslots) | Different unless the two tags of 4 bytes are equal, a chance of 1 in 4.3 billion per pair of frames with one type and size |
| One node, two frames in one slot | Does not happen: a node seals one frame per slot (Section 3.4.4). If it did, the line above holds. |
| A network time used a second time (erased store, key installed again, Section 3.4.9) | As two frames in one slot: different frames get different keystreams unless their tags are equal |
| The same frame, byte for byte, in the same context | The same bytes on the air. A listener learns that the two are equal and nothing else. |
| JOIN_REQUEST of two joiners in one slot | Different frames (source and challenge differ), so as the line for two nodes |
| Final JOIN_RESPONSE | The challenge is part of the tag, so answers to different requests differ in their keystream as well |
| Two sync beacons | Different unless their tags of 8 bytes are equal: the seed of a beacon holds nothing else. A forwarded beacon differs from the original in its source and its hop count, so its tag is new. |

When two different frames do get one keystream, a listener learns the XOR of the two. No key and no other frame is affected.

The receiver decrypts before it checks the tag. A wrong frame therefore costs the seed and the keystream on top of the tag, and the cap on checks per slot limits that cost as it limits the tag checks. The decrypted bytes of a frame that fails are not used and are overwritten.

A node with the key decodes a frame it captured off the air with the same steps: it needs the frame and, for every frame but a sync beacon, the context (network id, manager address, network time and slot number at the moment the frame was sent). It gets the first three from a sync beacon, which decrypts with the key alone, and the slot number from the time of the frame after that beacon and the slot duration.

#### 3.4.3 Network time and the sync beacon

The network time is one 32-bit number: a 20-bit term in the upper bits and a 12-bit superframe counter in the lower bits. Only the network manager advances it, by one per superframe. A manager that starts (first start, restart, won election) takes a term above every term it has stored or followed, and writes it to flash before it sends anything. When the superframe counter reaches 4095 the manager moves to the next term. A node that would pass the last term (1,048,575) refuses the manager role and raises `kTermSpaceExhausted`.

A node in authenticated mode sends the sync beacon (Section 3.2.4) with the layout flags `PROTECTED` (bit 1, value 0x02), `BEACON_TAG8` (bit 2, value 0x04) and `ENCRYPTED` (bit 3, value 0x08), 4 bytes of network time and a tag of 8 bytes:

| Offset | Size | Field | Notes |
|--------|------|-------|-------|
| 0 | 24 | sync beacon | Type 0xC9, `payload_size` 30, `layout_flags` 0x0E. Encrypted but for type, size and `ver_flags`. |
| 24 | 4 | net_time | Network time of the superframe that this beacon opens. Encrypted. |
| 28 | 8 | tag | Context domain 0x02, slot 0 |

The beacon is 36 bytes on the air. `superframe_counter`, `manager_priority` and `nm_term` are encrypted and covered by the tag like every other field after `ver_flags`. Its tag is longer than the tag of other frames because a beacon is not bound to a slot of the receiver: a forged data frame is good for one slot, and a forged beacon with a far network time would be good on every node until the key changes (Section 3.4.9). The tag covers the `hop_count` and the `propagation_delay_ms` that the transmitter wrote, so each forwarding node makes a new tag. A relay copies `net_time` unchanged and forwards one beacon per network time and manager. It keeps the mark of the manager it follows apart from the mark of one other manager, so a second manager with a higher time does not stop the forwarding for the first.

The three flags are always set in the mode and there is no option for a shorter beacon tag or for a beacon that is not encrypted. A tagged beacon without all three is refused.

A tagged beacon is checked in this order: size, `wire_version`, layout flags, the cap on checks per slot (Section 3.4.4), then it is decrypted and its tag is checked, then the `config_hash`. A beacon that fails one of the first three costs no AES operation. A beacon whose tag verifies and whose `config_hash` is another one is refused and is no failed check.

| Frame, 125 kHz, CR 4/5 | Plain | In the mode | SF7 plain | SF7 in the mode | SF10 plain | SF10 in the mode |
|--------|------|------|------|------|------|------|
| Sync beacon | 24 B | 36 B | 61.7 ms | 77.1 ms | 370.7 ms | 493.6 ms |
| JOIN_REQUEST | 16 B | 20 B | 51.5 ms | 56.6 ms | 329.7 ms | 370.7 ms |
| JOIN_RESPONSE, last hop | 15 B | 25 B | 46.3 ms | 61.7 ms | 329.7 ms | 411.6 ms |

Of 5 subslots, a sync slot sized for the largest packet keeps 3 for the 36-byte beacon at SF7 (4 for the plain beacon), 2 at SF9 (2) and 1 at SF12 (1).

A receiver handles a beacon that verified as follows:

| Beacon | Result |
|--------|--------|
| `net_time` not above the last beacon the node followed | Refused. A beacon of a time the node followed already gives nothing, whoever sends it and whenever. |
| `net_time` more than 1 superframe below the node's own clock | Refused |
| Same manager, `net_time` at most 1 superframe above the node's own clock | Followed if its timing is inside the timing budget (Section 3.4.3.1): the node sets its time and its timing to it. Refused when it is too late. After late beacons of two network times in a row the node joins again with a new challenge. |
| Same manager, `net_time` at most 1 above the node's own count of superframes since the last beacon it followed | Followed in the same way, also when the count crossed the end of a term. A member that missed the first beacon of a new term follows the next one. |
| Same manager, a `net_time` the node has not followed that is behind the node's own count of superframes | A late beacon, by whole superframes (Section 3.4.3.1). The count runs ahead after a missed change to a longer superframe. |
| The beacon the node follows, heard again where it puts the superframe earlier by half a guard time or more | The node moves its schedule to the earlier copy and starts its count of late beacons again (`beacon_earlier`). A copy can only arrive later than the original, so the earlier one is nearer to the true schedule. |
| Same manager, 65,536 or more ahead | The node raises `kTimeJumpNeedsRejoin`, leaves and joins again |
| Another manager or another term of the same network, first beacon | Held: nothing changes, the node waits |
| Same manager and term, from 2 to 65,535 superframes ahead of the node's clock and count | Held like the beacon of another manager, and confirmed in the same way |
| The same candidate again with the same or a lower `net_time` | Held as before: a copy of the first beacon does not stand in for the second |
| The same candidate again with a `net_time` more than one above the held one | Held anew with that time |
| The same candidate again with the `net_time` right after the held one | The node takes the candidate as its manager and joins it with a new challenge (Section 3.4.6). A beacon cannot show where the schedule of another manager or term lies against the node's own, so that schedule is taken only with the timing proof of a join answer. |
| Another `network_id` | Ignored |
| Heard by a node that is in no network | Followed as a candidate. The node sends only its JOIN_REQUEST until the join answer verifies. |

A change of manager therefore takes two beacons per hop and one join exchange per member.

A manager judges the beacon of another manager of its own network (Section 5.9) by the same table before it applies the order of Section 5.9.1:

| Beacon of another manager of the manager's own network | Result |
|--------|--------|
| `net_time` more than 1 superframe below the manager's own time | Nothing. A beacon that was recorded earlier never makes a manager give its network up. |
| `net_time` from 1 superframe below to 1 superframe above the manager's own time | The order of Section 5.9.1 decides which manager yields, as with the mode off |
| `net_time` further ahead, first beacon | Held |
| The next beacon of that manager | The manager yields, whatever the two addresses are: the members follow the later time |
| 65,536 or more ahead | The manager yields at once |

A manager that yields joins the other manager with a new challenge (Section 3.4.6).

A member that heard the beacon of the current superframe handles no further beacon outside the sync slots of its own schedule. That band starts earlier by the lateness bound B of Section 3.4.3.1, so the true beacon reaches a member whose schedule was made late. A beacon of the network time it follows already gives it no timing and does not count as a beacon received, also when the copy travelled fewer hops. A member that missed the beacon of the superframe, and a member that has followed no beacon since it resumed from deep sleep, listen for one in any slot in which their radio receives.

The clock of a node runs on while it sleeps or misses beacons. A node never goes back in time: after 8 superframes of sleep it follows the beacon of the superframe its clock expects, and refuses a beacon that was recorded before or during the sleep.

##### 3.4.3.1 Timing proof, timing budget and replay limit

A beacon with a valid tag and a new network time can still be a recorded copy that arrives late. A copy can only arrive later than the original. A node therefore needs one measurement of its timing that a recorded frame cannot give, and a limit on what beacons may change after that measurement.

**Timing proof.** The measurement is the join exchange (Section 3.4.6). The node notes the tick at which its `JOIN_REQUEST` starts. The sponsor is the node that hears the request on its first hop. It notes at which offset in its own slot the request started. In the final `JOIN_RESPONSE` it reports that offset, the time that passed since then on its own clock, and its distance to the manager. The tag covers the three values and the challenge. The challenge is new, so the values belong to this request and to no earlier one.

From them the node computes where the sponsor's slots lie on its own tick counter:

`sponsor slot start = request tick - rx_offset + floor((age + rx_offset) / slot duration) × slot duration`

The slot number of the answer then gives the start of the sponsor's superframe. The node counts its network time and its slots from that schedule from then on.

- Nothing the node heard between its request and the answer enters the result.
- An answer that is delivered late gives the same result, because the sponsor measured the age and the arrival does not count.
- A request that reaches the sponsor late makes the offset larger. The node then puts its schedule earlier than the sponsor's, never later.
- A node sends each challenge once, so the tick it noted is the tick the sponsor measured.
- An accepted answer whose age is longer than the time the node waited for it is refused and counted in `timing_proof_refused`.

When the proven schedule is less than half a guard time from the node's own, the node keeps its schedule and books the difference as `shift`. Otherwise it moves its superframe to the proven one.

**Timing budget.** After a proof the node keeps two numbers:

- `shift`: the sum of all corrections its schedule took from beacons since the proof (positive: later). An earlier correction lowers it.
- `drift`: the largest honest error of its clock since the proof, kept in microseconds. It holds 40 ppm of the time awake (two crystals of 20 ppm), for time asleep the error of the sleep clock from the deep sleep policy plus 20 ppm, 3 ms for the resolution of the proof, and 40 ppm of the wait between request and answer.

The offset of a beacon is the start of the superframe by the beacon less the start by the node's own clock, counted in whole superframes from the last beacon it followed. A copy of a beacon the node missed is late by whole superframes.

| Beacon of a new network time, same manager and term | Result |
|--------|--------|
| Offset zero or negative | Followed |
| Offset positive and `shift + offset <= guard time + drift` | Followed |
| Offset positive and larger | Refused, counted in `beacon_late` |
| A late beacon of the network time that was counted already | Refused and not counted again. Copies of one beacon, such as the forwards of several neighbours, count once. |
| A late beacon of the next network time, with none followed in between | The node raises `kBeaconsTooLate`, counts `late_beacon_rejoins` and joins again with a new challenge |

The guard time is the timing error that two nodes of a network tolerate between them anyway, so it is what beacons may move a schedule in total.

Late beacons of two network times in a row mean that the manager is there and that its beacons do not fit the budget of this node. That happens after a join request that reached the sponsor late, which put the node early, and with a sleep clock that is worse than the deep sleep policy says. The node does not wait for the end of its budget and starts no election. It joins again, which proves its timing anew. One late beacon between beacons that fit changes nothing. The two need not be heard in different superframes of the node's own clock: a member that missed two beacons in a row and then hears recordings of both counts two late beacons and joins again. A sender of recordings can so turn two lost beacons into one rejoin, at the cost of one recording per lost beacon.

**Latency of the radio.** A node takes the tick of a transmission before the radio sends and the tick of a reception after the radio reported it. The timing proof therefore puts a joining node earlier than its sponsor by the latency of one frame (seal to first symbol, plus last symbol to receive tick), and a beacon puts it later by the same latency. The first beacon after a join looks late by about twice that latency and is followed only while that is within one guard time. For this reason a configuration with a network key and a guard time below 50 ms is refused: 50 ms leaves room for 25 ms of latency per frame, and the shortest guard time without a key, 10 ms, would leave 5 ms. The two latencies are board figures that have not been measured. A build can take them off with `LORAMESHER_TX_START_LATENCY_COMP_MS` and `LORAMESHER_RX_REPORT_LATENCY_COMP_MS` (both 0 by default): the first moves the tick of every sealed frame later, the second moves the tick of every received frame earlier.

**Change of the superframe length.** The manager changes the superframe length only with the beacon that opens a superframe. For the beacon right after one the node followed, the node counts with its own length, and the offset is exact. After missed beacons the lengths in between are not known. The node then counts every missed superframe with the shorter of its own length and the announced one, which is the latest place the beacon can have, and an offset that comes out negative lowers no `shift`. A member that misses beacons around a change of the length can therefore see true beacons as late and join again. After a change to a longer superframe its own count of superframes runs ahead of the manager's. The beacons of its manager are then behind that count, they are late beacons, and the member joins again after two of them.

**Replay limit.** The schedule of a node is never later than

`B = guard time + 2 × drift`

behind the schedule its sponsor had at the proof. A recorded frame is accepted only in the slot of its stamp as the receiver counts slots, so B is how late a recorded frame can be accepted by a node whose sponsor is the manager. With a guard time of 50 ms B is 56 ms right after a proof. It grows with the drift, and the node proves its timing again before twice the drift passes one slot, so B stays below `Bmax = guard time + one slot`: 1,050 ms with a 1 s slot, 300 ms with the 250 ms slots of `BALANCED`.

**Renewal.** Twice the drift reaches one slot after 12,500 slot times at 40 ppm. A member sends a `JOIN_REQUEST` with a new challenge and stays a member: from half of that time on in the superframe that is its turn, when turns are in use, and from three quarters of that time on at once (see "Turns" below). It names as sponsor the node whose beacon it follows. That node is nearer to the manager by the hop count of the beacon, whatever the routing table says. Without such a node it names its next hop towards the manager. The final answer under that challenge is a new timing proof. A member takes it only from a sponsor that is nearer to the manager than itself (the `distance` of the answer is below its own, which is the hop count of the beacon it follows plus one). The member keeps its floor, its control slot, its data slots and its routes. It repeats the request until it is answered, and stays awake for 2 superframes after each request. If twice the drift would pass one slot with no answer, the node raises `kTimingBudgetRenewal`, leaves and joins again.

**Turns.** Members that joined together use up their budgets together, so their requests are spread over superframes. The network time of the beacon that starts a superframe (Section 3.4.3) names its turn.

- Turns are in use for a member when `superframes since its proof × slot time ≥ 128 × drift`: a quarter of the budget then lasts 16 superframes or more. For an awake member that is a superframe of at most 195 slots. A member on a sleep clock with a shorter budget, and a member that lost its count of superframes in a deep sleep, use no turns.
- First request, from half of the budget on: in the superframe with `net_time mod 16 = control slot index mod 16`.
- Repeated request, until three quarters of the budget: in the superframe with `net_time mod R = control slot index mod R`, at least 4 superframes after the request before. `R` is 16 up to 16 nodes and the node count of the beacon rounded up to a multiple of 16 above (32 for 17 to 32 nodes). Every control slot index has one superframe of a round to itself, and that superframe is one of the member's turns for a first request. A repeated request therefore never shares a superframe with the repeated request of another member, nor with the first request of a member whose index differs by anything but a multiple of 16. Up to 16 nodes no two requests sent by turns share a superframe.
- From three quarters of the budget on, and without turns: the first request at once, a repeated one 4 to 7 superframes after the request before. The member draws the number from its address and its count of requests, so two members whose requests met do not meet every time.

A member whose requests are never answered sends at least 13 before its budget ends with a superframe of 39 to 43 slots, at least 6 with 118 slots (`LOW_LATENCY`, 10 nodes) and at least 3 with 195 slots, for up to 255 nodes (test `ThreeRequestsFitEveryBudgetWithTurns`). Without turns the last quarter of the budget holds 2 to 3 requests with 264 to 295 slots and 1 to 2 with 512 slots. Members that reach three quarters in the same superframe with a request still open, or without turns, can send in the same superframe there.

| Network | Slot | Time between renewals | Airtime of one renewal on the last hop |
|--------|------|------|------|
| `BALANCED`, SF7 | 250 ms | 39 minutes (35 superframes of 264 slots) | 0.12 s |
| SF10, 44 slots | 900 ms | 2.3 hours (213 superframes) | 0.78 s |
| `LONG_RANGE`, SF12 | 2,100 ms | 5.5 hours (31 superframes of 295 slots) | 2.8 s |

**Sleeping nodes.** A sleep clock of 3,000 ppm uses the budget up in 165 slot times. `Validate()` refuses a network key on a node that sleeps (deep sleep policy on, or a prepare-sleep callback) when the sleep clock uses the budget up in fewer than 16 of the largest superframes: `500,000 / ((sleep clock ppm + 20) × max_superframe_slots) < 16`. With 512 slots the sleep clock must be within 41 ppm, which a 32 kHz crystal is. The larger of `clock_drift_ppm` and `calibrated_drift_ppm` counts. A sleep clock that is worse than its declared figure puts the true beacon outside the budget, and the node joins again after two such beacons.

A sponsor must be awake in the discovery slots to hear a request. A member that deep-sleeps every superframe is not, so a node whose only neighbours towards the manager deep-sleep can neither join nor renew.

**Listening.** The bound holds whatever the node hears, so a member needs no wider receive window than its sync band. A sleeping node wakes with its usual margin. It follows the first beacon of a new network time that passes the table, and the beacon it followed before the sleep gives it nothing.

**Over several hops.** Each proof is taken against the sponsor, and a member renews only against a node nearer to the manager, so the proofs of a network form a chain that ends at the manager. While the routes stay as they are, a node h hops from the manager is at most `h × (guard time + 2 × drift)` behind it. An earlier true beacon takes lateness back at once. For a network whose routes change between renewals the sum is argued from the chain and is not tested.

#### 3.4.4 What a node sends and accepts

- A node sends one frame per slot. The frame must start and end inside the slot of its stamp. A frame that cannot be sent now stays in the queue.
- In a slot with one sender (a data or control slot) a receiver refuses a frame that starts more than `2 × guard time + 100 ms + B` after its own slot start, with B the lateness bound of Section 3.4.3.1 (`rx_late_start`). The sender starts one guard time into its slot and has 100 ms to get the frame on the air. A sender that gets to the frame later than `guard time + 100 ms` after its slot start sends nothing in that slot, keeps the frame at the head of its queue for its next slot and counts `tx_late_start`. With a guard time of 50 ms the limit is 256 ms after a proof. A slot that is not longer than the limit has no such check. Sync and discovery slots have none, because their senders start in subslots.
- A member sends and accepts ordinary frames only while its time is at most 1 superframe past the last beacon it followed. After two missed beacons it is silent until it hears a beacon again. Election frames (`NM_CLAIM`) use a window of 16 superframes.
- A node accepts a frame only if the frame's slot is not below the last slot it accepted in. A frame that it already accepted in the current slot is recognised by its tag and dropped. Relayed copies of a group message in the same slot are still accepted.
- A node that joined accepts and sends ordinary frames from the second superframe after its join, and election frames from the 17th. `IsReadyToSend()` reports a new member ready from its second sync beacon as a member (Section 6.3.2), which is that superframe.
- The slot must hold the 36-byte sync beacon of the mode. A smaller `max_packet_size` is raised to 36 by the library, which logs it. `LONG_RANGE` goes from 34 to 36 bytes at SF10, from 31 to 36 bytes at SF11 and from 30 to 36 bytes at SF12, and its slot is longer by the airtime of those bytes.
- A node checks at most a fixed number of tags per slot: the number of subslots of the slot plus one in a sync or discovery slot, 2 in any other slot. Further frames are dropped without an AES operation and counted.

#### 3.4.5 Deep sleep

The state of the mode (39 bytes, 8 of them the timing budget) is part of the resume snapshot. A resume snapshot with it uses format version 9. A snapshot of a node with the mode off has version 8. A node reads no snapshot of an earlier version. `Configure` counts the 39 bytes when it checks the state store against the largest snapshot (Section 5.8.4).

A node seals nothing between the capture of its resume snapshot and the first beacon it follows after the resume. Until then it accepts only beacons. After that it accepts only frames above the stamps it stored. The discovery slots at the end of a superframe lie between the resume and the beacon, so a member that deep-sleeps every superframe does not hear a JOIN_REQUEST and does not sponsor a join. A snapshot that belongs to the other mode is discarded with `kSnapshotSecurityMismatch` and the node joins again.

A node that captured a snapshot and then stays awake erases it from the state store and reads the store back. While the store still holds a snapshot the node seals and accepts nothing. It tries the erase again at the start of every superframe.

#### 3.4.6 Joining

The `JOIN_REQUEST` of a node in authenticated mode carries a 4-byte challenge as additional information, so it is 20 bytes on the air. The challenge is a counter: 3 bytes of a boot number that is written to flash before the first join after each boot or resume, and 1 byte that counts requests. It never repeats under one key. The boot number does not start again after 16,777,215: a node that reaches it makes no further challenge, raises `kJoinChallengesExhausted` and cannot join again. A new key alone does not bring it back, because the boot number carries over to the record of the new key. The store has to be erased as well. With a count that starts in the lower half of the range this is more than 8 million starts away.

A node sends each challenge in one frame, once. A request that was not sent in its slot is made again with a new challenge.

A sponsor remembers up to 8 requests it heard on their first hop and that name it as sponsor: the challenge, the tick at which the request started and its offset in the slot. A request that names another sponsor takes no place. It sends a final answer only for a request it holds. Only requests whose tag verified enter this table, and a new request of the same joiner replaces its entry. When the table is full, an entry whose join timeout has passed is replaced first, then the oldest. The size is the same on every node. A manager of a larger network answers at most 8 joiners that wait at the same time, and the others ask again.

A joiner whose round ends without an answer asks another sender first in the next round: for 2 superframes it does not pick the sender it asked, when it hears another one. A failed round does not count towards giving up while a beacon of another network verified during it, because that network has not been asked yet. At most as many rounds as the limit of failed rounds are left out this way, so recorded beacons of a network that is gone do not hold a node for ever. A beacon of another network that verified counts for this also when it came too soon after the last beacon to start anything. A network that got no answer while another network was heard starts no new round for 4 join rounds. Up to 4 networks are paused in this way at the same time, so the rounds that follow go to the networks that were not asked yet.

The final `JOIN_RESPONSE` (the one addressed to the joining node) carries the timing proof of Section 3.4.3.1:

| Offset | Size | Field | Notes |
|--------|------|-------|-------|
| 0 | 15 | join response | Type 0xCB, `payload_size` 19 |
| 15 | 2 | rx_offset_ms | Offset of the start of the request in the sponsor's slot |
| 17 | 3 | age_ms | Time from the start of the request to the start of this answer, on the sponsor's clock |
| 20 | 1 | distance | Hops from the sponsor to the manager, 0 for the manager itself |
| 21 | 4 | tag | Context domain 0x03, the challenge as `extra` |

It is 25 bytes on the air and encrypted like every frame, the timing values included. A join answer on any earlier hop is an ordinary frame of 19 bytes. The length tells the two apart before the frame is decrypted. A frame of one length whose decrypted fields belong to the other is refused after the tag check. A sponsor drops the answer when the age does not fit its 3 bytes (4.6 hours). The discovery subslots are sized for the 25-byte answer.

A node decrypts a final answer only while it has a challenge open, and accepts it only with that challenge. The destination of the answer is encrypted, so a node that waits for an answer also decrypts the final answers to other nodes that it hears. Such an answer does not verify with its challenge. Nothing tells it from a forged or recorded answer, so all of them are ignored and counted in `join_other_answers`, and none counts as a failed check. An answer to the request just before the pending one is a true frame that came late: it is ignored and counted in `join_stale`. This also holds while a newer challenge is made and its request is not yet sent. A final answer that does not verify is therefore checked against two challenges, which costs the keystream and two CMAC operations and counts as one check. An answer that verifies and is addressed to another node, which takes two nodes with the same challenge, is refused. An answer that verifies and is taken uses its challenge up. An accepting answer that verifies and whose timing values are then refused (an age longer than the wait, a renewal sponsor that is not nearer) is counted in `timing_proof_refused` and leaves the challenge open, so another sponsor can still answer it with a proof that holds. Only a holder of the key can make such an answer. The node hands the answer to the protocol as the plain 15-byte frame.

#### 3.4.7 Mixed networks

A node with a network key and a node without one ignore each other. Neither joins the other's network, and neither accepts a frame of the other. A node in authenticated mode that hears only a plain network creates its own network next to it after the discovery timeout.

Each side reports the other once: `kPlainNetworkOnChannel` after plain frames in 3 superframes in a row, `kProtectedNetworkOnChannel` on a node with the mode off (only if a callback is set). Two networks with different keys count each other's frames as failed checks.

Firmware that tags frames and does not encrypt them (bit 3 of the type clear) and firmware that encrypts do not work together, also with the same key. Each refuses every frame of the other by its type byte, before any key operation, and counts it in `rx_malformed`. Neither sees the beacons of the other, so the two form two networks on one channel. All nodes of a network must run the same of the two.

#### 3.4.8 Counters and events

`GetSecurityStats()` returns counters of sealed, accepted, failed, refused and dropped frames. For a first run on hardware the ones to watch are `late_beacon_rejoins`, `timing_renewals_asked`, `timing_renewals`, `timing_proof_refused`, `timing_rejoins`, `rx_auth_failed`, `rx_check_cap`, `rx_late_start`, `tx_late_start`, `join_no_challenge`, `join_other_answers`, `deferred_writes`, `timing_drift_us` (the drift part of the budget now) and `seal_task_stack_free` (the lowest free stack of the protocol task, in the unit of the platform). Failed tag checks are also counted in flash per key. The node raises `kAuthFailuresNotice` at 1,024, `kAuthFailuresWarning` at 65,536 and `kKeyChangeRecommended` at 1,048,576. No count makes the node stop accepting frames. `kTermsConsumedFast` is raised when 16 or more terms are used within 24 hours. A manager counts the terms it starts and a member the terms of the beacons it follows. A node without a network counts none.

A stored record that cannot be decoded (wrong size, magic, version or CRC) stops the node: the configuration fails with `kSecurityRecordCorrupt` and nothing is written. When the application sets `setSecurityRecordRecovery(true)`, the node writes a record with the last term (1,048,575) as its reserved term, a boot number from the random source of the platform (24 bits) and no failed checks, and raises `kSecurityRecordReplaced` when it starts. Such a node joins and works as a member. It refuses the manager role with `kTermSpaceExhausted`, because the terms it used before are not known: it sends no `NM_CLAIM`, starts no election and creates no network, and joins the network of another node. A resume snapshot is not applied in that start. A store that cannot be read at all fails the configuration in both cases and is never written.

**Writes.** The record is written outside the slots in which the node sends or listens for its network, where that is possible. A member writes the boot number of its next challenge in a sleep slot before the renewal needs it. A manager writes its next term in a sleep slot of the last 16 superframes of the term. The count of failed checks is written in a sleep slot after each 1,024, and stays in RAM until a sleep slot comes. A write still happens where it is needed in three cases: the first join after a boot or a resume, the term of a node that creates a network or wins an election, and a renewal or term change before which the node had no sleep slot. A flash write can take tens of milliseconds and the node may miss a frame in that slot. A layout without sleep slots never writes the count of failed checks, so that count starts again at the stored value after a restart.

**Empty store.** A node whose store holds no record takes it for a first start. Its boot number starts at a random 23-bit value, and a network it creates starts at a random term in the lower half of the term range. An erased store with the same key (NVS erase, full flash erase, a replaced board) therefore starts at other places than the first life of the node did, and a recording of that first life verifies only with a chance of 1 in 8 million per join. The terms the node used before are lost with the record: with a chance of about its old term divided by 524,288 the new term is lower, and beacons recorded in the old terms are then ahead in time (Section 3.4.9). A node with an erased store that joins a network and wins an election takes the next term of that network. The clean way after an erase is a new key on all nodes.

A node that finds a resume snapshot at boot and cannot erase it does not resume from it. It starts cold, joins with a new challenge and does not deep-sleep until the erase works.

#### 3.4.9 Limits

- The encryption is for the network as a whole. Every node that holds the key reads every frame, and so does anyone who extracts the key from one device. A relay decrypts what it forwards. An application that needs its data hidden from other nodes of its network must encrypt its payload itself.
- A listener without the key still learns: the type of every frame (beacon, data, routing, join, claim, acknowledgement), its length, its tag, when it was sent and how strong, and from the timing the slot pattern, the superframe length, roughly how many nodes send and which transmissions follow one another. It reads the wire version and the layout flags of every sync beacon, the data band order among them. It cannot read addresses or the network id, so it tells two networks apart only by their timing. It sees when the same frame is sent twice in the same slot of the same superframe.
- Types and lengths add up to more. The length of a `ROUTE_TABLE` frame gives the number of routes of its sender. A join is visible by its types, and its answer is 19 bytes on each relay hop and 25 bytes on the last hop, so a listener counts the hops and sees the moment a node is taken in or renews its timing. An `NM_CLAIM` on the air says that the manager was lost. The four data types and `ACK` show which traffic is unicast, broadcast, reliable or group traffic. A transmitter is named by its place in the superframe, since its data slot and its control slot are the same in every superframe. A frame of an unusual length can be followed from slot to slot, which shows its route. An application that needs to hide the size of its data pads its payload.
- Two different frames get the same keystream when they are sent in the same slot of the same superframe with the same type and length and their 4-byte tags are equal (1 in 4.3 billion per such pair). A context holds few frames, one per node and slot, which keeps the number of pairs small. A listener then learns the XOR of the two frames. It sees that it happened, since type, length and tag are readable.
- The seed of a sync beacon holds no field of the network, because a node must decrypt a beacon before it knows the network. So all sync beacons sent under one key, in all networks that use the key and for as long as it is used, share one seed context, and two of them get the same keystream when their 8-byte tags are equal. For n beacons the chance of one such pair is about n² / 2^65: about 1.5 in 100,000 for the 23 million beacons that a network of 50 nodes sends in a year with 250 ms slots and a superframe of 272 slots, and even odds at about 5.1 billion beacons, which 200 such networks under one key send in about a year. A key is therefore used for one network and not for a whole product.
- A recorded or forged final join answer is not told from the answer to another node. It is counted in `join_other_answers` and does not raise `rx_auth_failed`, so it is outside the counts of failed checks and their events. It does use one check of its slot. A node that has counted 64 of them under one open challenge raises `kJoinAnswersNotVerified` once for that challenge. The count is kept in RAM.
- A network of the same key with another shared configuration is recognised only after its beacon was decrypted and checked.
- Every node that holds the key can forge any frame of any other node, including beacons and election claims. One key protects the whole network. Whoever extracts it from one device has it for all.
- One device cannot be removed. To exclude a device, a new key must be installed on all the others. There is no key change over the air.
- The tag has 4 bytes on every frame but the sync beacon. One forged frame is accepted with a chance of 1 in 4.3 billion per attempt, and a forged frame is good for one slot. A receiver checks at most 2 tags per data or control slot, so an attacker who sends all day gets 691,200 tries per day on one receiver with 250 ms slots: a chance of 1.6 in 10,000 per day and about 5.7 % per year. With 500 ms slots it is 0.8 in 10,000 per day and 2.9 % per year, with 1 s slots 0.4 in 10,000 and 1.5 %. Such an attack fills the channel and shows in `rx_auth_failed`. A node only counts the failed checks that it hears itself.
- The tag of a sync beacon has 8 bytes, because a forged beacon is not bound to a slot. One forged beacon is accepted with a chance of 1 in 18 billion billion per attempt. At the same 691,200 tries per day that is 4 in 100,000 billion per day and about 1 in 73 billion per year.
- One beacon with a valid tag, the network id of the network and a network time far ahead empties the network: members that hear it leave to join again, the manager yields, and with a time near the end of the term range nodes report that no term is left. The beacon can be sent again for as long as the key is in use. Sources of such a beacon are a node that holds the key, a recording from another network with the same key whose 16-bit id happens to match, and a recording of the node's own earlier terms after its store was erased (Section 3.4.8). Only a key change ends it.
- Recorded beacons of networks that are gone can delay a node that looks for a network. Each recorded network id costs the node one join round. With recordings of more than 4 network ids under the same key, sent in turn just before each beacon of the live network, the list of paused networks overflows and the live network may not be asked. A node that may become manager then creates its own network after 3 counted rounds, and the two networks stay apart until a restart.
- The mode has run in host tests, where a frame has no latency between the task and the radio, and on one testbed of 16 SX1276 boards at SF10 with a guard time of 50 ms. The latency of other radios and settings is not measured (Section 3.4.3.1). Until it is, a guard time at the default of 50 ms or above is required, and a board whose latency per frame is above half the guard time makes its nodes join again after each join.
- A frame that is received at the very end of a slot and handled after the change into a data or control receive slot is judged by the start limit of the new slot and can be refused although it was in time. Beacons and final join answers have no start limit.
- Jamming and traffic analysis (when a transmitter sends and how much) are outside the protection.
- A relay that repeats a frame inside its own slot is not prevented. In a data or control slot the repeat must start within the limit of Section 3.4.4 (256 ms after a proof with a 50 ms guard time). A receiver that cannot hear the sender then takes the frame as heard directly, which can give it a neighbour and routes that do not exist. A late copy of a beacon that a node followed and forwarded has gone out before an earlier copy corrects the node.
- A node that holds the key and misbehaves is not detected. As a sponsor it can report any timing in a join answer.
- A recorded frame can be accepted up to `B = guard time + 2 × drift` late (Section 3.4.3.1): one guard time and a few milliseconds after a timing proof, and less than one guard time and one slot at any time. Whoever keeps the true beacons away from a node can feed it recorded ones a little later each time inside that limit. Each frame is still accepted only once.
- Over several hops the limits add up along the chain of sponsors. The sum is tested for one hop and argued for more.
- The age of a timing proof is measured on the sponsor's clock. A sponsor that light-sleeps between the request and its answer adds the error of its sleep clock over that time.
- After a change of manager every member joins again, in the discovery slots.
- A node that powers up waits two superframes after joining before it exchanges data.
- The key lives in the flash of the device. Protecting the flash is the job of the platform.
- A key must not be installed a second time. The record of a node keeps the terms of one key only, so under an earlier key the node starts at a random term and a random boot number again, and frames recorded under that key can carry valid times again. The same holds after the store was erased.
- A renewal is answered only by a node that is nearer to the manager. A member whose neighbours are all at its own distance or further gets no renewal and joins again at the end of its budget.
- A node that sleeps on a clock worse than the condition of Section 3.4.3.1 cannot use the mode. A node behind neighbours that deep-sleep cannot join or renew.

**Length checks of a parser.** A frame is refused when it is shorter than the BaseHeader, when `payload_size` announces more bytes than follow the header, and when `payload_size` is smaller than the fixed fields of its message type. The typed parsers that take a byte vector also refuse a vector longer than 261 bytes (the 6-byte BaseHeader and a 255-byte payload). Bytes after the announced payload are not part of the frame and are ignored. A message is built or parsed only when its payload fits in 255 bytes, so converting it to a `BaseMessage` or serializing it always stays within the frame.

---

## 4. Routing Algorithm

### 4.0 Routing Update Propagation Sequence

The following diagram shows how routing updates propagate through the network:

```mermaid
sequenceDiagram
    participant A as Node A
    participant B as Node B  
    participant C as Node C
    participant D as Node D
    
    Note over A,D: Initial network topology: A-B-C-D (linear)
    Note over A,D: Node E joins network at position B-E-C
    
    B->>B: Detect new neighbor E
    B->>*: Broadcast ROUTING_UPDATE (new route to E)
    
    Note over A,D: Routing update propagation
    A->>A: Process update from B
    A->>A: Update routing table: E via B (2 hops)
    A->>*: Broadcast updated routing table
    
    C->>C: Process update from B
    C->>C: Update routing table: E via B (2 hops)
    C->>*: Broadcast updated routing table
    
    D->>D: Process update from C
    D->>D: Update routing table: E via C (3 hops)
    D->>*: Broadcast updated routing table
    
    Note over A,D: Network converged with optimal routes to E
```

### 4.0.1 Data Message Multi-Hop Forwarding

This diagram illustrates how data messages are forwarded through multiple hops:

```mermaid
sequenceDiagram
    participant App as Application
    participant A as Node A
    participant B as Node B
    participant C as Node C
    participant D as Node D (Target)
    
    App->>A: Send data to Node D
    A->>A: Lookup route to D (via B, 3 hops)
    A->>A: Create DATA_UNICAST message
    A->>A: Set TTL=4, sequence number
    
    Note over A,B: Hop 1: A → B
    A->>B: DATA_UNICAST (src=A, dst=D, ttl=4)
    B->>B: Check destination (not for me)
    B->>B: Lookup next hop to D (via C)
    B->>B: Decrement TTL to 3
    
    Note over B,C: Hop 2: B → C  
    B->>C: DATA_UNICAST (src=A, dst=D, ttl=3)
    C->>C: Check destination (not for me)
    C->>C: Lookup next hop to D (direct)
    C->>C: Decrement TTL to 2
    
    Note over C,D: Hop 3: C → D
    C->>D: DATA_UNICAST (src=A, dst=D, ttl=2)
    D->>D: Check destination (for me!)
    D->>D: Forward to application layer
    
    Note over A,D: Optional: Acknowledgment path
    D->>C: ACK message (if requested)
    C->>B: Forward ACK
    B->>A: Forward ACK
    A->>App: Data delivered confirmation
```

**No route at the source**: a node originates a DATA or DATA_RELIABLE frame only when its routing
table gives a next hop for the destination. Without one, `SendData` returns `kNoRoute`, a reliable
send is refused, and no frame is transmitted. A reliable message whose route disappears while it is
pending is not retransmitted until a route is back. Each held-back attempt counts as an attempt that
could not be queued, and the message ends as `Failed` when the limit for those is reached. A relay
without a route drops the frame, as before. ACK frames still fall back to the destination as next
hop, since the node they answer was just heard.

### 4.1 Distance-Vector Algorithm

LoRaMesher implements a modified Bellman-Ford distance-vector routing algorithm optimized for wireless mesh networks.

#### 4.1.1 Routing Table Structure

The implementation uses a two-layer structure for routing information:

**RoutingTableEntry** (for serialization/transmission):
```cpp
// From types/messages/loramesher/routing_table_entry.hpp
struct RoutingTableEntry {
    AddressType destination = 0;      // Destination address (uint16_t)
    uint8_t hop_count = 0;            // Hop count to destination
    uint8_t link_quality = 0;         // Combined route quality metric (0-255)
    uint8_t allocated_data_slots = 0; // Data slots allocated to node
    uint8_t capabilities = 0;         // Node capabilities bitmap
    uint8_t control_slot_index = 0xFF;// Assigned control slot (0xFF = unassigned)
    uint8_t reception_quality = 0;    // Sender's raw EWMA reception quality (0-255)
};
```

**NetworkNodeRoute** (internal routing table):
```cpp
// From types/protocols/lora_mesh/network_node_route.hpp
class NetworkNodeRoute {
    RoutingTableEntry routing_entry;  // Route metrics
    AddressType next_hop = 0;         // Next hop address
    uint32_t last_updated = 0;        // Timestamp of last update
    bool is_active = true;            // Route validity flag
    bool is_network_manager = false;  // Network manager flag
};
```

#### 4.1.2 Route Calculation

```mermaid
flowchart TB
    A[Receive Routing Update] --> B{Valid Update?}
    B -->|No| C[Discard]
    B -->|Yes| D[Extract Routes]
    D --> E{For Each Route}
    E --> F[Calculate New Metric]
    F --> G{Better than Current?}
    G -->|No| E
    G -->|Yes| H[Update Route Entry]
    H --> I[Set Update Flag]
    I --> E
    E --> J{More Routes?}
    J -->|Yes| E
    J -->|No| K{Updates Made?}
    K -->|Yes| L[Broadcast Update]
    K -->|No| M[Complete]
    L --> M
```

#### 4.1.3 Metric Calculation

**Primary Metric - Hop Count**:
```cpp
uint8_t newHops = receivedHops + 1;
if (newHops > max_hops) {  // configured max_hops (1-15)
    // Route invalid due to hop limit
    return INVALID_ROUTE;
}
```

**Secondary Metric - Link Quality**:

Direct neighbor quality is calculated from the bottleneck direction of the bidirectional link:

```cpp
uint8_t local_quality = window.IsReady() ? window.GetPDR() : ewma_quality;

if (remote_link_quality > 0) {
    // Bidirectional: weighted bottleneck (70% min + 30% average)
    uint16_t bottleneck = std::min(local_quality, remote_link_quality);
    uint16_t average = (local_quality + remote_link_quality) / 2;
    return (bottleneck * 7 + average * 3) / 10;
}

if (IsUnidirectional()) {
    // Confirmed unidirectional (Section 4.3): link cannot carry data
    return 1;  // Minimum quality (cost=65535)
}

return local_quality;  // Not enough data yet
```

`remote_link_quality` (the peer's reported reception of us) is updated in `UpdateRemoteQuality` with an asymmetric EWMA: it **rises slowly** (α≈0.20) and **falls quickly** (α≈0.75). The peer's value is its sliding-window PDR, which moves in ~16-unit quanta and is sampled sparsely as rotating routing-table slices, so a single optimistic slice would otherwise spike the bidirectional cost across a route-selection boundary and flap the route on a marginal asymmetric link. Slow rise suppresses those spikes; fast fall keeps genuine degradation responsive so a worsening link still reroutes promptly. The absent-slice handling (holding the value until a full rotation cycle confirms unidirectionality) is unchanged.

When `localLinkQuality == 0` (peer doesn't list us), the unidirectional link detection mechanism in Section 4.3 applies. After confirmation (the peer omits us after it could have heard enough of our broadcasts), quality is set to **1** (minimum) — a link that cannot carry unicast data has maximum ETX cost (65535). This causes the ETX cost comparison in the direct neighbor section to yield to indirect routes found by the entries loop, allowing the network to route around the broken link.

**Route Comparison** (Weighted Cost Metric):

The route selection uses an ETX-inspired cost metric based on Expected Transmission Count (RFC 6551):

```cpp
// cost = hop_count × 65536 / max(quality, 1)
// Lower cost = better route
uint16_t CalculateRouteCost(uint8_t hop_count, uint8_t link_quality) {
    if (link_quality == 0) return 65535;
    return std::min(hop_count * 65536u / link_quality, 65535u);
}

bool IsBetterRouteThan(const NetworkNodeRoute& other) const {
    if (is_active && !other.is_active) return true;
    if (!is_active && other.is_active) return false;

    uint16_t this_cost = CalculateRouteCost(routing_entry.hop_count,
                                            routing_entry.link_quality);
    uint16_t other_cost = CalculateRouteCost(other.routing_entry.hop_count,
                                             other.routing_entry.link_quality);

    if (this_cost != other_cost) return this_cost < other_cost;
    return routing_entry.hop_count < other.routing_entry.hop_count;  // Tiebreaker
}
```

**ETX Cost Formula Rationale**:
- Based on Expected Transmission Count (RFC 6551/6719), the industry standard for mesh routing
- Each hop adds at least 256 to the cost (for a perfect link with quality 255), naturally penalizing longer paths without a tunable weight
- quality (0-255) maps to delivery ratio: `ETX_per_hop ≈ 255 / quality`
- A 2-hop route only beats a 1-hop route if the 1-hop link quality is below ~128 (50% loss). For confirmed unidirectional links (quality = 0), any indirect route is preferred
- Example rankings (lower cost wins):
  | Route | Hops | Quality | Cost |
  |-------|------|---------|------|
  | A     | 1    | 255     | 257  |
  | B     | 1    | 200     | 327  |
  | C     | 2    | 255     | 514  |
  | D     | 2    | 200     | 655  |
  | E (unidir) | 1 | 1 | 65535 |

### 4.2 Loop Prevention

**Receiver-Side Split Horizon**:

Since routing tables are broadcast (not per-neighbor unicast), traditional sender-side split horizon cannot filter per-receiver. Instead, each `RoutingTableEntry` carries the sender's `next_hop` for that destination. The receiver checks:

```cpp
// In ProcessRoutingTableMessage entries loop:
if (entry.next_hop == node_address_) {
    continue;  // Sender routes through us — accepting creates a loop
}
```

This prevents the classic distance-vector loop: if node B routes to destination D through node A, B's entry for D carries `next_hop=A`. When A receives this entry, it skips it because `entry.next_hop == A`.

The sender also excludes self-entries when broadcasting:
```cpp
routing_table_->GetRoutingEntries(node_address_);  // Excludes own address
```

**Feasible Routes**:

Split horizon detects only a ring of two nodes. Rings of three or more are excluded by a rule on hop counts. For every destination a node keeps the smallest hop count it has held, `F`. An entry of a routing table message, received from an active direct neighbour `N` and giving `h` hops through `N`, is **feasible** when one of these holds:

- `h <= F`, or the node holds no `F` for the destination. `N` is then closer to the destination than this node has been.
- The entry has `hop_count = 1` and `next_hop = destination`: `N` reaches the destination directly, by its own reception.
- `N` is the next hop of the node's active route and `h` is not above the stored hop count.
- `h > F`, and the node has had no active route to the destination for the hold time. The hold time is 1.5 times the route timeout (Section 4.3), counted from the first periodic cleanup that finds no active route. It is the same for any `h`.

Only a feasible entry replaces a stored route or re-activates an inactive one. Among feasible entries the route cost decides as before. An entry that is not feasible changes nothing and does not refresh the route. `F` goes down with every shorter route the node takes, and is set to `h` when a longer path is taken after the hold. It is forgotten when the node has had no active route for the hold time. Up to 128 values are kept. A node without a route that refuses an offered one logs `No route to 0x....: N hops offered by 0x...., N held, waited N of N s`, at most once a minute.

Why this excludes a ring: say that node `X` points at node `N` when `N` is the next hop of the active route of `X`. `X` takes `N` only with `h <= F(X)`, and `N` holds the destination at `h - 1` hops or fewer, so `F(N) < F(X)` wherever one node points at another. The exception is a neighbour that reaches the destination directly, which points at the destination itself. `F` only goes down while a node has a route, so the relation holds as long as the pointing lasts, and next hops along which a number gets strictly smaller cannot come back to where they started. The one moment `F(X)` goes up is after the hold. A route that points at `X` is kept fresh only by what `X` advertises, a path that is not longer than the stored one. `X` advertises nothing while it has no route. So one route timeout after its last advertisement no node points at `X`, and `X` may start again from any path: the relation then has to hold only towards its new next hop, and it does. Routes that other nodes derived further down from the old route of `X` may still exist. They do not matter, because each of those nodes also takes a next hop only under this rule.

Consequences:

- A longer path advertised by the route's own next hop, or one that would exceed `max_hops`, does not refresh the route. The route expires after `route_timeout_ms` and is not replaced by the longer path until the hold has passed.
- A node that lost its direct link to a destination does not route to it through neighbours that learned the destination from it. In a group of nodes around one node that alone hears a far node, the route to the far node is direct or absent.
- A node takes a path of the same length or shorter at once, and a longer path after its route has been gone for 1.5 route timeouts. With sliced routing messages the route timeout is at least three rotations of the routing table (Section 4.3), so on a network of 16 nodes with 3 entries per message and a superframe of 39 s the route timeout is 580 s and the hold 870 s.
- Hop counts never climb step by step towards `max_hops` after a node has left.

**Change of Network Manager**: a node takes routing table messages only from nodes that follow the same Network Manager. When the manager a node follows changes, after an election or when the node hears another manager of its network, the manager it followed before is no next hop any more. Every multi-hop route whose next hop is that manager becomes inactive at once, and its `F` is forgotten, so the node takes another path to these destinations without the hold, after the re-activation hysteresis (Section 4.3). The direct route to the old manager and all other routes stay as they are. Other nodes may still hold routes they learned from the routes that ended here. For the destinations concerned a ring is therefore possible until these expire, at most `max_hops` route timeouts after the change.

The rule covers routes learned from routing table messages. A route a node installs while it relays a join (Section 6.4) and the route to the Network Manager taken from a sync beacon are stored without this check and lower `F` like any other route. All nodes must use the same route timeout for the hold to be long enough.

**Capability Update Loop Prevention**:

In addition to route loop prevention, capability updates are protected against stale information loops:

```cpp
// Prevent capability update loops by only trusting next hop
bool should_update_capabilities = false;

if (current_capabilities == 0 && new_capabilities != 0) {
    // Always accept if current is unknown
    should_update_capabilities = true;
} else if (next_hop == message_source &&
           new_capabilities != 0 &&
           new_capabilities != current_capabilities) {
    // Only trust our next hop on the optimal path
    should_update_capabilities = true;
}
```

**Why This Prevents Loops**:
1. **Path-Based Trust**: Only the next hop on the best path can update capabilities
2. **Stale Rejection**: Old information from non-optimal paths is automatically rejected
3. **Unknown Bootstrap**: Nodes initially unknown (0x00) can be learned from any path
4. **Route Coupling**: Capability source automatically updates when routing changes

**Example Loop Prevention**:
```
Topology: Node1 ← → Node2 (bidirectional)
         Node1 ← → Node3

1. Node1 sets capabilities = 0x01
2. Node2 learns from Node1: caps=0x01, next_hop=Node1 ✓
3. Node3 learns from Node1: caps=0x01, next_hop=Node1 ✓
4. Node2 sends stale info to Node3: Node1 caps=0x00
   - Node3's next_hop to Node1: Node1 (not Node2!)
   - Reject: Node3 keeps caps=0x01 ✓
5. No loop formed: stale information cannot propagate
```

**Sticky Capabilities Across Re-learn**: The routing table keeps a small fixed-capacity memory of the last-known non-zero capabilities for the closest capability-bearing nodes, independent of their route entries (no runtime allocation; when full, the farthest remembered node is evicted in favour of a closer one). When a node is aged out (see §4.3) and later re-learned from a relay whose rotating slice has not yet refreshed the capability bit (entry advertises `capabilities = 0`), the re-added route restores its remembered capabilities instead of reverting to unknown. A fresh non-zero advertisement always overrides the remembered value (last-non-zero wins; bits are not OR-latched), so a node can still legitimately drop a capability via the authoritative next-hop path.

**Route Poisoning**:

### 4.3 Route Aging

Routes are aged out using a dual-timeout mechanism (Actual Implementation):

```cpp
// From protocols/lora_mesh/routing/distance_vector_routing_table.cpp
size_t RemoveInactiveNodes(uint32_t current_time,
                           uint32_t route_timeout_ms,
                           uint32_t node_timeout_ms) {
    // Phase 1: Mark routes as inactive if they've timed out
    for (auto& node : nodes_) {
        if (node.IsExpired(current_time, route_timeout_ms) && node.is_active) {
            node.is_active = false;
            NotifyRouteUpdate(false, node.routing_entry.destination, 0, 0);
            // A direct neighbor that timed out: mark the active multi-hop
            // routes whose next hop it is inactive as well
        }
    }

    // Phase 2: Remove nodes that have been inactive for too long
    auto new_end = std::remove_if(
        nodes_.begin(), nodes_.end(),
        [current_time, node_timeout_ms](const NetworkNodeRoute& node) {
            return node.IsExpired(current_time, node_timeout_ms);
        });
    nodes_.erase(new_end, nodes_.end());
}
```

**Configuration Parameters**:
- `route_timeout_ms`: `LoRaMeshProtocolConfig::setRouteTimeout()`, default 180,000 ms (3 minutes) — marks routes inactive
- `node_timeout_ms`: `route_timeout_ms` + 120,000 ms — removes nodes entirely after extended inactivity

**Route Freshness**: A route's `last_seen` is refreshed only through its own next hop: by a routing table received directly from the node for a direct neighbor, and by an advertisement of the destination from the route's next hop, with a path no longer than the stored one, for a multi-hop route (Section 4.2). A mention of the destination by any other neighbor does not refresh the route, whether it is active or inactive, since that neighbor may hold the same route through the same next hop. When a next hop stops advertising a destination, every route through it is marked inactive after `route_timeout_ms` and removed after `node_timeout_ms`.

**Timeout Cascade**: When phase 1 marks a direct neighbor (hop count 1) inactive, every active multi-hop route whose next hop is that neighbor is marked inactive in the same pass, whatever its own `last_seen`. Such a route can be fresher than the entry of its next hop, for example the route to the network manager, which a sync beacon forwarded by that next hop refreshes.

**Rotation-Aware Timeout Scaling**: `NetworkService` scales the timeouts passed to `RemoveInactiveNodes()` so the aging window spans at least three full rotations (one superframe each without broadcast slicing, see §4.6): a node that misses one routing broadcast, such as a member that resumed from deep sleep after its beacon, keeps its route. The configured value is the floor.

```
rotation_period_ms     = rotation_steps * superframe_ms
scaled_route_timeout   = max(route_timeout_ms, 3 * rotation_period_ms)
scaled_node_timeout    = max(node_timeout_ms,
                             scaled_route_timeout +
                             (node_timeout_ms - route_timeout_ms))
```

`rotation_steps` is the number of frames a node needs to advertise its whole table, for a table of the current size. Without entries that carry a capability it is `ceil(N / slice_capacity)`. Entries with a capability take at most half of a frame (§4.6): `c` of them take `min(c, max(1, slice_capacity / 2))` places, the `N - c` others rotate through the places that are left, and the entries with a capability rotate among their places when there are more of them. `rotation_steps` is the longer of the two rotations. At SF10 (`slice_capacity = 3`) with 15 destinations that is 5 frames without a gateway, 7 with one or two and 6 with three or four. With one entry per frame both kinds share one rotation of `N` frames. The same count sets how many frames a neighbour may leave this node out of its reception report before the link counts as one way.

Dead routes are still pruned, on a timescale matched to the rotation period — with short superframes (SF7–SF9) the scaling is a no-op, with long ones (SF12, low duty cycles) it stretches with the superframe and the active set.

**EWMA Link Quality Tracking**:

Direct neighbor routes are monitored via Exponentially Weighted Moving Average (EWMA) quality tracking. Each superframe, `UpdateLinkStatistics()` calls `ExpectMessage()` for each active direct neighbor. EWMA decay is deferred: it only applies when the previous superframe's expected message was not received (`consecutive_missed > 0`). When a routing message is received, `ReceivedMessage()` boosts the EWMA quality. This ensures perfect reception converges to ~255 while missed messages still cause proportional quality degradation.

The EWMA formula uses fixed-point arithmetic:
- On received message: `ewma = α × 255 + (1 − α) × ewma`
- On missed message (deferred to next `ExpectMessage`): `ewma = (1 − α) × ewma`

Once 16 superframes of data are available, a sliding window PDR (packet delivery ratio over the last 16 superframes) replaces the EWMA for quality calculation and `reception_quality` advertisement, providing a more stable metric on lossy links.

Where `α` defaults to 0.30 (configurable via `setLinkQualityEwmaAlpha()`). This means quality responds to recent link conditions within 3–4 superframes rather than being dominated by cumulative history.

**Sample-Count Gate**: Link quality requires at least `kMinSamplesForQuality = 3` direct receptions before the EWMA / sliding-window value is reported. Below that threshold, `CalculateQuality()` returns the provisional cap `kProvisionalQuality = 64` (or `min(remote_link_quality, kProvisionalQuality)` if the peer reports a value); once `messages_expected > messages_received + 1` the returned value is further capped by `ewma_quality` so missed receptions drain quality. `reception_quality` is left at 0 in advertised entries so peers cannot inflate via us. The field is always the advertising node's own measurement: a destination known only from a neighbour's table is advertised with `reception_quality = 0`, and the value received in that table is not stored or relayed. The seed `ewma_quality` is `kProvisionalQuality`. This prevents a single received packet on a marginal link from inflating quality (the EWMA seed combined with one boost would otherwise short-circuit the calculation and report a high quality on a single observation).

The same threshold also gates the cost-comparison clause that promotes an indirect route to direct hop=1 in `ProcessRoutingTableMessage`. Provisional quality alone (`messages_received < kMinSamplesForQuality`) is not strong enough to displace an established indirect route — the link could still be unidirectional. The promotion fires only once the direct link's sample count clears the gate AND the link is not confirmed unidirectional. New direct neighbors with no prior route are still installed at hop=1 immediately on first contact (the gate only applies when an indirect route already exists). The gate protects only a working indirect route: when the current route's cost is unusable (65535) or its next hop is not an active direct neighbor, any direct link that is not confirmed unidirectional replaces it, even while provisional.

**Route Acceptance via Source**: The entries of a routing table are installed or updated through the source only when the source is, after processing that message, an active direct neighbor (hop=1, next hop = itself). A source whose direct link was not accepted (e.g. kept behind a relay route) contributes no routes, so every multi-hop route's next hop is an active direct neighbor.

**First-Reception Counter Alignment**: `LinkQualityStats::ReceivedMessage()` increments `messages_expected` (and the sliding window's expectation) on the very first reception from a node. Without this alignment, `messages_expected` would lag `messages_received` by one superframe for the lifetime of any link first discovered indirectly and later heard directly, because `UpdateLinkStatistics()` only schedules expectations for neighbors with `messages_received > 0` at the start of the superframe. This off-by-one would push the unidirectional sentinel (`messages_expected >= 3`) and the `kMinExpectedForDegradation = 5` gate one superframe later than intended.

Multi-hop routes via a degraded neighbor have their quality capped to the direct link quality (`min()` cascade), ensuring that indirect routes cannot appear better than the bottleneck link.

After `consecutive_missed_for_inactivation` (default 10, configurable) consecutive misses, the route is marked inactive for slot table cleanup and full cascade invalidation.

**Unidirectional Link Detection**:

When processing a routing table from peer B, node A checks whether B lists A as a direct neighbor (hop_count=1) via `GetReceptionQualityFor(A)`. This reads the dedicated `reception_quality` field, which carries B's raw EWMA reception rate for A — not the combined bidirectional quality, avoiding circular feedback. Only direct-neighbor entries are considered — multi-hop entries are ignored because they indicate indirect reachability, not direct radio contact. B lists A only after it has received `kMinSamplesForQuality` of A's tables, so an omission is evidence only once B could have heard A: each node counts, per neighbor, its own routing-table transmissions since it first heard that neighbor (`local_broadcasts`, recorded when the frame is sent), and an omission counts toward `remote_absent_streak` only after `kUnidirectionalGraceBroadcasts = kMinSamplesForQuality + 1` such transmissions (one extra for a lost frame). The link is classified as **confirmed unidirectional** (`LinkQualityStats::IsUnidirectional()`) when `remote_link_quality == 0`, `remote_absent_streak > 0` and `messages_expected >= kMinSamplesForQuality`; its quality is then set to **1** (ETX cost 65535). A node that hears a peer's tables before it has broadcast any of its own (e.g. while joining) therefore does not judge the link unidirectional. This causes the direct neighbor section's ETX cost comparison to yield (`direct_cost=65535 > current_cost`), preserving any indirect route found by the entries loop.

For bidirectional links, quality uses a weighted bottleneck: `(min(local, remote) × 7 + avg(local, remote) × 3) / 10`.

**Source Quality Calculation**: When evaluating routes through a neighbor (entries loop), the source link quality uses the **measured physical link quality** (`link_stats.CalculateQuality()`), not the stored route quality (`routing_entry.link_quality`). This prevents a node with a stale indirect route quality from inflating the apparent quality of routes through it. For confirmed unidirectional neighbors, this returns 1 (minimum), ensuring no route through them can overwrite a working direct route.

Recovery is automatic once the peer starts listing us (`remote_link_quality > 0`). See `docs/unidirectional_link_detection.md` for full analysis.

> **Note**: The implementation does not support ROUTE_PERMANENT flags. All routes are subject to timeout-based aging.

**Route Re-activation with Hysteresis**

When `UpdateRoute()` or `ProcessRoutingTableMessage()` is called for an inactive (`is_active=false`) node:
- If the new advertisement is **genuinely better** (lower weighted cost), the route is updated normally and activated immediately.
- If the new advertisement is **not better** (equal or worse hop count / quality), a `recovery_counter` is incremented. The node is only re-activated when the counter reaches `min_consecutive_for_reactivation` (default 2, configurable). In `ProcessRoutingTableMessage()` only a feasible entry (Section 4.2) is counted, and the route then takes the path of that entry. An entry that is not feasible leaves the route inactive. In `UpdateRoute()` the existing route's hop_count and next_hop are preserved.

The hysteresis prevents oscillation on marginal links where a single lucky message would immediately re-activate a just-invalidated route, causing repeated slot table churn. The `recovery_counter` resets to 0 when a node is marked inactive.

**Rationale**: without the route-preservation guard, an expired direct-neighbor route (hop_count=1) could be overwritten with a stale 2-hop advertisement, causing false `max_hops` inflation that shifts the entire superframe structure.

### 4.4 Network Topology Examples and Routing Behavior

This section demonstrates how the routing algorithm performs in different network topologies.

#### 4.4.1 Linear Network Topology

```mermaid
graph LR
    A[Node A<br/>ID: 0x1001] --- B[Node B<br/>ID: 0x1002]
    B --- C[Node C<br/>ID: 0x1003]
    C --- D[Node D<br/>ID: 0x1004]
    D --- E[Node E<br/>ID: 0x1005]
    
    style A fill:#ff9999
    style E fill:#99ff99
```

**Routing Table at Node A:**
| Destination | Next Hop | Hops | Link Quality |
|-------------|----------|------|--------------|
| 0x1002      | 0x1002   | 1    | 220          |
| 0x1003      | 0x1002   | 2    | 180          |
| 0x1004      | 0x1002   | 3    | 150          |
| 0x1005      | 0x1002   | 4    | 120          |

**Data Flow A → E:** A → B → C → D → E (4 hops)

#### 4.4.2 Mesh Network Topology

```mermaid
graph TB
    A[Node A<br/>Manager] --- B[Node B]
    A --- C[Node C]
    B --- D[Node D]
    C --- D
    B --- E[Node E]
    C --- F[Node F]
    D --- F
    E --- F
    
    style A fill:#ff9999
    style B fill:#99ccff
    style C fill:#99ccff
    style D fill:#99ccff
    style E fill:#99ccff
    style F fill:#99ccff
```

**Routing Table at Node A (Multiple Path Options):**
| Destination | Primary Route | Backup Route | Hops | Quality |
|-------------|---------------|--------------|------|---------|
| 0x1002      | Direct        | via C        | 1    | 240     |
| 0x1003      | Direct        | via B        | 1    | 230     |
| 0x1004      | via B         | via C        | 2    | 200     |
| 0x1005      | via B         | via C→D      | 2    | 190     |
| 0x1006      | via C         | via B→D      | 2    | 200     |

**Optimal Data Paths from A:**
- A → D: A → B → D (2 hops) or A → C → D (2 hops)
- A → E: A → B → E (2 hops, preferred due to higher link quality)
- A → F: A → C → F (2 hops, preferred due to higher link quality)

#### 4.4.3 Star Network Topology

```mermaid
graph TB
    M[Manager<br/>ID: 0x1000] --- A[Node A<br/>ID: 0x1001]
    M --- B[Node B<br/>ID: 0x1002]
    M --- C[Node C<br/>ID: 0x1003]
    M --- D[Node D<br/>ID: 0x1004]
    M --- E[Node E<br/>ID: 0x1005]
    
    style M fill:#ff9999
    style A fill:#99ccff
    style B fill:#99ccff
    style C fill:#99ccff
    style D fill:#99ccff
    style E fill:#99ccff
```

**Routing Table at Node A:**
| Destination | Next Hop | Hops | Link Quality |
|-------------|----------|------|--------------|
| 0x1000      | 0x1000   | 1    | 250          |
| 0x1002      | 0x1000   | 2    | 200          |
| 0x1003      | 0x1000   | 2    | 195          |
| 0x1004      | 0x1000   | 2    | 205          |
| 0x1005      | 0x1000   | 2    | 190          |

**Characteristics:**
- Single point of failure (Manager)
- All inter-node communication requires 2 hops
- Optimal for centralized control scenarios
- Manager handles all routing decisions

#### 4.4.4 Partitioned Network Recovery

This example shows how the network handles and recovers from partitions:

**Before Partition:**
```mermaid
graph LR
    subgraph "Full Network"
        A[Node A] --- B[Node B]
        B --- C[Node C]
        C --- D[Node D]
        D --- E[Node E]
        E --- F[Node F]
    end
```

**During Partition (Link C-D Failed):**
```mermaid
graph LR
    subgraph "Partition 1"
        A[Node A] --- B[Node B]
        B --- C[Node C]
    end
    
    subgraph "Partition 2"  
        D[Node D] --- E[Node E]
        E --- F[Node F]
    end
    
    style A fill:#ff9999
    style D fill:#99ff99
```

**After Healing (Alternative Path A-G-F Discovered):**
```mermaid
graph TB
    subgraph "Healed Network"
        A[Node A] --- B[Node B]
        B --- C[Node C]
        A --- G[Node G<br/>New]
        G --- F[Node F]
        F --- E[Node E]
        E --- D[Node D]
    end
    
    style G fill:#ffff99
```

**Route Changes During Healing:**
| Phase | A→D Route | Hops | Status |
|-------|-----------|------|--------|
| Normal | A→B→C→D | 3 | Active |
| Partition | No route | ∞ | Failed |
| Healing | A→G→F→E→D | 4 | Restored |

#### 4.4.5 Load Balancing Example

In networks with multiple equal-cost paths, the protocol can distribute traffic:

```mermaid
graph TB
    A[Source A] --- B[Node B]
    A --- C[Node C]
    B --- D[Destination D]
    C --- D
    
    B -.->|Path 1<br/>Load: 60%| D
    C -.->|Path 2<br/>Load: 40%| D
```

**Load Distribution Logic:**
```cpp
struct LoadBalancing {
    struct PathMetrics {
        uint8_t hops;
        uint8_t linkQuality;
        uint8_t currentLoad;    // 0-100%
        uint32_t lastUsed;
    };
    
    uint16_t selectNextHop(uint16_t destination) {
        auto equalCostPaths = findEqualCostPaths(destination);
        
        // Weighted selection based on current load
        uint16_t selectedPath = 0;
        uint8_t minLoad = 255;
        
        for (auto& path : equalCostPaths) {
            if (path.currentLoad < minLoad) {
                minLoad = path.currentLoad;
                selectedPath = path.nextHop;
            }
        }
        
        return selectedPath;
    }
};
```

### 4.5 Routing Table Architecture

**Overview**: LoRaMesher uses a modular routing table architecture that separates routing logic from network services and provides infrastructure for advanced routing algorithms.

#### 4.5.1 Routing Table Abstraction

**IRoutingTable Interface**:
The new architecture introduces a clean abstraction layer enabling multiple routing algorithm implementations:

```cpp
class IRoutingTable {
public:
    // Core routing operations
    virtual AddressType FindNextHop(AddressType destination) const = 0;
    virtual bool UpdateRoute(AddressType source, AddressType destination,
                           uint8_t hop_count, uint8_t link_quality,
                           uint8_t allocated_data_slots, uint32_t current_time) = 0;

    // Network node management
    virtual bool AddNode(const NetworkNodeRoute& node) = 0;
    virtual bool UpdateNode(AddressType node_address, bool is_network_manager,
                          uint8_t allocated_data_slots, uint8_t capabilities,
                          uint32_t current_time) = 0;

    // Route table exchange
    virtual std::vector<RoutingTableEntry> GetRoutingEntries(AddressType exclude_address) const = 0;
    virtual bool ProcessRoutingTableMessage(AddressType source_address,
                                          const std::vector<RoutingTableEntry>& entries,
                                          uint32_t reception_timestamp,
                                          uint8_t local_link_quality,
                                          uint8_t max_hops) = 0;
};
```

#### 4.5.2 Current Implementation: Distance-Vector Routing Table

**Features**:
- **Thread-safe operations**: Mutex protection for concurrent access
- **Route aging and cleanup**: Configurable timeout mechanisms
- **Link quality tracking**: Infrastructure for advanced routing metrics
- **Statistics collection**: Performance monitoring and debugging support
- **Versioned table updates**: Efficient change detection and propagation

**Route Selection Logic**:

The routing table selects the active route with the lowest ETX-inspired cost (`hop_count × 65536 / link_quality`), with hop count as tie-breaker. The network service layer then validates the result:

1. **TDMA check** (`IsTDMANeighbor`): the next_hop must have an allocated RX slot in the local TDMA schedule. Nodes overheard from outside the network (no slot allocated) are skipped — they are replaced by the best TDMA-valid alternative unconditionally.
2. **Bidirectional check** (`HasUnidirectionalRisk`): if the next_hop is a confirmed-unidirectional neighbour (received ≥2 routing messages from them, but their routing table never lists us — `remote_link_quality == 0`), its ETX cost is multiplied by a penalty factor (×4) rather than being excluded outright. This tolerates a transient false-positive unidirectional flag when the direct link is still objectively the best option.
3. **Fallback**: the best fallback TDMA-valid bidirectional alternative replaces the original next_hop only when its ETX cost is strictly lower than the penalised cost of the original. Otherwise the original is kept as last resort (natural quality convergence via unidirectional detection will eventually correct the routing table).

#### 4.5.3 Architecture Benefits

**Modularity**: Clean separation allows easy algorithm replacement
**Extensibility**: Framework ready for advanced routing metrics
**Performance**: Optimized data structures and thread-safe operations
**Testability**: Interface abstraction enables comprehensive unit testing
**Future-Proofing**: Infrastructure prepared for sophisticated routing enhancements

### 4.6 Routing Table Broadcast Slicing

When the active routing table cannot fit in a single radio frame, the sender broadcasts one slice per superframe and rotates a cursor across slices. Each `ROUTE_TABLE` message remains self-contained: it carries the full headers, a valid `next_hop` per entry, and the current `table_version`. Receivers merge incremental slices into their routing tables with the same per-entry split-horizon guard described in §4.2 — slicing introduces no new loop window.

The slice capacity is derived from the configured PHY cap:

```
entry_bytes    = max_packet_size − frame_overhead − BaseHeader::Size() − RoutingTableHeader::RoutingTableFieldsSize()
slice_capacity = entry_bytes / RoutingTableEntry::Size()
```

`entry_bytes` (`ComputeBroadcastEntryBytes()`) is what a frame has for entries, full and refresh. `slice_capacity` is clamped to `RoutingTableMessage::kMaxRoutingEntries = 22`, and `entry_bytes` is cut down further to the largest frame whose time on air fits the control slot when the node gets to the slot up to 60 ms late and then waits the guard time:

```
start_latency (60) + guard_time + ToA(slice) + rx_processing_margin (20) ≤ slot_duration
```

The start latency budget (`kTxStartLatencyBudgetMs`) does not decide where a frame may end. The check before every transmission (§5.7.7) uses the time the node really reached the slot, and skips a frame that would end later than `slot_duration − 20 ms`. The budget decides how often a full slice is skipped: a node that reaches its control slot later than 60 ms sends that slice in the next superframe. On 16 boards the transmission started 49 to 50 ms after the slot start in the median (the 50 ms guard time and no measurable latency), 85 ms at the 99.9th percentile and 100 ms at the latest, which is a latency of 50 ms.

Why 60 ms and what a later start does. On 16 boards the 99th percentile of the start was 52 to 60 ms after the slot start and the latest start seen was 97 ms. A larger budget covers more of that tail and costs entries wherever the slot is short: 90 ms gives `BALANCED` 3 entries per frame where 60 ms gives 5. A frame is never sent to end late. A node that reaches its control slot later than the frame allows skips the frame and sends it one superframe later. With 125 kHz, coding rate 4/7, a 50 ms guard time and frames of the largest admitted size:

| Settings | Slot | Largest frame admitted | Latest start that still sends it | A start 97 ms late |
|---|---|---|---|---|
| SF7, 51 byte packets | 250 ms | 43 bytes, 114 ms | 66 ms | frame skipped, sent one superframe later |
| SF10, 51 byte packets | 900 ms | 49 bytes, 739 ms | 91 ms | frame skipped, sent one superframe later |
| SF12, 51 byte packets | 3300 ms | 50 bytes, 2957 ms | 273 ms | frame sent |

The start limit of authenticated mode (Section 3.4.3) is a separate number and stays at 100 ms (`kStartLimitLatencyMs`): with a key a frame of any type that the node reaches more than 100 ms after its slot start waits for the node's next slot. Listen windows (Section 5.8.5) apply the same limit without a key.

A smaller frame is sent from a later start, since the check uses the size of the frame at hand. The cost of the tail is therefore one routing frame of one node delayed by one superframe, about once in a hundred control slots or less by the measured percentiles.

What a frame carries without a key, with the default guard time of 50 ms and coding rate 4/5 (the header is 13 bytes, a full entry 11 and a refresh entry 4):

| Settings | Largest packet | Slot | Bytes for entries | Only full entries | One full entry and refresh entries | Only refresh entries | Largest frame |
|---|---|---|---|---|---|---|---|
| `BALANCED` (SF7) | 85 bytes | 250 ms | 51 | 4 | 1 + 10 | 12 | 64 bytes, 118 ms |
| `BATTERY_SENSOR`, `LOW_LATENCY` (SF7) | 54 bytes | 250 ms | 41 | 3 | 1 + 7 | 10 | 54 bytes, 103 ms |
| `HIGH_THROUGHPUT` (SF7) | 242 bytes | 500 ms | 223 | 20 | 1 + 53 | 55 | 236 bytes, 369 ms |
| `LARGE_NETWORK` (SF7) | 106 bytes | 300 ms | 86 | 7 | 1 + 18 | 21 | 99 bytes, 169 ms |
| `LONG_RANGE` (SF12) | 30 bytes | 1750 ms | 12 | 1 | 1 + 0 | 3 | 25 bytes, 1483 ms |
| SF10, coding rate 4/7, default configuration | 51 bytes | 900 ms | 36 | 3 | 1 + 6 | 9 | 49 bytes, 739 ms |

With a key the tag takes 4 of these bytes: at SF10 with 51 byte packets 32 bytes are left, which is 2 full entries and 2 refresh entries, 1 and 5, or 8 refresh entries.

The slice of a frame is chosen as before: `slice_capacity` destinations by the rotation below. Each goes as a refresh entry when the rule of Section 3.2.3 allows it and as a full entry otherwise. The bytes this saves are filled with the destinations that follow in the rotation, again full or refresh, while one more fits (`GetNextBroadcastFrame()`). Bytes that then carry no further destination turn refresh entries back into full ones, the destination whose full entry is oldest first, so a table that fits a frame in full is always sent in full. A neighbour can move a route to the sender only on a full entry. The rotation moves past every destination the frame carried. `ComputeRotationSteps()` counts full entries only, so a rotation takes at most the number of frames it reports and the route timeout derived from it errs on the long side.

A transmission that does not fit the rest of its slot is skipped, so a slice sized only by `max_packet_size` could be skipped whenever the node handles its control slot late. At SF10 to SF12 with BW125 (`max_packet_size = 51`) the packet size gives 3 full entries per broadcast; at SF7–SF9 a small table fits in one slice and the cursor never advances past zero.

The slice helper, `GetNextBroadcastSlice(exclude_address, max_entries)`, filters out the sender's own address and inactive entries, then partitions the remaining routes into a **priority** set (entries whose `capabilities` bitmap is non-zero, e.g. gateways) and a **normal** set. Priority entries take up to half of every slice so capability-bearing routes reach far nodes ahead of the rest of the table; the normal set rotates through the remaining per-slice budget via a contiguous-window cursor.

To keep the rotation short, the priority set gets `max(1, max_entries / 2)` places per slice whenever the normal set is non-empty: one place of three at SF10. Places the normal set cannot fill go to the priority set as well, and a table of priority entries only uses the whole slice. As many priority entries as fit their places are in every slice. With more of them, a priority entry is sent every `ceil(c / places)` slices, so a new gateway is learned one hop farther in at most that many superframes. With a budget of a single entry per slice (`max_entries = 1`) there is no room for both, so priority and normal entries share one rotation and every route is sent once per rotation. When priority entries exceed their reservation they rotate through a second cursor. Both cursors live on `DistanceVectorRoutingTable` and reset to 0 on `Clear()`. Because the two sets are disjoint, a destination never appears twice in one slice.

The cursors move past a slice only when it is transmitted (`NotifyLocalRoutingBroadcast()`, called just before the radio sends the message). A slice whose transmission was skipped is built again, with current values, for the next control slot, so every route keeps appearing once per rotation and no neighbour misses its own entry for longer than that.

---

## 5. Network Synchronization (TDMA)

### 5.1 Superframe Structure

The TDMA system organizes time into power-optimized superframes with multi-hop synchronization support:

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                    POWER-OPTIMIZED SUPERFRAME STRUCTURE                      │
│                              (Example: 20 slots)                           │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│ Slot │ Type           │ Purpose              │ Power State                   │
│ ──────────────────────────────────────────────────────────────────────────  │
│  0   │ SYNC_BEACON_TX │ NM original beacon   │ TX (Network Manager only)     │
│  1   │ SYNC_BEACON_TX │ 1-hop forwarding     │ TX (1-hop nodes only)         │
│  2   │ SYNC_BEACON_TX │ 2-hop forwarding     │ TX (2-hop nodes only)         │
│  3   │ CONTROL_TX     │ NM routing table     │ TX (Network Manager)          │
│  4   │ CONTROL_TX     │ Node A routing       │ TX (Node A), RX (others)      │
│  5   │ CONTROL_TX     │ Node B routing       │ TX (Node B), RX (others)      │
│  6   │ DATA_TX        │ Node A data          │ TX (Node A), RX (neighbors)   │
│  7   │ DATA_TX        │ Node B data          │ TX (Node B), RX (neighbors)   │
│  8-17│ SLEEP          │ Elastic buffer       │ SLEEP (shrinks to honour tail)│
│ 18-19│ DISCOVERY_RX   │ New-node / NM_CLAIM  │ RX (all nodes, always at tail)│
│                                                                             │
├─────────────────────────────────────────────────────────────────────────────┤
│ POWER CHARACTERISTICS:                                                      │
│ • Active Slots: 10 (sync: 3, control: 3, data: 2, discovery: 2)           │
│ • Sleep Slots: elastic — fill between data and discovery                   │
│ • DISCOVERY_RX is always placed at the tail of the superframe              │
│ • Configurable via TX duty cycle, min_sleep_fraction, churn_margin_slots   │
└─────────────────────────────────────────────────────────────────────────────┘
```

**Allocation order** (`NetworkService::UpdateSlotTable()`):
`sync_beacon → control → data → sleep (elastic) → discovery (tail)`. Sleep
shrinks to 0 if necessary to preserve the discovery tail. Discovery count
is `(max_hops + 1) * 2`; sync count is `1 + max_hops × S`, with `S` the
sync slots of one hop layer (Section 5.5.3); control count
equals the sync beacon's `node_count` (`N`); data count is
`min(N × default_data_slots, max_data_slots)`.

**Data band layout.** Data slot `k` of the band belongs to control slot index
`c = k / default_data_slots`. Each node derives the same owner for every slot
from network-wide values (its own index, `N`, `default_data_slots`), so the
layout does not depend on which nodes its routing table contains:

| Owner of index `c` | Slot type |
|--------------------|-----------|
| this node (`c == my_control_slot_index`) | TX |
| an active direct neighbour, or a node heard directly in the last 3 superframes whatever the route to it | RX (that node) |
| anyone else, or unassigned | SLEEP |

A node whose route goes through relays, for instance because it does not hear us, can still be heard by us, so we keep listening to its data slots.

A direct neighbour's index comes from its routing-table header
(`source_control_slot_index`, §3.2.3). The Network Manager holds index 0.
When two neighbours claim the same index, the most recently heard one owns it.
An index whose slots would exceed `max_data_slots` gets no data slots.

**Data band order (optional, off by default).** `SlotConfig::data_band_order`
of the Network Manager selects the owner `c` of data slot `k`. The manager
announces it in the sync beacon and the members follow it (Section 3.2.4). With `d = default_data_slots` and
`N` control slots:

| Order | Owner of data slot `k` | 4 nodes, `d = 2` |
|-------|------------------------|------------------|
| `ASCENDING` (default) | `k / d` | `0 0 1 1 2 2 3 3` |
| `INTERLEAVED` | block `b = k / d`: index `b` for the first `d - d / 2` slots of the block, index `N - 1 - b` for the rest | `0 3 1 2 2 1 3 0` |

With `INTERLEAVED` every index keeps `d` slots per superframe. Its first slots
stay where `ASCENDING` puts them and follow each other in ascending index
order. Its remaining slots follow each other in descending index order, two
slots apart. Control indices are handed out in join order, so a packet that
travels towards lower indices (usually towards the Network Manager) can cross
several hops in one superframe, as a packet towards higher indices already
does. With `d = 1` both orders are the same. When `max_data_slots` cuts the
band, `ASCENDING` drops the highest indices and `INTERLEAVED` drops slots of
the highest indices (ascending pass) and of the lowest indices (descending
pass).

The order is not announced on the air. It is part of `SlotConfig`, so every
node of a network must be configured with the same order: a node with another
order than its network transmits in data slots of other nodes.

**Layout parameters** (`SlotConfig`, `types/configurations/slot_config.hpp`).
One structure holds every value that shapes the superframe. It is read with
`LoRaMeshProtocolConfig::getSlotConfig()` and replaced as a whole with
`setSlotConfig()`. The sync beacon announces `total_slots`, `node_count`,
`max_hops` and the slot duration; every other value is local, so all nodes of
a network must be configured with the same `SlotConfig`.

| Parameter | Default | Meaning |
|-----------|---------|---------|
| `default_data_slots` | 2 | Data slots owned by each node |
| `max_data_slots` | 100 | Ceiling on the data band |
| `max_network_nodes` | 50 | Ceiling on the control band (one slot per node, the manager included) |
| `discovery_slots_per_hop` | 2 | Discovery slots per hop layer |
| `churn_margin_slots` | 2 | Extra slots the manager adds (0–32) |
| `target_duty_cycle` | 0.01 | TX duty cycle the manager sizes the superframe for (0.001–1.0) |
| `min_sleep_fraction` | 0.30 | Smallest sleep share of the superframe (0.0–0.9) |
| `min_superframe_slots` | 16 | Smallest superframe the manager announces |
| `max_superframe_slots` | 512 | Largest superframe the manager announces |
| `data_band_order` | `ASCENDING` | Owner of each data slot (`ASCENDING` or `INTERLEAVED`) |

**Network presets** (`NetworkPreset`, `types/configurations/network_preset.hpp`).
`NetworkPresetConfig::Create(preset, radio, spreading_factor)` returns a radio
and a protocol configuration for one kind of network. A preset sets the
spreading factor, a bandwidth of 125 kHz and the values below. Everything
else keeps its default, including `target_duty_cycle` (0.01) and
`min_sleep_fraction` (0.30).

| Preset | SF | `max_packet_size` | `default_data_slots` | `max_data_slots` | `max_network_nodes` | `min_superframe_slots` |
|--------|----|-------------------|----------------------|------------------|---------------------|------------------------|
| `BALANCED` | 7 | 85 | 3 | 100 | 33 | 16 |
| `BATTERY_SENSOR` | 7 | 54 | 1 | 100 | 50 | 288 |
| `LOW_LATENCY` | 7 | 54 | 1 | 100 | 16 | 16 |
| `HIGH_THROUGHPUT` | 7 | 242 | 6 | 100 | 12 | 16 |
| `LONG_RANGE` | 12 | 30 at SF12, 31 at SF11, 34 at SF10, 39 at SF9, 54 below | 1 | 100 | 15 | 16 |
| `LARGE_NETWORK` | 7 | 106 | 3 | 255 | 50 | 16 |

`max_packet_size` never exceeds the cap of the spreading factor (51 bytes at
SF10 to SF12). The slot lasts as long as the largest packet, so a smaller
`max_packet_size` shortens every slot of the superframe.

`Create(preset, spreading_factor)` uses a centre frequency of 869.9 MHz and a
power of 14 dBm, the values the presets were chosen for (869.7 to 870.0 MHz
sub-band of the 863 to 870 MHz band). `Create(preset, radio, ...)` keeps the
frequency and the power of `radio`. This is no statement of legal compliance.

What each preset gives a network of 10 nodes, 3 hops deep, at coding rate 4/5
(`NetworkPresetConfig::Estimate()`, which runs the sizing of this section):

| Preset | Slot (ms) | Superframe (slots) | Superframe (s) | Messages per node and hour | Payload (bytes) | Awake slots of an idle leaf | Manager TX duty cycle | Superframe at the maximum node count (s) |
|--------|-----------|--------------------|----------------|----------------------------|-----------------|-----------------------------|-----------------------|------------------------------------------|
| `BALANCED` | 250 | 251 | 62.75 | 172 | 75 | 12.7 % | 1.00 % | 62.75 |
| `BATTERY_SENSOR` | 250 | 288 | 72.0 | 50 | 44 | 9.0 % | 0.37 % | 72.0 |
| `LOW_LATENCY` | 250 | 108 | 27.0 | 133 | 44 | 24.1 % | 0.99 % | 27.0 |
| `HIGH_THROUGHPUT` | 500 | 506 | 253.0 | 85 | 232 | 7.7 % | 1.00 % | 256.0 |
| `LONG_RANGE` | 1750 | 264 | 462.0 | 8 | 20 | 10.6 % | 1.00 % | 462.0 |
| `LARGE_NETWORK` | 300 | 256 | 76.8 | 141 | 96 | 12.5 % | 1.00 % | 95.7 |

The leaf of the "awake slots" column hears 2 neighbours. Its awake slots are
its sync beacon slots (that of the manager, those of the hop layer before
its own and those of its own layer, Section 5.5.3), every control slot, its data slots, those of the
neighbours it hears and every discovery slot.

`NetworkPresetConfig::Validate()` refuses a configuration when a node could
own no data slot (`default_data_slots` of 0, or
`default_data_slots * max_network_nodes > max_data_slots`), when
`max_packet_size` holds no routing table entry (under 24 bytes), when a
routing table frame sent `kTxStartLatencyBudgetMs` into a slot does not end
inside it, or when `max_superframe_slots` cannot keep the Network Manager
within `target_duty_cycle` with `max_network_nodes` nodes. The last check
refuses `HIGH_THROUGHPUT` at every spreading factor above 7. With a network
key the sync beacon is 36 bytes, every frame has a tag and the plan keeps a
share for renewal answers (Section 5.8), and the check also refuses
`HIGH_THROUGHPUT` at SF7 above 9 nodes, `BALANCED` above 27 nodes at SF11
and 19 at SF12, and `LARGE_NETWORK` above 40 nodes at SF10, 27 at SF11 and
19 at SF12. For 10 nodes, 3 hops deep, with a key:

| Preset with a key | Superframe (slots) | Superframe (s) | Share kept for renewal answers | Manager TX duty cycle |
|--------|------|------|------|------|
| `BALANCED` | 264 (251 without a key) | 66.0 | 0.024 % | 1.00 % |
| `BATTERY_SENSOR` | 288 (288) | 72.0 | 0.024 % | 0.42 % |
| `LOW_LATENCY` | 118 (108) | 29.5 | 0.036 % | 1.00 % |
| `HIGH_THROUGHPUT` | 512 (506), 9 nodes at most | 256.0 | 0.012 % | 1.01 % with 10 nodes |
| `LONG_RANGE` | 295 (264), slot 2,100 ms | 619.5 | 0.068 % | 1.00 % |
| `LARGE_NETWORK` | 267 (256) | 80.1 | 0.020 % | 1.00 % |


For a frequency between 863 and 870 MHz `Validate()` also requires the channel
(centre frequency plus and minus half the bandwidth) to lie inside one row of
the table below, and neither `target_duty_cycle` nor the configured power to
exceed the values of that row. The power is compared as configured, without
antenna gain. Other frequencies are not checked.

| Sub-band (MHz) | Duty cycle the check uses | Power the check uses | Bandwidths that fit |
|----------------|---------------------------|----------------------|---------------------|
| 863.0 to 865.0 | 0.1 % | 14 dBm | 125, 250, 500 kHz |
| 865.0 to 868.0 | 1 % | 14 dBm | 125, 250, 500 kHz |
| 868.0 to 868.6 | 1 % | 14 dBm | 125, 250 kHz. 500 kHz from 868.25 to 868.35 MHz |
| 868.7 to 869.2 | 0.1 % | 14 dBm | 125, 250 kHz. 500 kHz at 868.95 MHz only |
| 869.4 to 869.65 | 10 % | 27 dBm | 125 kHz. 250 kHz at 869.525 MHz only |
| 869.7 to 870.0 | 1 % | 14 dBm | 125 kHz. 250 kHz at 869.85 MHz only |

At the default frequency of `RadioConfig`, 869.9 MHz, a 250 kHz or 500 kHz
channel crosses 870.0 MHz and the default power of 17 dBm is above the 14 dBm
of the sub-band, so both are refused there.

**Superframe size limit.** `total_slots` is a 16-bit field. A node schedules at
most `LORAMESHER_MAX_SLOTS` slots (build flag, default 512), which sizes its
slot table (6 bytes per slot) and its saved schedule (5 bytes per slot). A
node discards a sync beacon that announces more slots than it can schedule,
so a network with a larger superframe needs every node built with a limit
that holds it. When the active bands alone exceed the superframe, the tail of
the layout is cut off and a warning is logged. A node that follows a manager
takes `total_slots` as announced, also when it is below its own
`min_superframe_slots`: its slot table never holds more slots than the
superframe.

`LoRaMeshProtocolConfig::Validate()` rejects slot parameters no network can
use: `default_data_slots = 0`, `max_network_nodes < 2`,
`max_data_slots < default_data_slots`, and any combination whose full network
at the hop limit does not fit in the largest superframe
(`max_superframe_slots`, at most `LORAMESHER_MAX_SLOTS`):

```
(1 + discovery_slots_per_hop) × (max_hops + 1) + max_network_nodes
  + min(max_network_nodes × default_data_slots, max_data_slots)
  ≤ max_superframe_slots
```

### 5.2 Timing Parameters

The TDMA timing is configured through two separate structures:

**Superframe Structure** (`types/protocols/lora_mesh/superframe.hpp`):
```cpp
struct Superframe {
    uint16_t total_slots = 0;           // Total number of slots in the superframe
    uint16_t data_slots = 0;            // Number of data transmission/reception slots
    uint16_t discovery_slots = 0;       // Number of discovery slots for network joining
    uint16_t control_slots = 0;         // Number of control slots for management
    uint32_t slot_duration_ms = 0;      // Duration of each slot in milliseconds
    uint32_t superframe_start_time = 0; // Start time of current superframe cycle
};

// Default configuration (discovery phase only; see auto-calculation below)
Superframe defaultSuperframe = {
    .total_slots = 100,
    .data_slots = 60,
    .discovery_slots = 20,
    .control_slots = 20,
    .slot_duration_ms = 1000,      // Fallback for discovery phase
    .superframe_start_time = 0
};
```

**Protocol Configuration** (`types/configurations/protocol_configuration.hpp`):
```cpp
// Relevant timing parameters from LoRaMeshProtocolConfig
uint8_t max_hops_ = 5;            // Maximum number of hops for routing (1-15)
uint32_t guard_time_ms_ = 50;     // TX guard time for RX readiness (10-500ms)
float target_duty_cycle_ = 0.01f;  // Target TX duty cycle (0.001–1.0, default 1%)
```

**Automatic Slot Duration Calculation:**

When the Network Manager creates a network (`CreateNetwork()`), the slot duration is auto-calculated from the radio's time-on-air parameters:

```
slot_duration_ms = ceil_50(ToA(max_packet_size) + guard_time_ms + 50ms)
```

Where `ceil_50` rounds up to the nearest 50 ms and the 50 ms margin covers superframe detection latency and task scheduling. The 1000 ms default is only used during the discovery phase before the radio configuration is available. The NM broadcasts the computed slot duration to all nodes via the sync beacon.

*Note: `sync_tolerance_ms` is a planned feature (see Section 10 Future Work).*

**Tick Counter Wrap:**

Timestamps are 32-bit millisecond tick counts, which wrap every 2^32 ms (about 49.7 days). Elapsed times are unsigned differences of two timestamps, and a timestamp counts as reached when its signed 32-bit distance to the current time is zero or negative, so the schedule keeps running across the wrap. A synchronization may set the superframe start up to one superframe ahead of the current time, and the node reports slot 0 until that start is reached. Two timestamps compared this way lie less than 2^31 ms (about 24.8 days) apart. A deadline that is not rewritten every superframe is therefore forgotten once it has passed: the sleep hold of a relayed join and the pause between join rounds are cleared at the first superframe start after they end. A timestamp that may be absent is stored as absent, not as 0, which is a valid tick count.

### 5.3 Synchronization Protocol

#### 5.3.1 Network Manager Synchronization

The network manager broadcasts optimized synchronization information in slot 0:

The beacon has 24 bytes: a 6-byte base header, the version and flags byte, the configuration hash and the sync fields. Its layout is in Section 3.2.4.

**First beacon of a network:**

A node that creates a network (`CreateNetwork()` after a discovery timeout, at start with the NETWORK_MANAGER role, on a promotion to that role, or when a warm-restarted manager resumes its network) and follows no other network's schedule starts its superframe at that instant. Slot 0 begins at creation, its transition is reported at once and the first SYNC_BEACON is sent in it, one guard time after creation. The following beacons are one superframe apart.

A node that becomes Network Manager while it follows a schedule learned from sync beacons (a member elected after the manager was lost) keeps that schedule. Its first SYNC_BEACON is sent in the next slot 0 of it, at most one superframe later.

Each time the superframe is put at slot 0 on request (a start on the node's own time base, or the restart for discovery) a new schedule epoch begins. A slot transition reported in an earlier epoch is not served: its slot belongs to a superframe that no longer runs.

#### 5.3.1.1 Slot Allocation Updates via Sync Beacon

The sync beacon serves dual purposes: network synchronization and slot allocation coordination. When a new node joins the network, the `total_slots` and `node_count` fields communicate the updated superframe structure to all nodes.

**Slot Allocation Update Process**:

1. **Join Request Buffering**: Network Manager buffers up to 3 join requests until superframe boundary; additional requests receive `RETRY_LATER`
2. **Superframe Boundary**: At sync beacon transmission, apply all pending joins atomically
3. **Updated Sync Beacon**: `total_slots` field reflects new superframe size, `node_count` field reflects authoritative control slot count
4. **Network-Wide Update**: All nodes recalculate slot allocations based on new `total_slots` and `node_count`

```cpp
void ProcessSyncBeaconForSlotUpdates(const SyncBeaconHeader& beacon) {
    // Check if slot allocation has changed
    if (beacon.total_slots_ != current_total_slots_ ||
        beacon.node_count_ != current_node_count_) {

        // Use NM's authoritative node_count for control slot allocation
        allocated_control_slots_ = beacon.node_count_;

        RecalculateSlotAllocation(beacon.total_slots_);
        current_total_slots_ = beacon.total_slots_;
        current_node_count_ = beacon.node_count_;
    }
    ProcessTimeSynchronization(beacon);
}
```

**Benefits of Sync Beacon Slot Updates**:
- **No Additional Messages**: Leverages existing sync beacon infrastructure
- **Network-Wide Coordination**: All nodes receive updates simultaneously
- **Deterministic Timing**: Updates occur at predictable superframe boundaries
- **Minimal Overhead**: One field (`total_slots`) communicates changes

**A member that misses an update**: the data band starts after the sync band and one control slot
per announced node, so a member that still holds the previous `node_count`, `max_hops` or
`total_slots` lays out its data slots one or more slots away from where the rest of the network
expects them, in the ascending and in the interleaved order alike. It would transmit in a data slot
of another node. A member therefore tells a layout that is settled from one that is in motion:

- The layout is **in motion** from the moment the member accepts a sync beacon that changes
  `node_count`, `max_hops` or `total_slots`, hears a JOIN_REQUEST addressed to its Network Manager,
  hears a JOIN_RESPONSE of its Network Manager with status ACCEPTED, receives a routing table that
  names a control slot index at or above the `node_count` it holds (its own index of the sender, or
  the index in an entry), or joins itself. Each of these sets a counter to
  `kLayoutSettleBeacons = 2`.
- Every accepted sync beacon that changes none of the three fields lowers the counter by one. At 0
  the layout is **settled**. The counter does not go down in a superframe without a beacon.
- While the layout is in motion, the member uses its data TX slots only in a superframe whose sync
  beacon it received (direct or forwarded). In a superframe without the beacon its data slots stay
  unused and the queued messages wait. `GetDataSlotsHeldBack()` counts those slots.
- While the layout is settled, the member uses its data TX slots whether or not the beacon of the
  superframe arrived, so beacon loss in a network that does not change costs no data slot.

The Network Manager is not restricted. Control slots are not restricted either: the routing table
keeps flowing, and a control slot depends on `max_hops` only. The rule leaves one case open: a
member that hears none of these frames before its first data slot and misses the first beacon of
a change transmits with the old layout until one of them arrives. A change of `max_hops` or
`total_slots` alone is announced by the beacon only. A member that receives no beacon at all after a change
stays silent in its data slots until it enters FAULT_RECOVERY.

#### 5.3.2 Time Synchronization Algorithm

```mermaid
sequenceDiagram
    participant M as Network Manager
    participant N as Node
    
    M->>N: SYNC_BEACON (superframe_time)
    Note over N: Calculate time offset
    N->>N: Adjust local clock
    N->>M: Optional: SYNC_ACK
    
    loop Every Superframe
        M->>N: SYNC_BEACON
        N->>N: Drift correction
    end
```

**Clock Adjustment Logic**:
```cpp
void ProcessSyncBeacon(const SyncMessage& sync) {
    uint32_t receivedTime = getCurrentLocalTime();
    uint32_t expectedTime = sync.superframeTime;
    int32_t drift = receivedTime - expectedTime;
    
    if (abs(drift) > syncTolerance) {
        // Large drift - hard sync
        setLocalTime(expectedTime);
        logEvent("Hard sync: drift = " + std::to_string(drift));
    } else if (abs(drift) > syncTolerance / 2) {
        // Small drift - gradual adjustment
        adjustClockRate(drift);
        logEvent("Soft sync: drift = " + std::to_string(drift));
    }
    
    lastSyncTime = receivedTime;
}
```

> **Note**: Only one sync beacon is processed per superframe. If a sync beacon is received within half the superframe duration of the previously processed one, it is silently ignored. This prevents redundant timing adjustments when a node receives multiple forwarded copies of the same beacon from different hops.

> **Route Installation Policy**: A sync beacon installs a route to the NM only when it comes directly from the NM (`hop_count == 0`, i.e. `beacon_source == network_manager`) AND the receiver has no active route to the NM through another node. Promotion of an indirect route to hop=1 waits for routing-table exchange to confirm bidirectionality (see Section 4.3). A relayed beacon installs no route. It refreshes `last_seen` on the existing NM route only when the next hop of that route sent the beacon and the beacon's `hop_count + 1` is not above the hop count of the route. A beacon from any other neighbour, and a direct beacon while the route goes through another node, leave the route untouched: such a route stays alive through the routing table frames of its own next hop and times out like any other route when that next hop stops advertising the NM. The receiver can then take the route another neighbour advertises. This prevents a single forwarded beacon from installing a phantom multi-hop route through a relay, prevents a unidirectional NM beacon from displacing a working indirect path, and prevents a node from holding and advertising a route to the NM through a neighbour that has lost its own.

### 5.4 Slot Allocation

**Layout invariants** (enforced by `NetworkService::UpdateSlotTable()`):

- Phases are allocated in the fixed order
  `sync_beacon → control → data → sleep → discovery`.
- **DISCOVERY_RX slots are always placed at the tail of the superframe.**
  They host `NM_CLAIM` reception and new-node discovery; losing them breaks
  mesh recovery, so they are the highest-priority phase after active TX/RX.
- SLEEP acts as an elastic buffer between data and discovery; it shrinks
  (down to zero) before discovery is truncated.
- The NM-advertised `total_slots` in the sync beacon is lifted by
  `churn_margin_slots` (default 2, range 0–32) to absorb transient
  routing-table divergence when nodes join or leave. All peers inherit the
  enlarged size through the beacon — no wire-format change.

#### 5.4.1 Initial Allocation

New nodes request slots during the join process:

1. **Slot Request**: Include desired number of slots in JOIN_REQUEST
2. **Slot Assignment**: Network manager assigns available slots
3. **Slot Confirmation**: Node confirms slot usage in first transmission

#### 5.4.2 Dynamic Reallocation

```cpp
struct SlotRequest {
    uint8_t messageType;     // SLOT_REQUEST (0x44)
    uint16_t nodeId;         // Requesting node
    uint8_t requestedSlots;  // Number of slots needed
    uint8_t priority;        // Request priority (0-255)
    uint8_t reason;          // Reason for request
    uint8_t checksum;        // Message integrity
};
```

### 5.5 Multi-Hop Synchronization Strategy

#### 5.5.1 The Multi-Hop Synchronization Challenge

In mesh networks, nodes beyond 1-hop distance from the Network Manager cannot directly receive synchronization beacons. A robust multi-hop forwarding strategy is essential for network-wide time synchronization while avoiding message collisions.

**Problem Statement:**
- **Direct Sync Limitation**: Network Manager broadcasts sync beacon (reaches 1-hop neighbors only)
- **Collision Challenge**: Naive forwarding causes massive collisions when all 1-hop neighbors rebroadcast simultaneously
- **LoRa Collision Risk**: Multiple simultaneous transmitters result in 80-90% collision probability

#### 5.5.2 Hop-Layered Collision-Free Forwarding Solution

**Core Innovation: Sequential Hop Transmission**

The protocol uses hop-layered slot allocation where different hop distances transmit in different time slots:

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                   SYNC BEACON SLOT ALLOCATION BY HOP COUNT                  │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│  Slot    Purpose              NM (hop=0)  Node A (hop=1)  Node B (hop=2)   │
│  ────────────────────────────────────────────────────────────────────────   │
│   0   │ Original transmission    TX          RX            RX              │
│   1   │ 1-hop forwarding         RX          TX            RX              │  
│   2   │ 2-hop forwarding         RX         SLEEP          TX              │
│   3   │ 3-hop forwarding         RX         SLEEP         SLEEP            │
│  ...  │ Additional hops          ...         ...           ...             │
│   N   │ Control/Data slots      CTRL         CTRL          CTRL            │
└─────────────────────────────────────────────────────────────────────────────┘
```

**Slot Assignment Algorithm:**
```cpp
// For each sync beacon slot (0 to max_hops-1)
for (hop_layer = 0; hop_layer < max_hops; hop_layer++) {
    if (hop_layer == 0) {
        // Slot 0: Network Manager original transmission  
        if (is_network_manager) {
            slot[0] = SYNC_BEACON_TX;  // NM sends original
        } else {
            slot[0] = SYNC_BEACON_RX;  // Others receive
        }
    } else if (is_network_manager) {
        // The manager listens for a beacon of another manager of its
        // network (Section 5.9.1)
        slot[hop_layer] = SYNC_BEACON_RX;
    } else {
        // Slots 1+: Hop-layered forwarding
        if (my_hop_distance == hop_layer) {
            slot[hop_layer] = SYNC_BEACON_TX;  // Forward from previous hop
        } else if (my_hop_distance == hop_layer + 1) {
            slot[hop_layer] = SYNC_BEACON_RX;  // Receive for next hop
        } else {
            slot[hop_layer] = SLEEP;  // Sleep if not relevant
        }
    }
}
```

**Benefits:**
- **Zero inter-hop collisions**: Different hops transmit in different slots
- **Controlled same-hop collisions**: LoRa's capture effect handles simultaneous same-hop forwards
- **Predictable timing**: Each hop knows when to forward based on distance from Network Manager

> **`my_hop_distance`**: The hop count of the node's active route to the Network Manager. A node without an active route (it has just joined through a sponsor, or its route timed out and it waits for another) takes the `hop_count` of the sync beacon it follows plus one, so it listens in the slot that beacon is sent in and forwards in the next. The value follows every accepted beacon. Only a node that has no active route and has accepted no beacon since it last reset its network state falls back to the hop count of an inactive entry of the manager, and to 1 without one. The same distance scales the election listen window (Section 5.9).

> **Forwarding eligibility**: While slot assignment uses strict hop-layer matching (TX only in `my_hop_distance` slot), forwarding eligibility is broader: a node forwards any received sync beacon where `beacon_hop_count < max_hops`. The rate limiter (one beacon per superframe/2) ensures only the first-heard beacon is processed, making hop-layer filtering unnecessary and supporting mobile nodes whose routing-table distance may be stale. The forwarded beacon's hop count is set to `beacon_hop_count + 1`, reflecting the actual number of hops traveled.

#### 5.5.3 Intra-Slot Collision Mitigation (Subslot Scheduling)

While Section 5.5.2 eliminates inter-hop collisions by assigning different hops to different slots, nodes at the **same hop distance** still transmit in the same slot. This section describes the deterministic subslot division mechanism that mitigates collisions among same-hop forwarders and among discovering nodes.

**Affected Slot Types:**
- `SYNC_BEACON_TX` — Multiple same-hop nodes forwarding sync beacons
- `DISCOVERY_TX` — Multiple discovering nodes transmitting discovery messages
- `DISCOVERY_RX` — Also transmits queued discovery messages as fallback; this is the primary delivery mechanism for sponsor-forwarded join requests and responses

**Subslot Division Model:**

Each slot is divided into `N` subslots. Each node is deterministically assigned to one subslot based on a node-specific identifier.

```
|--- Slot Duration (e.g., 1000ms) ----------------------------------------|
|Guard|Subslot0_TX|Guard|Subslot1_TX|...|Guard|SubslotN-1_TX|  RX_Tail    |
```

**Configuration Parameters** (`SubslotConfig`):

| Parameter | Default | Description |
|-----------|---------|-------------|
| `num_subslots` | 5 | Number of subslots per slot |
| `guard_time_ms` | 50 ms | Guard time before each subslot TX window (configurable) |
| `strategy` | Slot-dependent | `ADDRESS_HASH`, `ADDRESS_MODULO`, or `RANDOM` |

**Timing Formulas:**
```
total_guard     = num_subslots × guard_time_ms
available_tx    = slot_duration - total_guard
tx_window       = available_tx / num_subslots
subslot_duration = guard_time_ms + tx_window
tx_start_offset(i) = i × subslot_duration + guard_time_ms
```

**Example** (slot_duration=1000ms, num_subslots=5, guard=10ms):
```
total_guard     = 50 ms
available_tx    = 950 ms
tx_window       = 190 ms
subslot_duration = 200 ms

Subslot 0: TX at [10, 200) ms
Subslot 1: TX at [210, 400) ms
Subslot 2: TX at [410, 600) ms
Subslot 3: TX at [610, 800) ms
Subslot 4: TX at [810, 1000) ms
```

**Message-Sized Subslots:**

When the time-on-air of the message is known, the node uses the largest subslot count `n ≤ num_subslots` whose `tx_window` is at least that time-on-air, and takes its subslot as `identifier % n`. A transmission then ends before the guard of the next subslot. If no count gives a large enough window, a single subslot is used and the message is sent after one guard time.

All senders of a slot must divide it the same way, so the count is taken from one reference frame per slot type and not from each sender's own message: the sync beacon in `SYNC_BEACON_TX` slots, and the JOIN_REQUEST, the frame that contends for the slot, in `DISCOVERY_TX` and `DISCOVERY_RX` slots. A sender whose message is longer than the `tx_window` (a JOIN_RESPONSE at some radio settings) uses only the leading subslots in which the message still ends, with the receiver's processing margin, inside the slot.

**Assignment Strategies:**

| Strategy | Formula | When Used |
|----------|---------|-----------|
| `ADDRESS_HASH` | `subslot = mix(node_address, superframe_counter) % N` | Sync beacon forwarding (default), inside the position group of the forwarder (see "Sync positions of a hop layer" below) |
| `ADDRESS_MODULO` | `subslot = node_address % N` | Available for a fixed per-node place. For sync beacons it fixes the place inside the position group. Not used by default |
| `RANDOM` | `subslot = random() % N` | Discovery TX (default). A sync beacon forwarder takes one position per superframe, so for sync beacons this strategy acts as `ADDRESS_HASH` — Slotted ALOHA approach; caller provides a hardware-generated random value via `RTOS::GetRandom()`, so each attempt picks a different subslot, resolving collisions probabilistically |

**Radio State Behavior During Subslotted Slots:**

1. At slot start: radio is set to `kReceive` immediately (catch transmissions from earlier subslots)
2. At `tx_start_offset`: node transmits its message
3. After TX completes: radio returns to `kReceive` (not `kSleep`)
4. After any RX event: radio stays in `kReceive` (not `kSleep`)
5. At slot transition: `in_subslotted_slot` flag resets, normal sleep behavior resumes

**Sequence for a hop-1 SYNC_BEACON_TX Slot (two forwarders, ADDRESS_HASH):**
```
Time    NodeA (hash → subslot 1)    NodeB (hash → subslot 2)    Hop-2 nodes
─────   ────────────────────────    ────────────────────────    ───────────
0ms     RX (listen)                 RX (listen)                 RX (listen)
210ms   TX sync beacon              RX (listen)                 RX (beacon from A)
400ms   RX (done TX)                RX (guard for subslot 2)    RX (listen)
410ms   RX (listen)                 TX sync beacon              RX (beacon from B)
600ms   RX (listen)                 RX (done TX)                RX (listen)
1000ms  Slot transition             Slot transition             Slot transition
```

**Sync positions of a hop layer:**

Two forwarders of one hop layer that are heard equally well by a node behind them destroy each other's beacon whenever they send at the same time. A member widens its listening after 2 missed beacons, listens in every sleep slot after 3 (Section 5.9) and leaves the network after 5 (Section 2.2, `NORMAL_OPERATION`), so two forwarders must not send at the same time for many superframes in a row. The rule below bounds that run for every pair of members, with any number of subslots.

A hop layer has `S` sync slots of `N` subslots each, `S × N` positions in all. `N` is the number of subslots that fit the beacon (see "Message-Sized Subslots"). The positions are split in `G` groups, and `S` is the smallest number of slots that gives every group a position:

| `max_network_nodes` | Groups `G` | Longest shared run | `superframe_counter` values | `S` with 1 subslot | `S` with 2 subslots | `S` with 3 subslots | `S` with 4 or more |
|---------------------|------------|--------------------|-----------------------------|--------------------|---------------------|---------------------|--------------------|
| up to 27 | 3 | 2 | 234 | 3 | 2 | 1 | 1 |
| 28 to 81 | 3 | 3 | 240 | 3 | 2 | 1 | 1 |
| 82 to 255 | 4 | 3 | 240 | 4 | 2 | 2 | 1 |

The sync band has `1 + max_hops × S` slots: slot 0 for the manager, then `S` slots per hop layer. A node of hop distance `h` transmits in the slots `1 + (h - 1) × S` to `h × S` and listens in the `S` slots of the layer before it.

In every superframe a forwarder takes one position:

1. **Group.** The group comes from the forwarder's `control_slot_index` and the `superframe_counter` of the beacon it forwards (Section 3.2.4). Both are the same on every node that looks at them, and no two members hold the same index. The index is written in digits and multiplied, digit by digit, with the state of a maximal linear recurring sequence at step `superframe_counter`. The state starts at `(1, 0, 0, 0)` and is multiplied by `x` once per step.
   - Up to 27 nodes: 3 digits of base 3 of the index modulo 27, sequence `x³ = x + 2` modulo 3 (period 26). The group is the sum modulo 3.
   - 28 to 81 nodes: 4 digits of base 3 of the index modulo 81, sequence `x⁴ = 2x + 1` modulo 3 (period 80).
   - Above 81 nodes: the group has two bits, one from the high 4 bits of the index and one from the low 4 bits, both with the sequence `x⁴ = x + 1` modulo 2 (period 15).
2. **Position inside the group.** Group `g` owns the positions `p` with `p × G / (S × N) = g` (integer division). The forwarder takes position `first + mix(node_address, superframe_counter) % count` of them. Position `p` is subslot `p % N` of sync slot `p / N` of the layer.

Two forwarders in different groups never send at the same time. Two different indices are in the same group for at most 2 superframes in a row with the degree 3 sequence and 3 with a degree 4 sequence: a sequence of degree `d` shows `d` equal digits in a row only for the index difference 0. The manager returns `superframe_counter` to 0 at a multiple of the period in use, so the bound holds across the return. Two indices share a group in 72 of 234 superframes (31 %) up to 27 nodes, in 78 of 240 (33 %) up to 81 nodes and in at most 112 of 240 above. The test `SyncBeaconPositionTest` checks every pair of indices for every row of the table over two turns of the counter.

The cost is the longer sync band. With one sync subslot (SF10 with a 51-byte packet) a layer has 3 sync slots, where it had 1. The simplest advice: set `max_network_nodes` to the real size of the network. Up to 27 nodes two equal forwarders then never push the node behind them to 3 missed beacons by themselves.

Limits. A forwarder that holds no control slot index (it lost it and has not joined again) uses the low byte of its address, and the bound does not hold for it. Every node of a network must use the same `SubslotConfig` for sync beacons and the same `max_network_nodes`. The second is part of `config_hash`, the first is not checked on the air. Three or more forwarders that a node hears equally well can still cover each other in turns: the bound is for pairs.

**Same-Hop Collision Handling:**

Forwarders of one group share its positions. `ADDRESS_HASH` reshuffles them every superframe, and two forwarders leave a shared group after at most 3 superframes. A remaining collision is resolved by LoRa's **capture effect** (the stronger signal is received, 3-6 dB advantage typical) or by the next superframe's beacon.

**Subslot Fallback:**

Before transmitting, the protocol checks whether the message's ToA fits within the assigned subslot window using `CanFitInSlot(message_size, subslot_delay)`. If the subslot offset pushes the transmission past the slot boundary, the node falls back to immediate (non-subslotted) TX. If the message still does not fit in the remaining slot time, the TX is skipped entirely.

**Validation:**

The `SubslotScheduler::ValidateConfig()` method checks feasibility:
1. Guard times must not exceed total slot duration
2. Each subslot TX window must accommodate the estimated time-on-air (ToA)
3. At higher spreading factors (SF12), packets may exceed subslot windows — the NM auto-calculates `slot_duration_ms` accordingly

### 5.6 Control Slot Allocation Strategy

Control slots are allocated using NM-assigned indices tracked in the routing table. The NM is the single authority for slot assignments:

1. **NM assigns `control_slot_index`** to each node at join time (in JOIN_RESPONSE)
2. NM tracks assignments in its routing table (`NetworkNodeRoute.control_slot_index`)
3. Re-joining nodes reuse their existing index; new nodes get the lowest available. The NM's own
   index is never handed out: a former NM rejoining an elected successor gets a new index
4. NM broadcasts `node_count` in SYNC_BEACON = max assigned index + 1
5. All nodes use `node_count` as `allocated_control_slots_`
6. Each node's CONTROL_TX slot = `sync_beacon_slots + my_control_slot_index_`
7. All other control slots are CONTROL_RX

**Key Benefits:**
- **Authoritative**: NM is the single source of truth for slot assignments
- **Conflict-Free**: Each node gets exactly one CONTROL_TX slot per superframe
- **Re-join Safe**: Re-joining nodes reuse their previous slot, preventing index inflation
- **Gap Recycling**: Departed nodes' indices are recycled for future joiners
- **Consistent**: All nodes agree on `allocated_control_slots_` via `node_count` in sync beacon

**A routing entry that times out.** The NM's routing table is both its list of members and its
table of reachable nodes, so a member that is still there can lose its entry (its routing frames
are lost, or reach the NM only over a route that expired). The index of a node removed by route
aging (Section 4.3) is held for one more node timeout, the same scaled value the removal used:

- A held index counts for `node_count` like an assigned one, so the control band keeps the slot
  and the member keeps a slot to send in. Its next routing frame, or an entry about it in a
  neighbour's routing frame, puts it back in the routing table and ends the hold.
- A held index is not given to another node. A JOIN_REQUEST of the member itself gets it back.
- At the end of the hold the index is free and the control band shrinks at the next superframe
  start.

**A member outside the control band.** A member in NORMAL_OPERATION compares its index with the
`node_count` of every sync beacon of its manager. After 3 beacons in a row with
`node_count <= my_control_slot_index_` it gives the index back, enters DISCOVERY and joins the
network of the beacon again, which gives it a new index. Its routes are kept. One or two such
beacons are ignored: a beacon can predate the slot of a node that has just joined.

### 5.7 TX Guard Time Mechanism

#### 5.7.1 Purpose and Motivation

The TX guard time mechanism addresses the fundamental challenge of RX readiness in TDMA-based mesh networks. When a node begins transmitting at the precise start of its allocated slot, other nodes may not have sufficient time to transition from sleep/idle state to active reception, resulting in lost synchronization and data packets.

**Problem Statement:**
- **RX Setup Time**: Nodes require finite time to transition from sleep to active reception
- **Clock Drift**: Small timing differences between nodes can cause missed receptions
- **Synchronization Preservation**: Lost sync beacons can cause network fragmentation
- **LoRa Radio Constraints**: SX126x/SX127x radios need setup time for frequency, spreading factor, and RX configuration

#### 5.7.2 Guard Time Implementation

**Core Concept**: TX nodes delay their transmission by a configurable guard time to ensure RX nodes are ready to receive.

```cpp
// Guard time configuration
struct GuardTimeConfig {
    uint32_t guard_time_ms;        // TX delay for RX readiness (default: 50ms)
    uint32_t transmission_delay_ms; // Calculated via get_time_on_air()
    uint32_t sync_compensation_ms;  // Timing compensation for sync beacons
};

// Implementation in slot processing
void ProcessSlotMessages(uint16_t current_slot, SlotAllocation::SlotType slot_type) {
    switch (slot_type) {
        case SlotAllocation::SlotType::SYNC_BEACON_TX:
        case SlotAllocation::SlotType::CONTROL_TX:
        case SlotAllocation::SlotType::DATA_TX:
            // Apply guard time delay before transmission
            uint32_t guard_delay = config_.guard_time_ms;
            
            // Sleep for guard time to allow RX nodes to prepare
            GetRTOS().DelayTask(guard_delay);
            
            // Proceed with transmission
            TransmitSlotMessage(current_slot, slot_type);
            break;
            
        case SlotAllocation::SlotType::SYNC_BEACON_RX:
        case SlotAllocation::SlotType::CONTROL_RX:
        case SlotAllocation::SlotType::DATA_RX:
            // RX nodes start listening immediately (no guard time)
            ReceiveSlotMessage(current_slot, slot_type);
            break;
    }
}
```

#### 5.7.3 Timing Compensation for Synchronization

**Challenge**: Guard time delays can cause timing drift in sync beacon reception, leading to network desynchronization.

**Solution**: Compensate for guard time and transmission delays when processing sync beacons.

```cpp
void ProcessSyncBeacon(const SyncBeaconHeader& sync_beacon) {
    // Calculate total delay introduced by guard time mechanism
    uint32_t guard_delay = config_.guard_time_ms;
    uint32_t transmission_delay = GetTimeOnAir(sync_beacon);
    uint32_t total_delay = guard_delay + transmission_delay;
    
    // Apply compensation to superframe synchronization
    superframe_service_->SynchronizeWith(total_delay, current_slot);
    
    // Update propagation delay for multi-hop forwarding
    if (sync_beacon.hop_count > 0) {
        uint32_t updated_delay = sync_beacon.propagation_delay_ms + total_delay;
        ForwardSyncBeacon(sync_beacon, updated_delay);
    }
}
```

#### 5.7.4 Multi-Hop Synchronization with Guard Time

**Forward Sync Beacon with Accumulated Timing**:
```cpp
void ForwardSyncBeacon(const SyncBeaconHeader& received_beacon, uint32_t slot_type) {
    // Create forwarded beacon with updated timing
    SyncBeaconHeader forward_beacon = received_beacon;
    forward_beacon.source = node_address_;
    forward_beacon.hop_count = received_beacon.hop_count + 1;
    
    // Accumulate guard time and transmission delays
    uint32_t guard_delay = config_.guard_time_ms;
    uint32_t transmission_delay = GetTimeOnAir(forward_beacon);
    forward_beacon.propagation_delay_ms = 
        received_beacon.propagation_delay_ms + guard_delay + transmission_delay;
    
    // Apply guard time before forwarding
    GetRTOS().DelayTask(guard_delay);
    
    // Forward with accumulated timing compensation
    TransmitMessage(forward_beacon);
}
```

#### 5.7.5 Configuration Guidelines

**Guard Time Selection**:
- **Minimum**: 20ms (basic radio setup time)
- **Recommended**: 50ms (reliable for most network conditions)
- **Maximum**: 100ms (high-latency environments)

**Considerations**:
- **Network Size**: Larger networks may need longer guard times
- **Clock Accuracy**: Poor clock accuracy requires longer guard times
- **Power Constraints**: Longer guard times reduce effective slot utilization
- **Latency Requirements**: Applications requiring low latency should minimize guard time

#### 5.7.6 Benefits and Trade-offs

**Benefits**:
- **Improved Synchronization**: Higher sync beacon reception success rate
- **Reduced Packet Loss**: Better RX readiness reduces data loss
- **Network Stability**: More reliable TDMA coordination
- **Adaptive Timing**: Compensates for hardware and clock variations

**Trade-offs**:
- **Reduced Slot Utilization**: Guard time reduces effective transmission time
- **Increased Latency**: Additional delay in slot processing
- **Power Consumption**: Longer active periods during guard time
- **Complexity**: Additional timing calculations and compensation logic

#### 5.7.7 Per-Message Time-on-Air Check

Before every transmission, the protocol verifies that the specific message's time-on-air fits within the remaining slot time using `CanFitInSlot()`:

```
fits = (time_in_slot + pre_tx_delay + ToA(message_size) + kRxProcessingMarginMs) <= slot_duration
```

Where:
- `time_in_slot`: current elapsed time within the slot (real-time)
- `pre_tx_delay`: pending delay before TX (guard time for non-subslotted, subslot offset for subslotted)
- `ToA(message_size)`: hardware-computed time-on-air for the actual message
- `kRxProcessingMarginMs` (20 ms): margin for the receiver to finish processing before the slot ends

**Non-subslotted TX** (CONTROL_TX, TX, SYNC_BEACON_TX for NM): the guard time is passed as `pre_tx_delay`. If the check fails, the message is not transmitted and is re-queued for the next slot attempt.

**Subslotted TX** (DISCOVERY_TX, SYNC_BEACON_TX for non-NM): if the check fails with the subslot offset, the node retries with `pre_tx_delay = 0` (immediate TX, bypassing the subslot). If it still does not fit, the message is re-queued for the next slot attempt.

**Messages that fit no slot:** in non-subslotted TX, a queued message longer than 255 bytes, or one for which the check fails even with `time_in_slot = 0`, is discarded with a warning instead of being re-queued. This covers a received frame that has to be forwarded and is too long for the slot of this network.

#### 5.7.8 Late Slot Handling

A node acts on a slot only while that slot is the current one. When the protocol task reaches a slot transition after the slot has ended (after `Pause()` and `Resume()`, or after an application callback that ran past a slot boundary), it performs the superframe-start bookkeeping carried by that transition and skips the slot's radio action. Frames queued for the skipped slot stay queued for the node's next slot of that type.

#### 5.7.9 Interrupt-Driven Transmit

A transmission has three steps, and the protocol task does not wait for the time on air. This is the mode in use when the radio reports that it can end a transmission by interrupt (`IRadio::SupportsStartSend()`): the SX1276, SX1278, SX1262 and SX1268 modules do, with the interrupt line that also reports a received frame. With a radio that cannot, or with `setInterruptDrivenTransmit(false)`, a transmission is one blocking radio call: the protocol task waits in it for the time on air, then puts the radio in receive or sleep. `setInterruptDrivenTransmit(true)` forces the three steps whatever the radio reports. The mode is chosen when the protocol starts. The frames on the air are the same in both.

1. **Start.** One guard time after the slot start, counted from the slot start, the protocol task hands the frame to the radio and returns. The radio state is "transmit". The blocking transmit starts its frame at the same instant: in both modes the time the slot handler has already used (a wake-up callback, for example) is part of the guard time and is not added to it. When more than the guard time has passed the frame starts at once, if it still fits the slot.
2. **End.** The radio raises its interrupt when the frame has left (DIO0 on SX127x, DIO1 on SX126x). The radio task reads the "sent" flag, puts the radio in standby and delivers a "transmitted" event to the protocol task, which sets the radio to receive in a listening slot and to sleep otherwise.
3. **Timeout.** If no interrupt comes within `ToA(frame) + 100 ms` (milliseconds, converted to RTOS ticks and rounded up), the radio task ends the transmission in the same way, counts it and delivers a "transmit timeout" event.

Rules while a frame is in the air:
- A second frame is refused by the radio. A transmit turn of the node that comes meanwhile is passed and its frame stays queued for the node's next slot of that type. In a slot with subslots the turn is passed only when the frame in the air, by its time on air, ends at the start of the node's subslot or later.
- Receive or sleep asked for by a slot change is remembered and applied when the frame has left. The frame is not cut short.
- The MCU does not enter light or deep sleep.

**Times written into frames.** The sync beacon writes its time since the superframe start just before the frame is handed to the radio, at the same point in both modes, so a receiver computes the same superframe start from it. The send time of a reliable message (`send_timestamp`) is the time at which the attempt is built, not the time it goes on the air. A retransmission is built by the protocol task at its first pass after the retransmission timer is due, and the task makes a pass at least every 100 ms and whenever it is woken. The end of a transmission wakes it in the interrupt-driven mode, and the return of the radio call does in the blocking mode, so the same retransmission can carry a send time that differs by up to 100 ms between the two modes while it leaves in the same slot. The round-trip estimate, which is the only use of that time besides the ordering of a stream, already contains the wait for the slot.

The per-message check of §5.7.7 is unchanged, so a frame that starts on time ends before its slot does. A frame is in the air at a slot change only when it started late or when the radio did not report its end.

**Not done: loading the frame before the slot.** RadioLib 7.7.1 can write the frame into the radio in standby (`stageMode`) and start it later with one command (`launchMode`), on SX127x and on SX126x. This would move the SPI transfer of the frame out of the start of the slot. It is left out because the sync beacon writes its own send time into the frame just before it is sent, so a frame loaded early would carry a time that is no longer true, and because the radio must stay in standby between the two steps (the frame is lost in sleep).

### 5.8 Power-Aware Slot Allocation

#### 5.8.1 Slot Types and Power States

| Slot Type | Purpose | Power State |
|-----------|---------|-------------|
| TX | Transmit data/control messages | Active (High Power) |
| RX | Receive data/control messages | Active (Medium Power) |
| SYNC_BEACON_TX | Transmit beacon synchronization | Active (High Power) |
| SYNC_BEACON_RX | Receive beacon synchronization | Active (Medium Power) |
| CONTROL_TX | Transmit network management | Active (High Power) |
| CONTROL_RX | Receive network management | Active (Medium Power) |
| DISCOVERY_TX | Transmit discovery messages (subslotted) | Active (High Power) |
| DISCOVERY_RX | Listen for discovery; fallback TX if queued | Active (Medium Power) |
| SLEEP | Radio power down | Sleep (Minimal Power) |

In the RX slot types the radio is in receive mode only inside the listen windows of the slot (Section 5.8.5).

#### 5.8.2 Power-Optimized Slot Allocation Formula

For N-node network (1 manager + N-1 regular nodes):

```
Required Active Slots:
- Beacon Slots = max_hops (hop-layered forwarding)
- Control Slots = N (1 TX manager + N-1 RX nodes)
- Data Slots = min(N × default_data_slots, max_data_slots)
- Discovery Slots = min(5, max(2, ceil(N/3)))
- Total Active = Beacon + Control + Data + Discovery

Power-Optimized Superframe (TX-time-based, configurable):
- Target TX Duty Cycle   = configurable (default 1%, range 0.1%–100%)
- Min Sleep Fraction     = configurable (default 30%, range 0%–90%)
- NM TX Time = ToA(sync_beacon) + ToA(largest routing frame) + default_data_slots × ToA(max_packet)
- Minimum Total Slots (TX)    = ceil(NM_TX_time_ms / (slot_duration_ms × target_duty_cycle))
- Minimum Total Slots (Sleep) = ceil(total_active_slots / (1 − min_sleep_fraction))
- Superframe Size = min(max(Minimum Total Slots (TX), min_superframe_slots,
                            Minimum Total Slots (Sleep),
                            Total Active + churn_margin_slots),
                        max_superframe_slots)
- SLEEP Slots = Superframe Size − Total Active
- Actual TX Duty Cycle = NM_TX_time_ms / (Superframe Size × slot_duration_ms)
```

`NM TX Time` is what the manager can send in one superframe (`ComputeManagerTxTimeMs`). The sync
beacon is 24 bytes, 36 with a network key. The largest routing frame is the headers (13 bytes), a
full entry of 11 bytes for every other node and the tag with a network key, and never more than
the frame a node builds: `LargestRoutingFrameSize` takes the bytes for entries from
`RoutingFrameEntryBytes`, the function `NetworkService::ComputeBroadcastEntryBytes` uses to build
the frame (Section 4.6), so the plan and the sender share one size rule. A frame names a
destination once, in a full or in a shorter refresh entry, so no frame is larger. Each data slot of
the manager is counted with a packet of `max_packet_size`. The frames the manager sends in
discovery slots are not part of `NM TX Time`. With a network key the answers to members that renew
their timing proof come at a steady rate, so the plan keeps a share of the duty cycle for them
(`RenewalDutyShare`): one answer of 25 bytes per member every 6,250 slot times, the shortest time
between two renewals of an awake member, as if every member followed the manager. The superframe
is sized with `target_duty_cycle` minus that share, and the planned duty cycle of the manager
includes it. A member that sleeps on a clock with a larger error renews more often, and that is
not planned. The answers to nodes that join and the claim of an election are not planned either:
every node counts what it sends and holds these frames back when they do not fit its limit
(Section 9.5). The partition heal adds no frame. A forwarder sends the same three kinds of frame (a beacon of the same size, one
routing frame, its data slots), so the figure holds for every node.

The TX-only metric ensures slot count scales with *transmit* time rather than total active slots,
giving a physically meaningful duty cycle independent of how many nodes are listening. The
`min_sleep_fraction` parameter guarantees a minimum sleep budget even in large dense networks
where the TX-based formula alone might produce zero sleep slots. Example:

```cpp
LoRaMeshProtocolConfig config;
config.setTargetDutyCycle(0.01f);   // 1% TX duty cycle (default)
// Valid range: 0.001f (0.1%) to 1.0f (100%)
config.setMinSleepFraction(0.30f);  // ≥30% of superframe as sleep (default)
// Valid range: 0.0f (no minimum) to 0.9f (90% sleep)
```

#### 5.8.3 Application Power Management Callbacks

The protocol provides callback hooks allowing applications to implement device-specific power management during SLEEP slots. This enables optimal power consumption without adding hardware dependencies to the core library.

##### Power State Transitions

```mermaid
stateDiagram-v2
    [*] --> ACTIVE: System Start
    ACTIVE --> LIGHT_SLEEP: SLEEP slot (with callback)
    LIGHT_SLEEP --> ACTIVE: Active slot (TX/RX/etc.)
    ACTIVE --> DEEP_SLEEP: Long SLEEP run (deep-sleep policy, members)
    DEEP_SLEEP --> ACTIVE: Reboot, membership resumed

    note right of ACTIVE: Radio active, peripherals enabled
    note right of LIGHT_SLEEP: Radio sleep, peripherals controlled by app
```

##### Callback Invocation Points

| Transition | Callback | When Invoked |
|------------|----------|--------------|
| Active → Sleep | `PrepareSleepCallback` | First slot of a run of SLEEP slots |
| Sleep → Active | `WakeUpCallback` | Beginning of any active slot |

##### PrepareSleepCallback

Invoked once per run of consecutive SLEEP slots (SLEEP slots also appear inside the sync and data bands, so a superframe can have several runs). If allowed, the MCU light-sleeps through the whole run; the radio sleeps in every SLEEP slot. With `T` the time until the next active slot, the MCU wakes `wake_up_guard_ms` (default 20 ms) plus the sleep-clock allowance `⌈T × ppm / 10⁶⌉` before that slot, where `ppm` is the `DeepSleepPolicy`'s `calibrated_drift_ppm` once the light-sleep clock is calibrated and `clock_drift_ppm` before (Section 5.8.4; the policy's defaults apply without deep sleep). Receives a `SleepContext` with:
- `requested_state`: The target power state (LIGHT_SLEEP, or DEEP_SLEEP with a deep-sleep policy; after a DEEP_SLEEP veto the node may ask again for LIGHT_SLEEP)
- `sleep_duration_ms`: Time until the next non-SLEEP slot minus the wake-up guard and the sleep-clock allowance
- `current_slot`: First slot of the sleep
- `has_pending_messages`: Whether TX queue has messages

Runs not longer than the wake margin plus 10 ms only put the radio to sleep. On ESP32 the protocol's clock is `esp_timer` time, which the RTC sleep clock advances through light sleep, and the superframe timer recomputes its next slot boundary after every wake-up; a slot that began before it did so is handled late rather than skipped.

The FreeRTOS tick count stands still during the light sleep and the protocol does not advance it afterwards. Tick-based waits of the application (`vTaskDelay()`, timeouts of queue and notification waits, software timers) therefore count awake time only. The application takes its deadlines from `esp_timer_get_time()` and waits for them in short tick steps (see `examples/battery_optimized_example`).

The light sleep is timed by the RC sleep clock, which runs at another rate in light sleep than in deep sleep; each kind has its own calibration (Section 5.8.4). The node asks for the light sleep scaled by the learned light-sleep error and, after waking, removes that error from its clock. A clock correction that moves the clock back into a slot already handled neither repeats the slot nor starts a new superframe.

##### Sleep Holds

The MCU does not sleep, light or deep, while the node or a join it relays is not yet stable. The radio still sleeps in SLEEP slots; the clock keeps running on the crystal.

| Hold | Ends |
|------|------|
| The node has not joined (any state other than NORMAL_OPERATION or NETWORK_MANAGER) | On joining |
| Settling after joining | After sync beacons in 3 consecutive superframes; a missed beacon restarts the count. A resumed member is already settled |
| A member forwarded a JOIN_REQUEST (as sponsor or on the path) or a JOIN_RESPONSE | When the joiner has an active route, or at the end of the next superframe |
| A network manager has a pending join or a queued JOIN_RESPONSE | When the response is sent |

Returns a `SleepResult`:
- `allow_sleep`: If false, radio sleeps but device state remains ACTIVE
- `max_sleep_duration_ms`: Maximum allowed sleep (reserved for future use)

##### WakeUpCallback

Invoked when transitioning from a SLEEP slot to any active slot (TX, RX, CONTROL_*, SYNC_*, DISCOVERY_*). Receives the previous power state to allow appropriate restoration. A deep sleep ends with a reboot instead, so it is never followed by this callback.

##### Usage Example

```cpp
auto mesher = LoraMesher::Builder()
    .withLoRaMeshProtocol()
    .withPrepareSleepCallback([](const power::SleepContext& ctx) {
        // Only sleep if duration is worthwhile
        if (ctx.sleep_duration_ms < 50) {
            return power::SleepResult{false};  // Too short, stay active
        }

        // Disable peripherals for power saving
        GPS::disable();
        Sensors::powerDown();

        return power::SleepResult{true};  // Allow sleep
    })
    .withWakeUpCallback([](power::PowerState previous) {
        // Restore peripherals
        GPS::enable();
        Sensors::powerUp();
    })
    .Build();
```

##### Timing Considerations

- Callbacks execute in protocol task context
- Keep callback execution time minimal (< 5ms recommended)
- Long operations may cause slot timing issues
- Sleep veto still allows radio sleep for power saving

#### 5.8.4 Member Deep Sleep

With a `DeepSleepPolicy` (`LoRaMeshProtocolConfig::setDeepSleepPolicy()`,
`LoraMesher::Builder::withDeepSleep()`), a member deep-sleeps through a SLEEP run and, after the
reboot, resumes its membership without discovery or joining. Network managers never deep-sleep.
Deep sleep needs a state store that allows a write before every sleep (`RtcStateStore`); with
another store, or none, the node logs a warning and only light-sleeps.

| Field | Default | Meaning |
|-------|---------|---------|
| `min_sleep_ms` | 30 000 | Shortest deep sleep; shorter runs light-sleep (Section 5.8.3) |
| `boot_time_ms` | 1 200 | Time from the wake-up to the protocol running (at most 60 000) |
| `clock_drift_ppm` | 10 000 | Worst-case error of an uncalibrated sleep clock (light and deep sleep) |
| `calibrated_drift_ppm` | 3 000 | Worst-case error left once the sleep clock is calibrated |

**Entering.** At a SLEEP slot the node takes the next active slot `S`, the time `T` until it
starts, and the wake margin `M = boot_time_ms + wake_up_guard_ms + ⌈T × ppm / 10⁶⌉`, where `ppm`
is `calibrated_drift_ppm` once the deep-sleep clock is calibrated (below) and `clock_drift_ppm`
before. It deep-sleeps for `T − M` when `T − M ≥ min_sleep_ms` and:
- from `S` to its next SYNC_BEACON_RX slot it has no TX, CONTROL_TX, SYNC_BEACON_TX or
  DISCOVERY_TX slot, since a resumed node does not transmit before a beacon (in practice, the run
  that ends at the discovery band before the beacon);
- it is a member in NORMAL_OPERATION that received a sync beacon in the current superframe
  and has not missed one. A beacon up to half a superframe before the node's own superframe
  start belongs to the superframe that starts: a schedule slightly behind the network's hears
  each beacon just before its own start;
- its TX queue is empty;
- no sleep hold applies (Section 5.8.3).

A reliable message that waits for its acknowledgement and an open group acknowledgement window do
not keep the node awake. They are saved in the snapshot and continue after the wake-up (below).

It encodes a resume snapshot, asks the `PrepareSleepCallback` with `requested_state = DEEP_SLEEP`
(after a veto it may light-sleep instead), saves the snapshot and arms the wake-up timer for
`T − M` scaled by the learned clock error. If the application queued a message meanwhile, it erases
the snapshot and stays up.

**Resume snapshot.** Little-endian, magic `"LMR1"`, format version 8, protected by a CRC-32, and
embedding the warm-restart snapshot (Section 6.5.1):

| Part | Size (bytes) |
|------|--------------|
| Magic, version, length of the embedded snapshot | 6 |
| Warm-restart snapshot | 22 |
| Timing: protocol clock, persistent clock (8), wake deadline, superframe start, superframes completed, slot duration (4 each), slot count (2) | 30 |
| Membership: manager (2), beacon slot count (2), beacon node count, control slot, data slots, routing-table version (1 each), last sync, last sync beacon, last route cleanup (4 each), light-sleep and deep-sleep clock errors (4, signed ppm) each followed by its sample count (1), schedule offset at the last beacon (2, signed ms) | 32 |
| Reliable group stream: started, next sequence | 2 |
| Slot table: count (2); number (2), type (1), target (2) per slot, in slot order from slot 0; control slots (1), discovery slots (2), rebuild pending (1) | 6 + 5 per slot |
| Routes: count (1); 23 per route, 21 for a destination that is its own next hop, plus 33 of link statistics and 8 of round-trip time when they hold data | 1 + 21 to 64 per route |
| Reliable unicast sequence streams: count (1); destination (2), next sequence (1) | 1 + 3 per stream |
| Delivered reliable messages: count (1); source (2), kind (1), highest sequence (1), bitmap (4), last send timestamp (4), stream epoch of the sender (1) | 1 + 13 per stream |
| Duplicate cache: count (1); source (2), sequence (1), tick count when recorded (4), oldest first. Entries past their lifetime are not saved | 1 + 7 per entry |
| Open reliable messages: count (1). Per message: destination (2), sequence (1), flags (1), retries left, retries allowed, attempts not queued in a row and their limit (1 each), first timeout, current timeout, timeout bound, requeue delay and next deadline (4 each), payload length (1), payload. A group message adds its window deadline (4), responder count (1) and responders (2 each) | 1 + 29 + payload per message, plus 5 + 2 per responder for a group message |
| CRC-32 of all previous bytes | 4 |

Flag bit 0 of an open reliable message is exponential backoff, bit 1 an attempt that could not be
queued and waits to be repeated, bit 2 that this attempt is a retransmission.

A member with a few neighbours saves about 300 bytes. With no reliable message open, the largest
snapshot of a member is `747 + 5 × S + 67 × N` bytes (`ResumeSnapshotCodec::WorstCaseSize`), for a
superframe of `S` slots and `N` nodes that each have a route with link statistics and round-trip
time and a sequence stream, with the delivery-stream and duplicate caches full. The slot table is
saved whole, SLEEP slots included. In the 4 096 bytes of an `RtcStateStore` that is 42 nodes at 100
slots, 33 at 223 slots and 11 at 512 slots. 50 nodes with the 156 active slots of their one-hop
network already take 4 877 bytes. `Configure` computes the size for `max_network_nodes` and
`max_superframe_slots` when deep sleep is enabled, compares it with `IStateStore::Capacity()` and
logs a warning with both sizes and the number of nodes that always fits
(`LoRaMeshProtocol::CheckResumeStateCapacity`). The check does not refuse the configuration: a
smaller network than the configured limit still fits and deep-sleeps.
An open reliable message with a 20-byte payload adds 49 bytes.
Eight unicast messages of 239 bytes, the most a node can have open, add 2 144 bytes. A group
window with all 254 responders adds up to 788 bytes. When the store refuses a snapshot because it
is too large, the node does not deep-sleep in that SLEEP run and keeps its state. A snapshot that
is truncated, fails the CRC, has another magic or version, or is inconsistent is rejected and the
node starts cold. Inconsistent includes a control slot index of 0 or `0xFF` and a slot table with
more slots than the saved superframe, or with more slots than the superframe size the node holds
from its last sync beacon (unless the table waits for its rebuild or the node holds no size). A snapshot with a control slot index at or above
`max_network_nodes`, or with more routes than `max_network_nodes`, does not fit the node that
reads it: it is rejected as a whole and the node starts cold.

**Waking.** `Start()` reads the store once. From the persistent clock (`esp_rtc_get_time_us()` on
ESP32) it takes the time slept, corrected by the learned clock error. If the node wakes at most
one superframe after its planned wake deadline, it:
1. continues the protocol clock from the saved value plus the time slept, so every saved timestamp
   keeps its meaning;
2. restores the routes with their link statistics, the membership, the sequence streams, the
   delivered-message windows, the duplicate cache and the slot table as it was (a pending rebuild
   runs at the next sync beacon);
3. moves the saved superframe start forward by whole superframes to the present and resumes the
   schedule at the next slot boundary, in NORMAL_OPERATION;
4. tracks the open reliable messages again, each with its retry budget, timeout, deadline and
   responders. It transmits nothing for them at this point.

Otherwise it applies the embedded warm-restart snapshot and rejoins (Section 6.5.2). It then
reports each open reliable message as failed and each open group window as closed with the
responders it had. A node that starts cold from a rejected snapshot reports nothing.

**Reliable messages across a sleep.** The deadlines of an open message are protocol clock values,
and the protocol clock continues across the sleep, so they keep their meaning. An acknowledgement
arrives in one of the node's RX slots, for which the node is awake, and is matched by destination
and sequence as usual. Its round-trip time is taken on the continued clock and includes the error
the sleep clock made, at most the sleep-clock allowance of the sleeps in between. A retransmission
that came due during a sleep is queued when the node resumes and goes out in its next TX data
slot. This is the slot it would have used awake, because the node only deep-sleeps where it has no
TX slot before its next beacon. The timeout of that retransmission runs from the moment it was
queued. A message with no retries left that came due during a sleep fails when the node resumes,
and a group window that came due closes then.

**Until the first beacon** the resumed schedule is only as accurate as the sleep clock. The node
keeps its radio receiving in every slot, SLEEP slots included, and transmits nothing; once its
sleep clock is calibrated it serves the discovery band before the beacon as usual (receiving join
requests, forwarding as a sponsor). `IsReadyToSend()` returns `kInvalidState` ("Waiting for a
beacon after resuming"), so the application holds its messages. The first sync beacon in normal
operation ends this.

**Sleep clock calibration.** The RC sleep clock runs at different rates in light and in deep
sleep, so the node keeps one estimate per kind. Light and deep sleeps since the last beacon are
added up per kind. At the next beacon, the offset between the beacon's superframe and the node's
own, wrapped to the nearest superframe, minus the offset the schedule already had at the last
beacon (drifts below `guard_time / 2` are not resynchronized), is the error the sleep clock made
over that sleep time. It is a sample of the kind that slept longer; the other kind counts as
corrected by its own estimate. No sample is taken when a beacon was missed since the sleep, when
the node was awake for more than half a superframe between its last sleep and the beacon (a
resume after the beacon slot), or when less than 1 s was slept. For each kind, the first sample
after a cold start is only counted, since the clock's error right after power-on differs from its
steady state. The second sets the estimate (`error_ms × 10⁶ / slept_ms`, clamped
to ±50 000 ppm). Later samples correct half of what is left up to the fourth sample, then a
quarter, which smooths the beacon's timing noise. From three samples the clock counts as
calibrated. Both estimates are kept in the resume snapshot and survive network resets; network
managers hear no beacon and never calibrate.

Neighbours do not see the sleep: the node misses no active slot, keeps its control slot, and its
routing broadcasts keep listing its neighbours with their link qualities.

#### 5.8.5 Listen Windows

A node in a listening slot keeps its radio in receive mode only around the offsets at which a sender of that slot may start. Outside these listen windows the radio sleeps. At the close of a window the node asks the radio whether a frame is arriving (a detected preamble, a valid header, or a complete frame that is not read yet). If one is, the radio stays in receive mode until the frame has been read, or until the end of the slot when no frame is delivered. The option is on by default and is turned off with `LoRaMeshProtocolConfig::setShortListenWindow(false)`, which makes the node listen to whole slots.

**Window of a slot with one sender** (RX, CONTROL_RX, and SYNC_BEACON_RX in slot 0, where the network manager sends its beacon after one guard time):

```
open  = 0
close = guard_time + kStartLimitLatencyMs + drift + detect + kListenQueryMarginMs
detect = ceil((preamble_symbols + sync_symbols + kHeaderSymbols + kHeaderReportSymbols) × symbol_time)
drift  = ceil(kClockDriftPpm × schedule_age / 10⁶) + sleep_clock_error
```

| Constant | Value | Meaning |
|----------|-------|---------|
| `kStartLimitLatencyMs` | 100 ms | Latest start of a sender after its guard time. The same constant as the start limit of authenticated mode (Section 3.4.3) |
| `kClockDriftPpm` | 100 | Allowed clock difference between a sender and a receiver (50 ppm for each against the network manager) |
| `sync_symbols` | 4.25 | Sync word and start-of-frame delimiter after the preamble (`kSyncSymbols`). 6.25 below SF7 |
| `kHeaderSymbols` | 8 | Symbols that carry the explicit header |
| `kHeaderReportSymbols` | 2 | Symbols the radio may take to report the header after its last symbol |
| `kListenQueryMarginMs` | 5 ms | Time for the query itself |
| `kSubslotStartJitterMs` | 30 ms | Latest start of a sender that waited for its subslot |

`detect` is the time from the first preamble symbol of a frame until the radio has reported its header. The query at `close` therefore comes after the radio has reported the header of a frame that started at the sender's latest start, and its answer does not depend on what the radio reports before a header.

`schedule_age` is the time since the node last heard a sync beacon. For the network manager it is the time since the start of the superframe. `sleep_clock_error` is the sum of the calibrated sleep-clock allowances (Section 5.8.3) of the MCU light sleeps the node has taken since then. It is 0 for a node whose MCU does not sleep. In authenticated mode `drift` also holds the amount by which beacons have moved the node's schedule since its last timing proof (`shift`, Section 3.4.3.1), whatever the direction: a node that followed late beacons can be that far from its senders.

With a 50 ms guard time, 125 kHz, 8 preamble symbols and a schedule that is 10 s old (`drift` = 1 ms):

| SF | Detect | Window | Slot of a 51 byte packet | Share of the slot listened to |
|----|--------|--------|--------------------------|-------------------------------|
| 7  | 23 ms  | 0 to 179 ms | 250 ms  | 72 % |
| 10 | 183 ms | 0 to 339 ms | 900 ms  | 38 % |
| 12 | 730 ms | 0 to 886 ms | 3300 ms | 27 % |

With a schedule that is 500 s old `drift` is 50 ms and the windows close 50 ms later.

**Window of a subslotted slot** (SYNC_BEACON_RX after slot 0, SYNC_BEACON_TX of a forwarder, DISCOVERY_RX): one window per subslot start of the slot's layout (Section 5.5.3), for the frame the layout is sized for: the sync beacon, or the largest join frame. Both are longer in authenticated mode, and the layout and the windows use the longer size there. A layer has several sync slots (Section 5.5.3). A node listens through the windows of every sync slot of the layer before it, because the forwarder of a beacon uses one of them in each superframe.

```
open  = subslot_start − drift − side − kListenQueryMarginMs
close = subslot_start + late + drift + side + detect + kListenQueryMarginMs
late  = kStartLimitLatencyMs for the first subslot, kSubslotStartJitterMs for the others
side  = guard_time in DISCOVERY_RX (a joining node took its timing from one beacon), 0 otherwise
```

The first window opens at the start of the slot. Windows that touch are joined. A forwarder in its SYNC_BEACON_TX slot listens through the windows before and after its own transmission.

**Whole-slot listening.** The node listens to the whole slot when any of these holds:

- The option is off.
- The radio cannot tell whether a frame is arriving. The node finds this out at its first window and stays with whole slots.
- The node has not heard a sync beacon since it joined, missed the sync beacon of the last superframe, waits for a beacon after a deep-sleep resume, or has widened its beacon listening (Section 5.9).
- `drift` is larger than the guard time. With the default sleep-clock allowance of a calibrated clock this is the case after more than 16 s of MCU light sleep, until the next sync beacon.
- The MCU has light-slept since the last sync beacon (for the network manager, since the start of the superframe) on a light-sleep clock that is not calibrated. The network manager never calibrates (Section 5.8.4).
- The windows of the slot leave less than `kRxProcessingMarginMs` of the slot to sleep in. This is the case for the discovery slot at SF7 with the default five subslots.
- The node is not in NORMAL_OPERATION or NETWORK_MANAGER state.
- The node is in an open superframe (Section 5.9.1). This holds for every listening slot of that superframe.
- The node is the network manager and the slot is a sync slot after slot 0. A beacon forwarded there under another manager of its network follows the time of that manager.

**Sender rule.** With the option on, a sender does not start a frame later than its receivers wait for it. In a slot with one sender, a frame that would start more than one guard time and `kStartLimitLatencyMs` into the slot is not transmitted and keeps its place in the queue for the node's next slot of that type. This is the start limit of authenticated mode (Section 3.4.3), applied to every guarded slot type and with or without a network key. The node logs `TX skip: N ms into the slot, limit N ms`. In a subslotted slot, a frame that would start more than `kSubslotStartJitterMs` after its subslot start (or `kStartLimitLatencyMs` after the first one) stays queued in the same way, and the node logs `TX skip: in_slot=N is past the latest start N of the listen window`. A frame that waits for another reason (the duty cycle limit, a frame of the slot before that is still on the air, the check before every transmission in Section 5.7.7) was not started and changes nothing for its receivers. With the option on and a schedule confirmed as above, the radio of a node also sleeps in its own TX and CONTROL_TX slots until it transmits.

In authenticated mode a node with windows does not hear a frame that starts after its window, so the start limit of the receiver (Section 3.4.3) and its counter `rx_late_start` see only frames that start inside a window, or in a slot the node listens to as a whole.

A transmission returns to the protocol while the frame is on the air. The node keeps the windows of the slot waiting until the radio reports the end of the frame, also when the frame started in the slot before.

**Seen on boards.** 16 boards (SX1276, SF10, 125 kHz, 900 ms slots, authenticated mode) ran 4 hours with listen windows and 3 hours with whole slots on the same day. Delivery was 99.5 % in both runs, no board fell back to whole slots, and the largest transmit start was 72 ms into the slot against a limit of 150 ms. No sender started in the last third of its allowed range in these runs, so that case is covered by tests on the host only. The radio energy figures of listen windows are calculated, not measured.

All nodes of a network use the same guard time, spreading factor, bandwidth and preamble length, so sender and receiver compute the same windows. The option is set per node. A node with the option off, or with a radio that cannot answer the query, hears every frame of a network whose other nodes use windows. It does not apply the sender rule, so a frame it starts after the window of its receivers is lost to the nodes that use windows.

### 5.9 Network Manager Election Sequence

Implemented. When a node misses `kExpandListeningThreshold` (2) consecutive sync beacons, all sync beacon SLEEP and TX slots are temporarily converted to SYNC_BEACON_RX. This allows the node to hear beacons from any hop layer, recovering from cases where a hop-distance change left the slot table with wrong RX assignments (e.g., a node heard the NM directly, updated to hop=1, then lost the direct link). Normal slot allocation is restored when the next beacon is accepted: a member that widened its listening rebuilds its slot table at that beacon.

A beacon of a superframe whose length the member does not hold falls outside its sync slots, so two cases listen wider. The slots concerned are the sync slots and every slot the member would sleep in, turned to SYNC_BEACON_RX until the next accepted beacon:

| Member | Listens in every slot it would sleep in |
|---|---|
| Has heard no sync beacon since its join was accepted | From the first missed beacon. Its own join can add a control slot and a sync slot, and it learns the new `total_slots` only from a beacon |
| Any other member | From `kListenEverywhereThreshold` (3) consecutive missed beacons |

The member keeps its own TX slots meanwhile. The cost is receive time: at most one superframe for a joiner whose first beacon is lost, and two superframes before FAULT_RECOVERY for a member that lost its network.

If the missed-beacon counter reaches `kMaxNoReceivedSyncBeacons` (5) the node enters FAULT_RECOVERY and starts a weighted staggered-backoff timer. A beacon counts as missed when its superframe has ended without it: at each superframe start the counter is incremented if the superframe that just ended brought no beacon, and it is cleared when a beacon is processed. A beacon that arrives up to half a superframe before the node's own superframe start belongs to the superframe that starts. The counter therefore reads 2 after two consecutive missed beacons (the listening expansion above, which then covers the next three superframes) and 5 after five. The node enters FAULT_RECOVERY at the start of the sixth superframe after the last beacon it heard, and the election backoff starts then:

```
listen_window  = max(kElectionListenWindowMs (5 000 ms),
                     superframe_duration × (kElectionListenSuperframes (2)
                       + kElectionListenSuperframesPerHop (4) × (hops_to_nm − 1)))
election_delay = listen_window                                  // anti-flap window
               + role_bonus   (0 for NETWORK_MANAGER role, else kElectionListenWindowMs)
               + addr_bonus   (kElectionListenWindowMs × (addr & 0xFF) / 256)
               + jitter       (0 – kElectionListenWindowMs/2 ms, random)
```

The listen window spans several superframes of the lost network, so a network manager that only
reset (OTA update, reboot) is heard again before a successor is elected. Nodes further from the
manager wait four superframes more per extra hop, because each relay on the path has to rejoin
before it forwards the manager's beacons again.

`NODE_ONLY` nodes never enter election (`election_delay = 0` = disabled).

**While the timer runs**, the slot table is all DISCOVERY_RX (`SetDiscoverySlots()`), so the node
hears an NM_CLAIM sent in any slot.

**When the timer expires** (checked at the exact deadline, not at the next superframe start):
1. Queues NM_CLAIM in DISCOVERY_TX; transmitted in the next slot via DISCOVERY_RX fallback
2. Transitions to NM_ELECTION and waits `2 × slot_duration` for counter-claims

**On receiving NM_CLAIM** (in FAULT_RECOVERY or NM_ELECTION):
- If the claimant outranks us → surrender: cancel backoff, enter DISCOVERY and join the winner
- If we outrank the claimant while our backoff still runs (FAULT_RECOVERY) → claim
  immediately (queue our NM_CLAIM and enter NM_ELECTION), so the weaker claimant surrenders within
  its election window instead of both nodes creating the network
- Otherwise ignore

**On receiving NM_CLAIM** (in NETWORK_MANAGER):
- If the claim carries a non-zero `network_id` different from ours → ignore (§6.1.3): an election in
  a neighbouring network neither removes this manager nor is answered
- Else if the claimant outranks us → yield: stop the beacons, enter DISCOVERY and join the winner
- Otherwise answer with our own NM_CLAIM

A claimant outranks a node when its `election_priority` is lower, or when both priorities are equal
and the claimant's 16-bit address (the NM_CLAIM source) is lower. Two different nodes never tie, so
of two nodes that hear each other's claim exactly one yields. A node in NETWORK_MANAGER state
applies the same order to every claim it does not ignore.

**On receiving a SYNC_BEACON** (in NETWORK_MANAGER):
- If the beacon carries a non-zero `network_id` different from ours → ignore (§6.1.3)
- Else if it names this node as network manager → ignore: it is a forwarded copy of our own beacon
- Else another node manages the same network. This happens when two claimants of one election did
  not hear each other's NM_CLAIM, and when a network split in two halves and the half without the
  manager elected one. The two managers are ordered by Section 5.9.1 and each of them computes the
  same result from the other's beacon, direct or forwarded. If the other manager stays → yield:
  stop the beacons, clear pending joins, and join that manager with this beacon (DISCOVERY and
  JOINING in one step). If the join does not complete, the node keeps listening through the
  surrender windows of Section 2.2 before it may manage a network again. If this node stays → keep
  the network and send nothing: the other manager yields when it hears one of our beacons.

**On receiving a SYNC_BEACON** (in NORMAL_OPERATION) that carries the node's `network_id` and names
another manager than the one the node follows:
- A control slot index is valid only under the manager that granted it. Two managers of one network
  hand out indices independently, so the same index can be held under each of them.
- If the node's own manager stays by the order of Section 5.9.1, applied to the last beacon the
  node accepted from its manager and the beacon heard, and the node has missed fewer than 2
  consecutive beacons of its own manager → ignore the beacon. The other manager is the one that
  yields.
- Else the member changes manager: it gives back its control slot index (`0xFF`), keeps its routes,
  and joins the beacon's manager with this beacon (DISCOVERY and JOINING in one step, Section 6.3).
  It holds no control or data transmit slot until the JOIN_RESPONSE grants it an index. The manager
  returns the index it has on record for the node unless another node holds it.
- All members of a manager change in the same superframe and a manager admits 3 joins per
  superframe, so the first JOIN_REQUEST waits a random number of superframes in
  `[0, min(8, ceil(node_count / 3)))`, with `node_count` taken from the last beacon of the old
  manager. Retries follow the backoff of Section 6.3.
- A forwarded beacon carries the manager of the original, so the same manager heard through another
  parent changes nothing. A manager that restarts and resumes its network keeps its address, so its
  members keep their indices.

A member in FAULT_RECOVERY or NM_ELECTION that hears a beacon joins its manager in the same way,
whatever manager it followed before, so after an election every member of the lost manager asks the
elected one for its index. The beacon does not say whether a new manager took over the table of the
old one, so a member cannot keep an index across a manager change.


A manager only hears the other while its own schedule has a receive slot open, so the repair time
depends on the offset between the two superframes. A routing table message names the sender's
manager but carries no `network_id`, so it does not trigger this rule: a manager of another network
in range must not be taken for a second manager of ours.

#### 5.9.1 Two Managers of One Network

Every sync beacon carries what is needed to order its manager against another manager of the same
`network_id`: `node_count`, `nm_term` and `manager_priority` (Section 3.2.4), and the manager's
address. The steps are tried in order and the first that applies decides
(`OutranksAsManager()`, `manager_rank.hpp`):

| Step | Condition | Result |
|------|-----------|--------|
| 1 | The two `node_count` values add up to more than `max_network_nodes` | Nobody moves. The manager that stays could not take every node. |
| 2 | One manager is alone (`node_count` 1) and the other has members | The manager with members stays |
| 3 | Both beacons carry a `nm_term` other than 0 and the terms differ | The newer term stays. Terms wrap at 256, and a term is newer when it is at most 127 steps ahead. |
| 4 | Otherwise | The lower `manager_priority` stays. At equal priority the lower address stays. |

Each step gives opposite answers for the two managers, or "nobody moves" for both, so the two halves
never both give up. `nm_term` is 0 in this release, so step 3 never applies yet.

Who applies the order:

- **A manager** that hears the beacon of the other manager, as described above. A manager listens
  in the whole sync band for it. Two halves of one network keep the superframe phase they had
  together, so the manager of one half sends its beacon while the other does, and what reaches it
  from the other half is a beacon that a member forwards later in the sync band.
- **A member** in NORMAL_OPERATION that hears a beacon of its `network_id` naming another manager
  than the one it follows, as described above. It compares that beacon with the last beacon it
  accepted from its own manager. If the other manager stays, the member changes manager. If its
  own manager stays and the member missed fewer than 2 beacons of it, the member takes nothing
  from the beacon. A member that missed 2 beacons of its own manager follows the beacon: its
  manager may be gone and the other one elected in its place.
- **In authenticated mode** a manager lets the network time order the beacons first
  (Section 3.4.3). The order of this section decides between two managers at the same network
  time. A member applies the order of this section to beacons that passed the checks of the mode.

Only the same `network_id` (and, in the mode, the same key) is healed. Two networks with different
ids stay apart (Section 10.6.9).

**Open superframe.** Two halves whose superframes have different lengths drift against each other,
and a beacon of one half then falls where the nodes of the other half sleep. A member or a manager
that drops a routing table because its sender follows another manager takes it as a hint: in its
next superframe it listens in every slot it would sleep in (`ListenInSleepSlots()`), and it keeps
its own transmit and receive slots. A beacon it hears then is handled as above. A node has at most
one open superframe in 16 (`kOpenSuperframePause`), so a foreign network next door costs a node
one superframe of listening in 16. A manager without members has an open superframe of its own
every 16 superframes, hint or not. `GetOpenSuperframes()` counts them. A routing table names a
manager and no network, so it can only raise the hint. In authenticated mode a frame that fails
its tag never reaches this code.

Limits. A manager or member applies the order only to a beacon it hears, so two halves whose
beacons never reach a node of the other half stay split. The node counts are those of the control
band: an index held for a node that left (Section 5.6) counts as a node. The members of the manager
that yields move one by one, each when it hears a beacon of the manager that stays or after it
lost its own manager's beacon, and each needs one join exchange.

**Listening after an election**: two nodes that take over the same lost network keep its superframe
phase, so both would send their beacon in slot 0 at the same instant, and neither would be listening
then. A node that becomes manager through an election (NM_ELECTION to NETWORK_MANAGER) therefore
sends the beacon of its first superframe, so that the nodes that lost the manager find the network
at once, and then leaves out half of its beacons during the next `kManagerListenSuperframes = 32`
superframes and listens in slot 0 in their place. The superframes are taken in pairs, one pair per bit of the
16-bit address, starting with bit 0. A manager whose bit is 1 listens in the first superframe of
the pair and sends its beacon in the second. A manager whose bit is 0 does the opposite. Two
managers elected in the same superframe differ in at least one address bit, so within the pair of
the lowest such bit each hears the beacon of the other once, and the one with the higher address
yields by the rule above: at most `2 × (bit + 1) + 1` superframes after the election, 3 for
adjacent addresses that differ in bit 0. A manager never leaves out more than two beacons in a row, which is below
`kMaxNoReceivedSyncBeacons`, so its members stay synchronized. It also never leaves out the beacon
of a superframe whose `total_slots`, `max_hops` or `node_count` differ from those of its last
beacon: its members take the new layout from that beacon, and a member that kept the old superframe
length would no longer find slot 0. That beacon is sent whatever the turn says, so a turn can be
lost while nodes are joining. After the 33 superframes it sends every beacon. A node that creates a network at a discovery timeout does not listen this way: its
network has a new `network_id`.

**Limit**: the turns are counted from each manager's own election. Two managers elected in
different superframes take their turns out of step, so they hear each other in most cases but
without the bound above. Two managers that are out of each other's range never hear a direct
beacon, and a forwarded copy arrives in a sync slot in which a manager does not listen. As long
as no beacon of one manager reaches the other, directly or forwarded, the yield rule has nothing
to act on. The two managers that do get separated by it without the listening turns are those
whose beacons travel different paths or start at different times:
a node that claimed the network before its relay had rejoined, and a node that created a network of
its own after a link outage. The first of these takes a join timeout longer when the relay is
still joining as the second manager appears: in the simulated case that join ran into the join
timeout before the relay became a member.

**Election priority** (lower = wins):
```
NETWORK_MANAGER role: base 0–63   (always beats AUTO)
AUTO role:            base 64–191
NODE_ONLY:            0xFF (never wins)
+ addr_component = (node_address & 0xFF) >> 2  for the NETWORK_MANAGER role (0–63)
                   (node_address & 0xFF) >> 1  for the AUTO role (0–127)
```
Equal `election_priority` values (same role, addresses that differ only in the bits dropped
above or in the high byte) are ordered by the full 16-bit node address, lower wins.

After `2 × slot_duration` with no surrender trigger → `CreateNetwork()` → NETWORK_MANAGER.
Stable `network_id_` (set at `CreateNetwork()`, preserved from received beacons) ensures rejoining nodes recognise the new NM as the same logical network.

**Node role behavior**:
- **Explicit designation**: Configure a node with `NodeRole::NETWORK_MANAGER` to get lowest election priority base (0–63)
- **Implicit designation**: With `NodeRole::AUTO` (default), nodes use election priority base 64–191. An election among `AUTO` nodes can leave the mesh split into separate networks that stay separate (§6.1.3), so deployments use explicit roles (§6.1.2)
- **Join-only nodes**: Configure with `NodeRole::NODE_ONLY` to prevent network creation entirely

### 5.10 Application Data Slot Timing API

#### 5.10.1 Motivation

Application code that calls `Send()` must have its message queued **before** the TX
data slot begins. Since LoRaMesher is TDMA-scheduled, there is a fixed window within
each superframe during which user data can actually be transmitted. Calling `Send()`
too late (during an already-executing TX slot) means the message will wait a full
superframe before it can be sent.

To help applications schedule sends reliably, LoRaMesher provides two query functions.

#### 5.10.2 `GetTimeUntilNextDataSlot(guard_time_ms)`

Returns the number of milliseconds an application should sleep before calling
`Send()`, so that the queued message is guaranteed to be processed in the **next** TX
data slot.

**Semantics:**
- Scans the node's slot table for all slots of type `TX`.
- For each TX slot, computes: `time_until_slot_start - guard_time_ms`.
- If the slot is already past or within `guard_time_ms` (i.e. too close), that slot is
  skipped and the same slot in the **next superframe** is considered instead.
- Returns the minimum non-negative adjusted wait across all TX slots.
- Returns `0` if the node has no TX slots allocated (not yet in `NORMAL_OPERATION`).

**Guard time**: the `guard_time_ms` parameter (default **200 ms**) accounts for:
1. FreeRTOS task wake-up and scheduling latency
2. Application processing time before calling `Send()`
3. Protocol queue pickup and message preparation before radio TX begins

| Situation | `GetTimeUntilNextDataSlot(200)` result |
|---|---|
| Next TX slot in 2000ms | 1800ms |
| Next TX slot in 150ms (< guard) | Skip → next occurrence + superframe |
| Currently in TX slot | time_until=0 ≤ guard → skip to next superframe |
| No TX slots in slot table | 0 |
| Protocol not started | 0 |

**Typical usage:**
```cpp
// Simple: send once per superframe, precisely timed to the next TX slot
while (true) {
    uint32_t wait_ms = mesh.GetTimeUntilNextDataSlot();
    vTaskDelay(pdMS_TO_TICKS(wait_ms));
    mesh.Send(destination, payload);
}
```

#### 5.10.3 `GetDataSlotsPerSuperframe()`

Returns how many TX data slots are allocated to this node per superframe. This allows
applications to know the maximum number of independent messages they can send per
cycle.

**Typical usage (multi-slot):**
```cpp
// Fill every TX slot in each superframe
while (true) {
    uint8_t slots = mesh.GetDataSlotsPerSuperframe();
    for (uint8_t i = 0; i < slots; i++) {
        uint32_t wait_ms = mesh.GetTimeUntilNextDataSlot();
        vTaskDelay(pdMS_TO_TICKS(wait_ms));
        mesh.Send(destination, generate_reading());
    }
}
```

#### 5.10.4 Interaction with the TX Guard Time (Section 5.7)

The **protocol-level** TX guard time (section 5.7) is a separate delay applied
*inside* the TX slot to ensure RX nodes are ready. The **application guard time**
used by `GetTimeUntilNextDataSlot()` is an *additional, earlier* offset applied
*outside* the TX slot to give the application itself time to wake up and queue
the message. Both guard times stack and must together be smaller than one slot
duration.

#### 5.10.5 Silent Window Accessor

An application with a second radio needs the opposite question answered: when is
this node **not** using the mesh channel. `GetNextSilentWindow(airtime_ms, guard_ms,
network_wide_only)` reads it from the slot table. Nothing is sent or scheduled for
it: the superframe, the slot table and the frames on the air are the same with or
without a caller.

**Definition.** A silent run is a maximal sequence of consecutive slots of type
`SLEEP` in this node's slot table, taken circularly over the superframe. Slots of
the announced superframe that lie past the end of the table count as `SLEEP`. In a
`SLEEP` slot the node neither transmits nor listens (Section 5.8.1).

**Two sources of SLEEP slots:**
- The **sleep band** (Section 5.1): the elastic band between the data band and the
  discovery tail. Its position follows from the sync beacon fields alone (hop
  depth, node count, total slots) and the shared `SlotConfig`, so it is the same
  for every node that holds the current beacon. No node that follows the schedule
  transmits in it. A window inside it is reported with `network_wide = true`.
- **Node-local SLEEP slots**: sync beacon slots of other hop layers and data slots
  of nodes this node does not hear. Other nodes transmit in them.
  `network_wide_only = true` excludes them.

**Window computation.** With slot duration `S`, the position of the current time in
the superframe gives the slot in progress and the time `e` already spent in it. For
a run that begins `a` slots ahead and is `n` slots long (for a run under way
`a = 0`, `n` counts from the slot in progress, and `p` SLEEP slots of the run have
already passed):

```
run_begin = (a − p) × S − e    (negative or zero for a run under way)
run_end   = (a + n) × S − e
start     = max(0, run_begin + guard_ms)
end       = run_end − guard_ms
```

The start guard therefore applies only right after an active slot. The
window is `[start, end]` relative to the current time. A run is used if
`end − start ≥ max(airtime_ms, 1)`. Runs are tried in the order they come, starting
with the one under way, through one full superframe. The first run that fits is
reported with:

| Field | Value |
|---|---|
| `time_until_start_ms` | `start` (0 when the window is open) |
| `duration_ms` | `end − start` |
| `start_slack_ms` | `duration_ms − airtime_ms`: latest start, after the window start, of a transmission of `airtime_ms` that ends inside the window |
| `start_ms` | Window start on the node's tick clock |
| `first_slot`, `slot_count` | First SLEEP slot of the window and the number of SLEEP slots up to the next active slot |
| `network_wide` | Whether the window lies in the sleep band |
| `generation`, `superframe_ms`, `schedule_origin_ms` | The schedule the window was read from |

No window is reported unless the node is in `NORMAL_OPERATION` or `NETWORK_MANAGER`,
is synchronized and is not waiting for a resynchronization. The default guard is
100 ms at each end.

**Validity after a rebuild.** The node keeps a generation counter of its SLEEP
slots. It grows when a slot table rebuild changes the number of slots, the SLEEP or
active nature of any slot, or the position of the sleep band, and whenever the table
is replaced as a whole (discovery layout, joining layout, restored schedule, reset)
or sync beacon listening is widened after missed beacons. A rebuild that produces
the same SLEEP slots keeps the counter, so a steady network does not invalidate
windows every superframe. `IsSilentWindowValid(window)` holds while:

1. the node is still a synchronized member,
2. the generation equals `window.generation`,
3. the superframe length equals `window.superframe_ms`,
4. the superframe start, compared modulo the superframe length, has moved by at
   most `window.guard_ms` since the window was reported (clock corrections from
   sync beacons move it by small amounts), and
5. the window has not ended.

After a warm restart the sleep band is unknown until the first rebuild from a
received sync beacon; until then SLEEP slots are reported as node-local.

**Limits.** The accessor reports what this node's schedule says. It does not keep
other networks or nodes that have not joined off the channel, it does not check
what the application does in the window, and it does not delay the node's next
active slot. With the MCU sleep callbacks of Section 5.8.3 the node light-sleeps
through runs of SLEEP slots unless the application vetoes it.

---

## 6. Network Discovery & Joining

### 6.1 Network Discovery Process

The current implementation uses **sync beacon-based discovery** rather than explicit discovery request/response messages. Nodes discover existing networks by listening for SYNC_BEACON broadcasts.

```mermaid
sequenceDiagram
    participant N as New Node
    participant M as Network Manager
    participant S as Sponsor Node (optional)

    N->>N: Enter DISCOVERY state
    N->>N: Listen for SYNC_BEACON broadcasts

    alt Sync beacon received
        M->>N: SYNC_BEACON (network_info)
        Note over N: or via Sponsor Node
        S->>N: SYNC_BEACON (forwarded)
        N->>N: Select sponsor (first beacon sender)
        N->>S: JOIN_REQUEST (via sponsor)
        S->>M: JOIN_REQUEST (forwarded to NM)
        M->>S: JOIN_RESPONSE (via sponsor)
        S->>N: JOIN_RESPONSE (to joining node)
        N->>N: Enter NORMAL_OPERATION
    else No beacon received (timeout)
        N->>N: Become Network Manager
        N->>N: Enter NETWORK_MANAGER state
        N->>*: Start broadcasting SYNC_BEACON
    end
```

#### 6.1.1 Discovery Timeout Jitter

When multiple nodes start simultaneously (within a few seconds), they would all enter DISCOVERY state and timeout at the same time, each creating their own network. To prevent this race condition, the discovery timeout includes **random jitter**.

**Jitter Mechanism**:
- Base discovery timeout: `total_slots × slot_duration_ms × 3` (typically ~30 seconds)
- Maximum jitter: `discovery_jitter_max_ms` (default: 5000ms)
- Jitter calculation: `RTOS::GetRandom() % (discovery_jitter_max_ms + 1)`, drawn once at every discovery start. All timeout checks of that discovery use the same value. The next discovery start draws a new one, so the timeout of a node follows the platform's random source and does not depend on its address

**Effect**:
- Different nodes timeout at different times (spread over 5 seconds)
- First node to timeout becomes Network Manager and starts beaconing
- Other nodes receive the beacon before their timeout and join instead of creating new networks
- Two nodes whose timeouts end closer together than the time the first beacon needs to arrive still create one network each. The jitter makes this unlikely, and no pair of addresses is bound to repeat it

**Configuration**: The jitter can be configured via `SuperframeService::SetDiscoveryJitter(uint32_t max_jitter_ms)`. Set to 0 to disable jitter (not recommended for production).

#### 6.1.2 Node Role Configuration

For deterministic network formation, nodes can be explicitly configured with one of three roles:

| Role | Enum Value | Behavior |
|------|------------|----------|
| **AUTO** | 0 | Default, kept for compatibility. Create network if discovery times out. Not for deployment (see below) |
| **NETWORK_MANAGER** | 1 | Immediately create network, skip discovery wait |
| **NODE_ONLY** | 2 | Never create network, wait indefinitely to join |

**Use Cases**:
- **Deployment and testing**: Designate one node as NETWORK_MANAGER and all others as NODE_ONLY for deterministic network formation
- **Fixed infrastructure**: Use NETWORK_MANAGER for gateway nodes that should always be the network coordinator

**AUTO is not for deployment**: losing the Network Manager starts an election, and an election (or several nodes timing out discovery together) can split the mesh into separate networks. Separate networks stay separate (§6.1.3). `LoRaMeshProtocol::Start()` logs a warning when the role in effect is AUTO.

**Configuration**:
```cpp
LoRaMeshProtocolConfig config(node_address);
config.setNodeRole(NodeRole::NETWORK_MANAGER);  // or NODE_ONLY
```

**NODE_ONLY Behavior**: Nodes with NODE_ONLY role will remain in DISCOVERY state indefinitely until a SYNC_BEACON is received. They will never call `CreateNetwork()` regardless of discovery timeout. A node that becomes NODE_ONLY at run time while its election backoff runs or while it is in NM_ELECTION cancels the election and enters DISCOVERY.

**NETWORK_MANAGER Behavior**: Nodes with NETWORK_MANAGER role will skip the discovery phase entirely and immediately create a new network, entering the NETWORK_MANAGER protocol state. If a NETWORK_MANAGER-role node later re-enters DISCOVERY after yielding in an NM election, it does not re-create a network on discovery timeout — it remains in DISCOVERY until a SYNC_BEACON is received, similar to NODE_ONLY behavior.

Discovery is extended once after a warm restart of a member (Section 6.5).

#### 6.1.3 Separate Networks

Two networks that come into radio range stay two networks. Nothing in the protocol merges them. A node that belongs to a network ignores the sync beacons and the NM_CLAIMs that carry another `network_id`, and the routing tables of senders that follow another manager. Both networks keep their managers, their superframes and their slot tables. On one channel they also disturb each other: with superframes of equal length the offset between them is fixed, so a frame that collides once collides in every superframe.

Only a node without a network (DISCOVERY, FAULT_RECOVERY, NM_ELECTION) joins a network it hears, whatever its `network_id`. That is the way to make one network out of two. Both sides need the same radio settings and the same slot configuration. In a network with a key both sides also need the same key ([Section 3.4.7](#347-mixed-networks)). Stop the manager of one network and start it again as `NODE_ONLY`. Its `NODE_ONLY` members miss `kMaxNoReceivedSyncBeacons` beacons, enter FAULT_RECOVERY and join the remaining network by themselves, three per superframe. Restart `AUTO` members as well, or they elect a new manager for the old network. To keep two networks apart without interference, give them different frequencies or spreading factors. To exchange data between networks that stay separate, forward it at application level through a node of each, for example two gateways.

### 6.2 Discovery Messages

> **Note**: Dedicated DISCOVERY_REQUEST and DISCOVERY_RESPONSE message types are planned but not yet implemented. See Section 10 (Future Work) for the planned discovery protocol with explicit message types.

**Current Implementation**: Network discovery relies on receiving SYNC_BEACON messages (0x41) from existing networks. The sync beacon provides network information (network_id, total_slots, network_manager) needed to initiate the join process.

### 6.3 Join Process

#### 6.3.0 Join Request Flow with Superframe Coordination

The following sequence diagram illustrates the coordinated join process. The Network Manager can buffer up to 3 join requests per superframe and applies them atomically at the superframe boundary.

```mermaid
sequenceDiagram
    participant N1 as New Node 1
    participant N2 as New Node 2
    participant N3 as New Node 3
    participant N4 as New Node 4
    participant M as Network Manager
    participant E as Existing Nodes
    
    Note over N1,E: Current superframe cycle active
    
    N1->>M: JOIN_REQUEST
    M->>M: Buffer join request (1/3)
    M->>N1: JOIN_RESPONSE (ACCEPTED)
    
    N2->>M: JOIN_REQUEST
    M->>M: Buffer join request (2/3)
    M->>N2: JOIN_RESPONSE (ACCEPTED)
    
    N3->>M: JOIN_REQUEST
    M->>M: Buffer join request (3/3)
    M->>N3: JOIN_RESPONSE (ACCEPTED)
    
    Note over N4,E: Queue full — 4th request during same superframe
    N4->>M: JOIN_REQUEST
    M->>N4: JOIN_RESPONSE (RETRY_LATER)
    
    Note over N1,E: Next superframe boundary - sync beacon transmission
    M->>M: ApplyPendingJoin() - apply all 3 joins, single UpdateSlotTable()
    M->>*: SYNC_BEACON (total_slots = N+3)
    
    N1->>N1: Transition to NORMAL_OPERATION
    N2->>N2: Transition to NORMAL_OPERATION
    N3->>N3: Transition to NORMAL_OPERATION
    E->>E: Apply new slot allocation from sync beacon
    
    Note over N4: Wait 0..1 superframes (RETRY_LATER backoff)
    N4->>M: JOIN_REQUEST (retry attempt)
    M->>M: Buffer join request (1/3)
    M->>N4: JOIN_RESPONSE (ACCEPTED)
    
    Note over N1,E: Next superframe boundary
    M->>M: ApplyPendingJoin() - apply for N4
    M->>*: SYNC_BEACON (total_slots = N+4)
    N4->>N4: Join completed, enter NORMAL_OPERATION
```

#### 6.3.1 Join Request Handling with Superframe Coordination

The protocol implements a coordinated join process to ensure network stability and proper synchronization. Up to 3 nodes can join per superframe cycle; additional requests receive `RETRY_LATER`. All accepted joins are applied atomically at the superframe boundary with a single slot table rebuild.

**Addressing**: the destination of a JOIN_REQUEST is the Network Manager announced in the sync beacon the joining node heard. Only a node in the NETWORK_MANAGER state processes a request, and only when that destination is its own address, so a request for the manager of another network in range is ignored. A node that has left the NETWORK_MANAGER state (it yielded to another manager or its role changed) no longer answers.

**Depth limit**: the Network Manager refuses (`REJECTED`) a JOIN_REQUEST that reached it over more
hops than its own `max_hops` (default 5, at most 15). The hop count is the number of relays the
request passed plus one, so with the default a node up to 5 hops from the manager is admitted and a
node at hop 6 is not. What a refused node does next is in Section 6.3.3. A network deeper than 5 hops
needs a larger
`max_hops` on every node: the value also bounds the routes a node accepts (Section 4.1.2), the TTL
of data frames (`2 × max_hops`) and the reliable retransmission timeout, so nodes that disagree on
it do not form one network of that depth. Raising it lengthens the sync and discovery bands by one
slot pair per hop.

**Join Request Buffering Process**:

```cpp
void ProcessJoinRequest(const JoinRequest& request) {
    // Validate request
    if (!validateJoinRequest(request)) {
        sendJoinResponse(request.nodeId, JOIN_DENIED, "Invalid request");
        return;
    }
    
    // Deduplicate by source address
    for (const auto& pending : pending_joins_) {
        if (pending.GetSource() == request.nodeId) return;  // Already pending
    }
    
    // If queue is full, tell the node to retry next superframe
    if (pending_joins_.size() >= kMaxPendingJoins) {
        sendJoinResponse(request.nodeId, RETRY_LATER);
        return;
    }
    
    // Check available slots (accounting for already-pending joins)
    if (!ShouldAcceptJoin(request, pending_joins_.size(), pending_slot_count)) {
        sendJoinResponse(request.nodeId, JOIN_DENIED, "No slots available");
        return;
    }
    
    // Buffer the join request, with the granted slot count, for the next
    // superframe boundary
    pending_joins_.push_back(request);
    
    // Send immediate acceptance response
    sendJoinResponse(request.nodeId, JOIN_ACCEPTED, allocatedSlot);
}
```

**Superframe Boundary Processing**:

At the start of each superframe, during sync beacon transmission:

```cpp
void ApplyPendingJoin() {
    if (pending_joins_.empty()) return;
    
    // Re-establish routes for all pending joins
    for (const auto& pending : pending_joins_) {
        addNodeToNetwork(pending.nodeId, pending.grantedSlots);
    }
    
    // Single slot table rebuild for all joins
    UpdateSlotTable();
    
    pending_joins_.clear();
}
```

#### 6.3.2 Join Response Processing

A joining node acts on a JOIN_RESPONSE only when its source is the Network Manager it is joining, the one announced in the sync beacon it heard. A sponsor relays the response with the manager as source (Section 6.4.3). A response from any other source is ignored, whatever its status, and the node stays in JOINING.

```cpp
void ProcessJoinResponse(const JoinResponse& response) {
    switch (response.status) {
        case JOIN_ACCEPTED:
            // Join successful - wait for superframe update via sync beacon
            assignedSlot = response.assignedSlot;
            networkId = response.networkId;
            synchronizeTime(response.superframeTime);
            
            // Wait for next sync beacon with updated slot allocation
            changeState(JOINING_PENDING);
            break;
            
        case RETRY_LATER:
            // Temporary rejection - schedule retry
            uint32_t retry_delay = config_.retry_delay_superframes * GetSuperframeDuration();
            scheduleJoinRetry(retry_delay);
            logEvent("Join temporarily rejected, retrying in " + 
                    std::to_string(retry_delay) + "ms");
            break;
            
        case JOIN_DENIED:
            // Permanent rejection - return to discovery
            logEvent("Join denied: network full or invalid request");
            changeState(DISCOVERY);
            break;
    }
}

void ProcessSyncBeacon(const SyncBeaconHeader& beacon) {
    // Normal sync beacon processing
    synchronizeTime(beacon);
    
    // If waiting for join completion, check for slot allocation update
    if (current_state == JOINING_PENDING) {
        if (beacon.total_slots_ > previous_total_slots_) {
            // Slot allocation updated - join complete
            changeState(NORMAL_OPERATION);
            startSlotScheduler();
            LOG_INFO("Join completed, transitioning to normal operation");
        }
    }
    
    previous_total_slots_ = beacon.total_slots_;
}
```

**Readiness after a join.** A member listens to the data slots of a direct neighbour once it holds
an active direct route to it and knows its control slot, and it adds those receive slots when it
rebuilds its slot table at a sync beacon. A new member announces its control slot in its first
routing table message, in the superframe that starts with its first sync beacon as a member. The
nodes around it rebuild at the following beacon, and the new member schedules them on the same
terms. The schedule is not changed for this. `IsReadyToSend()` of the new member returns
`kInvalidState` from the join until its second sync beacon as a member (`kJoinAnnounceBeacons`),
which is one superframe after the first, so an application does not send into slots nobody listens
to. Nodes that send to the new member are not held back.

`Send()` itself is not blocked. A frame queued in that first superframe is transmitted and is
heard only by a node that already listens to the sender, such as the sponsor of the join.

#### 6.3.3 RETRY_LATER Behavior and Join Backoff

When the Network Manager receives a join request while the pending join queue is full (3 requests buffered), it responds with `RETRY_LATER`. This tells the joining node to try again in a future superframe.

**Request slot:** the discovery band (the last `(depth+1)*2` slots of the superframe) is a sequence of request/response pairs. A joiner sends its JOIN_REQUEST at the start of an even discovery slot `d_{2i}`; the Network Manager answers in the following odd slot `d_{2i+1}` of the same superframe.
- Direct join (the sponsor is the Network Manager): `i = RTOS::GetRandom() % (depth + 1)`, so up to `depth + 1` requests per superframe can be answered.
- Sponsored join: always `d0`, because relaying the request to the Network Manager and the response back takes the whole band (Section 6.4.2).

Within the slot the request uses a `RANDOM` discovery subslot (Slotted ALOHA).

**First attempt:** a node that enters JOINING with no unanswered attempts sends in the superframe in which it heard the sync beacon.

**Exponential backoff at superframe boundaries:** a request with no JOIN_RESPONSE by the next superframe start counts as unanswered. The node increments `join_retry_count` and waits a random number of superframes before the next attempt:
- `backoff = RTOS::GetRandom() % 2^min(retry_count, 2)` superframes
- a sponsored joiner waits one extra superframe, since the relayed response can arrive during the next superframe

| Retry # | Backoff (superframes), direct join |
|---------|-----------------------------------|
| 1       | 0–1                               |
| 2+      | 0–3                               |

**Retry state across rejoins:** `join_retry_count` is reset only when the node is accepted, creates its own network, or resets its network state. A node that leaves JOINING on the join timeout and rejoins through DISCOVERY keeps its retry count and first waits `GetRandom() % 2^min(retry_count, 2)` superframes, so joiners that timed out together do not retry in lockstep.

**Join timeout:** 13 superframes (the first superframe plus three attempts at the full 4-superframe window). It is the exit for a sponsor that cannot answer.

**Join rounds:** a join round is one stay in JOINING. A round that ends with a rejection (any status other than ACCEPTED and RETRY_LATER) or on the join timeout is a failed round. The node counts consecutive failed rounds and remembers the `network_id` it asked and that network's superframe length:

| Failed rounds in a row | What the node does |
|---|---|
| 1 | Ignores the beacons of that network for 2 superframes, then starts the next round with the first beacon it hears |
| 2 | The same with 4 superframes |
| 3 (`kMaxJoinRounds`) | Gives the network up. `IsJoinSuspended()` returns true and a warning is logged |

After the n-th failed round the pause is `2^n` superframes of the network that was asked. The pause only covers that network: a beacon with another `network_id` starts a join at once. An AUTO node does not create a network while a pause runs, nor in the 2 superframes after it, in which it waits for the next beacon of that network.

A node that has given a network up:
- **NODE_ONLY**: stays in DISCOVERY, ignores the beacons of that network for 256 superframes (`kJoinSuspendedSuperframes`, 34 minutes at an 8 s superframe), then runs one more round. Each further failed round is followed by the same 256 superframes.
- **AUTO or NETWORK_MANAGER role**: creates a network at its next discovery timeout. That network gets a new `network_id`: a node that was not admitted never takes the id of the network that refused it, so the two are two networks and not one network with two managers.

The count is cleared when the node is accepted, creates a network or resets its network state. A node that is rejected at once gives up about 9 superframes after its first request (rounds at superframes 0, 3 and 8). A node whose requests are never answered gives up after three join timeouts and the two pauses, 45 superframes. Until then it sends about one JOIN_REQUEST every 3 superframes during a round, and none afterwards.

When a node receives `RETRY_LATER` (its message was delivered but NM is busy), the attempt does not count as unanswered: the retry count is kept and the node waits `GetRandom() % 2^max(1, min(retry_count, 2))` superframes, so deferred joiners do not return together.

### 6.4 Sponsor-Based Join Protocol

**Overview**: Sponsor-based joining enables nodes beyond direct Network Manager range to join through intermediate sponsor nodes, significantly expanding network reach and reliability.

#### 6.4.1 Sponsor Selection Algorithm

**Sponsor Selection Criteria**:
1. **First Sync Beacon Sender**: Joining node selects the first node from which it receives a sync beacon as its sponsor
2. **Signal Quality**: Only nodes with sufficient signal quality (configurable threshold) are considered
3. **Network Membership**: Sponsor must already be a member of the target network

**Selection Process**:
```cpp
void SelectSponsor(AddressType beacon_sender) {
    if (selected_sponsor_ == 0 && GetSignalQuality(beacon_sender) >= MIN_SPONSOR_QUALITY) {
        selected_sponsor_ = beacon_sender;
        LOG_INFO("Selected sponsor node 0x%04X from first sync beacon received",
                 selected_sponsor_);
    }
}
```

**Manager in direct range**: the sponsor is chosen from the first beacon, before the joiner knows
whether it hears the manager. Three rules keep a join from depending on that choice:
- When the joiner sends a JOIN_REQUEST and the manager is an active direct neighbour in its routing
  table (a beacon or routing table of the manager itself was received), it names the manager as
  sponsor and the request is a direct one.
- A manager that overhears a JOIN_REQUEST on its way to a sponsor (`next_hop` is the sponsor and
  the sponsor is another node) does not answer it. The sponsor relays that request in the next
  discovery slot, and an answer sent in the same slot would be on the air together with the relayed
  copy. The manager answers the relayed copy, whose `next_hop` leads to the manager.
- A joiner acts on a JOIN_RESPONSE whose `target_address` is its own address, whatever the
  destination. It hears the answer the manager sends to the sponsor when the manager is in range,
  and the copy the sponsor forwards otherwise.

A node that is named as sponsor and is not in NORMAL_OPERATION does not relay the request.

#### 6.4.2 Sponsor-Based Join Sequence

```mermaid
sequenceDiagram
    participant J as Joining Node
    participant S as Sponsor Node
    participant M as Network Manager

    Note over J,M: Phase 1: Discovery and Sponsor Selection
    S->>J: SYNC_BEACON (regular broadcast)
    J->>J: Select S as sponsor (first beacon received)

    Note over J,M: Phase 2: Sponsored Join Request
    J->>S: JOIN_REQUEST (destination=M, next_hop=S, sponsor_address=S)
    S->>M: JOIN_REQUEST (forwarded, preserve source=J, destination=M, sponsor_address=S)

    Note over J,M: Phase 3: Sponsored Join Response
    M->>S: JOIN_RESPONSE (destination=S, target_address=J)
    S->>J: JOIN_RESPONSE (destination=J, target_address=0)

    Note over J,M: Phase 4: Network Integration
    J->>J: Join network, clear sponsor
    S->>S: Resume normal operation
```

A sponsored JOIN_REQUEST is sent in the first discovery slot `d0`. Each relay forwards in the next discovery slot, so a joiner at hop `k+1` receives the response in `d_{2k+1}`; the band has `2(depth+1)` slots, so the round trip fits in one superframe.

When the sponsor forwards an ACCEPTED JOIN_RESPONSE it adds the joiner as a direct neighbour and records the control slot index the response carries. Its next slot table therefore listens to the joiner's data slots (Section 5.1) from the first superframe in which the joiner owns them. Other neighbours of the joiner learn its index from its first routing table message and listen from the superframe after that one.

A JOIN_RESPONSE has no hop limit. Each node on the way relays it to the next hop of its own route to the sponsor, and the routes of two nodes can point at each other for a time. Two rules end such a circle: a node does not relay a JOIN_RESPONSE whose source is its own address, and a node relays or hands over the response for one joining node (`target_address`) once per superframe, for up to 8 joining nodes. The Network Manager answers a joining node at most once per superframe, so a second copy within a superframe is the same answer.

#### 6.4.3 Message Routing Semantics

**Key Routing Distinctions**:
- **destination**: the Network Manager in a JOIN_REQUEST; the sponsor, then the joining node, in a JOIN_RESPONSE
- **next_hop**: Immediate next hop for message routing
- **target_address**: Final recipient for end-to-end delivery
- **sponsor_address**: Intermediate node facilitating join

**Join Request Routing**:
```cpp
// Joining node creates request
JOIN_REQUEST msg = {
    .destination = network_manager_,      // Manager being joined
    .source = node_address_,              // Original requester
    .next_hop = selected_sponsor_,        // Route to sponsor first
    .sponsor_address = selected_sponsor_  // Sponsor identification
};

// Sponsor forwards to Network Manager
JOIN_REQUEST forwarded = {
    .destination = msg.destination,       // Preserve the manager
    .source = msg.source,                 // Preserve original source
    .next_hop = next_hop_to_manager,      // From the routing table
    .sponsor_address = msg.sponsor_address // Preserve sponsor info
};
```

**Join Response Routing**:
```cpp
// Network Manager responds via sponsor
JOIN_RESPONSE response = {
    .destination = sponsor_address,       // Route to sponsor
    .source = network_manager_,           // Response from NM
    .target_address = joining_node        // Final recipient
};

// Sponsor forwards to joining node
JOIN_RESPONSE final = {
    .destination = target_address,        // Route to joining node
    .source = response.source,            // Preserve NM source
    .target_address = 0                   // Clear sponsor info
};
```

#### 6.4.4 Special Cases and Error Handling

**Network Manager as Sponsor**:
When the Network Manager is also the sponsor (sponsor_address == node_address_):
```cpp
if (sponsor_address == node_address_) {
    // Direct routing - we ARE the sponsor
    response_destination = joining_node;
    target_address = 0;  // No forwarding needed
} else {
    // External sponsor - route via sponsor
    response_destination = sponsor_address;
    target_address = joining_node;
}
```

**Sponsor Failure Recovery**:
- If sponsor becomes unreachable, joining node returns to DISCOVERY state
- Clear sponsor selection and restart discovery process

**Forwarding Delivery Mechanism**:
Forwarded join requests and responses are queued to DISCOVERY_TX and delivered via the DISCOVERY_RX fallback TX path. Slot conversion (`ScheduleDiscoverySlotForwarding`) is attempted as an optimization but is not required — the DISCOVERY_RX fallback ensures delivery regardless. Messages that do not fit within the current slot's remaining time are re-queued for the next slot attempt.

**Circular Routing Prevention**:
- Network Manager detects when it is both sender and sponsor
- Direct routing bypasses sponsor mechanism in this case
- Prevents infinite routing loops

#### 6.4.5 Benefits and Applications

**Network Expansion**:
- Enables nodes beyond direct Network Manager range to join
- Creates more robust network topologies
- Reduces dependency on central Network Manager proximity

**Reliability Improvements**:
- Multiple potential sponsors increase join success rates
- Sponsor-based forwarding provides redundant paths
- Graceful fallback to discovery on sponsor failure

**Scalability Enhancement**:
- Distributes join processing load across sponsor nodes
- Enables hierarchical network formation
- Supports larger geographic coverage areas

### 6.5 Warm Restart

A node can keep a small snapshot of its protocol state across a planned reset (OTA reboot, deep
sleep) and resume in the same network instead of forming or joining a new one. A member with a
deep-sleep policy saves a resume snapshot instead and rejoins only when it cannot resume
(Section 5.8.4). The application
configures an `IStateStore` (`LoRaMeshProtocolConfig::setStateStore()`,
`LoraMesher::Builder::withStateStore()`) and calls `SaveState()` right before the reset and before
`Stop()`, which clears the network state. `Start()` reads the store once, erases it and applies the
snapshot, so a snapshot is never applied twice (a crash after a warm start is a cold start). The
store is erased also when it returns nothing, as `RtcStateStore` does after a reset that is neither
a software reset nor a deep-sleep wake-up, so a later start never applies a snapshot of an earlier
run.

#### 6.5.1 Snapshot Contents

Only state the network cannot give back is stored. Routes, link statistics, the slot table, the
superframe phase and all timers are tick based or derived and are rebuilt after the restart.

| Offset | Size | Field |
|--------|------|-------|
| 0 | 4 | Magic `"LMS1"` |
| 4 | 1 | Format version (2) |
| 5 | 1 | Flags (bit 0: the node was network manager, bit 1: the data band of the network was laid out in the `INTERLEAVED` order). A blob with another bit set is refused. |
| 6 | 2 | Node address |
| 8 | 2 | Network id |
| 10 | 1 | Last sequence number used |
| 11 | 1 | Network depth |
| 12 | 4 | Superframe duration (ms) |
| 16 | 1 | Stream epoch of the node's reliable messages |
| 17 | 1 | Reservation count N (network manager only) |
| 18 | 3 × N | Member address (2), control slot index (1) |
| 18 + 3N | 4 | CRC-32 of all previous bytes |

All fields are little-endian; the size is 22 + 3N bytes (172 bytes for 50 members). A snapshot is
rejected, and the node starts cold, when it is truncated, fails the CRC, has another magic or
version, was taken by another node, or is inconsistent (reservations of a non-manager, of the node
itself, of a non-unicast address, of control slot 0 or duplicated).

#### 6.5.2 Restart Behavior

**Every node** continues its message sequence numbers at `last_sequence + 32`, past every number a
neighbour's duplicate cache holds among the last 32 packets it recorded, so its first messages
after the restart are not dropped as duplicates. A neighbour that recorded only some of the node's
packets may hold an older number: that entry stops counting after the duplicate lifetime
(Section 3.2.6). Its reliable sequence streams start anew with the stream epoch after the stored
one (Section 3.2.6, stream epoch), so their first messages are not taken for retransmissions of
the previous run.

**A network manager** (snapshot flag set; a NODE_ONLY node ignores it) restores its network id and
holds every member's control slot:
1. It listens in DISCOVERY for 1.5 superframes. Beacons of other networks are ignored. A beacon of
   its own network means a successor was elected meanwhile: the node drops its reservations and
   joins that network as a member. An NM_CLAIM for its network extends the wait until the winner's
   first beacon can be heard.
2. Otherwise it resumes the network as manager (`CreateNetwork()` keeps the restored network id).
   The control band keeps its size because reserved slots count like assigned ones, so members
   still in NORMAL_OPERATION resynchronize to the new superframe phase or, after missing
   `kMaxNoReceivedSyncBeacons`, rejoin through FAULT_RECOVERY with their old control slot.
3. A rejoining member gets its reserved slot back, and new members get the lowest slot that is
   neither assigned nor reserved. A reservation ends when the member is in the routing table again,
   or after `node_timeout_ms` without hearing it, which releases the slot.

**A member** never restores the network id or routes: it always rejoins through DISCOVERY and
JOINING, where the manager returns its control slot. Its first discovery waits
`(network_depth + 2) × 4` superframes longer before an AUTO node forms a network of its own,
because after a reset of the whole network the members reconnect hop by hop and only relays in
NORMAL_OPERATION forward beacons.

#### 6.5.3 Limits

- The members' election backoff (Section 5.9) spans at least two superframes, so a manager that
  is back within about five superframes plus that backoff keeps its role. After a longer outage a
  successor may be elected; the returning manager then joins it (step 1 above).
- Outages that split AUTO members into partitions that each elect a manager leave several managers
  with the same network id. Section 5.9 says when one of them yields.

---

## 7. Packet Structure

### 7.1 Physical Layer Frame

```
┌─────────────────────────────────────────────────────────────────┐
│                        LoRa PHY Header                         │
├─────────────────────────────────────────────────────────────────┤
│                     LoRaMesher Frame                           │
├─────────────────────────────────────────────────────────────────┤
│                        LoRa PHY CRC                            │
└─────────────────────────────────────────────────────────────────┘
```

### 7.2 LoRaMesher Frame Structure

The base header structure used by all messages:

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
├─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┤
│         Destination Node          │          Source Node          │
├─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┤
│   Message Type  │  Payload Size   │       [Message-Specific       │
├─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┤
│                   Fields and Payload...]                          │
└─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┼─┘
```

### 7.3 Header Field Descriptions

**BaseHeader (6 bytes)** - Common to all message types:

| Field | Size | Description |
|-------|------|-------------|
| Destination Node | 16 bits | Target node identifier (0xFFFF for broadcast) |
| Source Node | 16 bits | Originating node identifier |
| Message Type | 8 bits | Message category and subtype (see Section 3.2) |
| Payload Size | 8 bits | Length of message-specific fields + payload |

**Message-Specific Extensions** - Added after BaseHeader:

| Message Type | Additional Fields | Total Size |
|--------------|-------------------|------------|
| SYNC_BEACON | ver_flags(1), config_hash(1), network_id(2), total_slots(2), slot_duration_ms(2), network_manager(2), hops(1), propagation_delay_ms(3), node_count(1), superframe_counter(1), manager_priority(1), nm_term(1) | 24 bytes |
| JOIN_REQUEST | requested_slots(1), next_hop(2), sponsor_address(2), hop_count(1) | 12 bytes |
| JOIN_RESPONSE | network_id(2), allocated_slots(1), status(1), next_hop(2), target_address(2), control_slot_index(1) | 15 bytes |
| ROUTE_TABLE | network_manager(2), table_version(1), entry_count(1), source_capabilities(1), source_allocated_slots(1), source_control_slot_index(1) + full entries(11 each), refresh entries(4 each) | 13+ bytes |
| DATA | next_hop(2), ttl(1), seq_num(1) + payload | 10+ bytes |
| DATA_BROADCAST | next_hop=0xFFFF(2), ttl(1), seq_num(1) + payload | 10+ bytes |
| DATA_RELIABLE | next_hop(2), ttl(1), seq_num(1), msg_seq(1), stream_epoch(1), send_timestamp(4) + payload | 16+ bytes |
| DATA_GROUP | next_hop=0xFFFF(2), ttl(1), flags(1), seq_num(1) + payload | 11+ bytes |
| ACK | next_hop(2), ttl(1), seq_num(1), acked_seq(1), flags(1), echo_timestamp(4) | 16 bytes |
| NM_CLAIM | election_priority(1), network_node_count(1), network_id(2) | 10 bytes |
| SLOT_REQUEST | requested_slots(1) | 7 bytes |
| SLOT_ALLOCATION | network_id(2), allocated_slots(1), total_nodes(1) | 10 bytes |

> **Note**: The BaseHeader is 6 bytes (dest, src, type, payload_size). TTL and Sequence Number are implemented in the DataHeader extension (for DATA, DATA_RELIABLE, ACK, and — as a flood variant — DATA_BROADCAST/DATA_GROUP) for loop prevention and de-duplication. DATA_RELIABLE carries a 5-byte reliable prefix (message sequence + timestamp) and ACK a 4-byte echoed timestamp for RTT measurement. The BaseHeader has no flags or checksum field; only DATA_GROUP and the ACK payload carry a flags byte.

### 7.4 Maximum Frame Sizes

The LoRa PHY ceiling is 255 bytes. LoRaMesher additionally selects an **SF-derived default** for `max_packet_size` so that time-on-air — and therefore TDMA slot duration — stays within practical bounds at high spreading factors.

**SF-derived default (BW 125 kHz):**

| Spreading Factor | Default `max_packet_size` | LoRaWAN EU868 equivalent |
|------------------|---------------------------|--------------------------|
| SF7 | 242 bytes | DR5 |
| SF8 | 242 bytes | DR4 |
| SF9 | 115 bytes | DR3 |
| SF10 | 51 bytes | DR2 |
| SF11 | 51 bytes (LDRO) | DR1 |
| SF12 | 51 bytes (LDRO) | DR0 |

**Bandwidth scaling:** the BW125 value is multiplied by 2 for BW250 and by 4 for BW500, clamped to the 255-byte PHY ceiling.

**Authoritative helper:** `RadioConfig::GetMaxPacketSizeForSf(sf, bw_khz)` is the single source of truth and is usable by library code, tests, and downstream applications.

**Override semantics:** `max_packet_size` is an upper bound that is itself capped by the SF-derived limit: `LoRaMeshProtocol::Configure()` applies `min(max_packet_size, GetMaxPacketSizeForSf(sf, bw_khz))` for the live radio settings. A value below the cap is kept; a value above it (including the 255 default) is reduced to the cap. When the value was set with `LoRaMeshProtocolConfig::setMaxPacketSize()` and exceeds the cap, `Configure()` also logs a warning; values from the constructor are treated as defaults and are clamped silently. A value below 23 bytes, the size of a routing table frame with one entry, is rejected by `LoRaMeshProtocolConfig::Validate()`.

**Frame overheads (unchanged):** BaseHeader is 6 bytes. Sync beacons are 24 bytes total (6 base + 18 sync-specific) and always fit regardless of SF. DATA/DATA_BROADCAST messages carry an additional 4-byte DataHeader, so the maximum data payload for a given SF is `max_packet_size - 6 (BaseHeader) - 4 (DataHeader)`. Example: at SF10/BW125 the data payload is capped at 41 bytes. DATA_RELIABLE and acknowledged DATA_GROUP carry an extra 6-byte reliable prefix (reducing the payload cap by 6); DATA_GROUP uses a 5-byte extension (one extra flags byte versus broadcast).

**Enforcement:** the send calls for DATA, DATA_BROADCAST, DATA_RELIABLE and DATA_GROUP reject a payload whose frame would exceed `max_packet_size` (`kInvalidParameter`, or an invalid message id for the reliable calls) and queue nothing. With the largest `max_packet_size` of 255 the user payload is at most 245 bytes for DATA and DATA_BROADCAST, 244 for DATA_GROUP, 239 for DATA_RELIABLE and 238 for acknowledged DATA_GROUP.

**Routing fragmentation at high SF:** at SF10–SF12 the per-frame entry budget is smaller than `kMaxRoutingEntries = 22` (≈ 3 entries at SF12/BW125), so the routing layer fragments the table across superframes — see §4.6.

---

## 8. Error Handling

### 8.1 Error Classification

#### 8.1.1 Protocol Errors
- **Invalid Message Type**: Unknown or corrupted message type
- **Checksum Failure**: Message integrity check failed
- **Timeout Errors**: Expected responses not received
- **State Violations**: Invalid state transitions

#### 8.1.2 Network Errors
- **Route Unavailable**: No path to destination
- **Network Partition**: Network split detected
- **Synchronization Loss**: TDMA timing lost
- **Slot Conflicts**: Multiple nodes using same slot

#### 8.1.3 Hardware Errors
- **Radio Failure**: LoRa module not responding
- **Transmission Failure**: Message send failed
- **Reception Corruption**: Received message corrupted
- **Resource Exhaustion**: Memory or buffer overflow

#### 8.1.4 Range Checks of Received Values

A handler checks every index and count of a frame against what the frame itself announces,
against fixed table sizes and against the slot table, before it changes any state. A frame that
fails is dropped as a whole, the handler returns an error, and a counter is incremented. No log
line is written above debug level. The same checks apply to a saved resume snapshot.
`NetworkService::GetRangeCheckFailureCount()` returns the count per check:

| Counter | Refused |
|---------|---------|
| `kSyncBeacon` | Sync beacon that fails the receiver validation of Section 3.2.4 |
| `kJoinResponse` | Join response for another network than the one asked, or `ACCEPTED` join response without a control slot index a member can hold |
| `kResumeSnapshot` | Resume snapshot with a value outside what the node can hold |

### 8.2 Error Recovery Mechanisms

The implementation uses a **Result-based error handling system** with the `LoraMesherErrorCode` enum.

#### 8.2.1 Error Code System (Actual Implementation)
```cpp
// From types/error_codes/loramesher_error_codes.hpp
enum class LoraMesherErrorCode {
    kSuccess = 0,
    kUnknownError,
    kConfigurationError,
    kTransmissionError,
    kReceptionError,
    kInvalidState,
    kHardwareError,
    kTimeout,
    kInvalidParameter,
    kBufferOverflow,
    kNotInitialized,
    kCrcError,
    kPreambleError,
    kSyncWordError,
    kFrequencyError,
    kCalibrationError,
    kMemoryError,
    kBusyError,
    kInterruptError,
    kModulationError,
    kInvalidArgument,
    kNotImplemented,
    kSerializationError
};

// Result class usage
Result SendMessage(const BaseMessage& message);  // Returns Result with error code
if (!result.IsSuccess()) {
    auto error = result.getErrorCode();
    // Handle specific error...
}
```

#### 8.2.2 Route Recovery (Actual Implementation)

Route recovery is handled through the routing table's inactive node removal:

```cpp
// From protocols/lora_mesh/routing/distance_vector_routing_table.cpp
size_t RemoveInactiveNodes(uint32_t current_time,
                           uint32_t route_timeout_ms,
                           uint32_t node_timeout_ms) {
    // Mark routes as inactive if they've timed out
    for (auto& node : nodes_) {
        if (node.IsExpired(current_time, route_timeout_ms) && node.is_active) {
            node.is_active = false;
            NotifyRouteUpdate(false, node.routing_entry.destination, 0, 0);
        }
    }

    // Remove nodes that have been inactive for too long
    // ... node removal logic
}
```

#### 8.2.3 Network Recovery (Actual Implementation)

Network recovery uses state machine transitions:

```cpp
// State-based recovery via SetState()
void SetState(ProtocolState state);

// Synchronization management
void SetSynchronized(bool synchronized);
void PerformTimingSynchronization();

// Network state reset
void ResetNetworkState();
```

Recovery flow when sync is lost:
1. Node detects sync beacon timeout
2. When the missed-beacon counter reaches 2 (two consecutive missed beacons, Section 5.9): expands all sync beacon slots to SYNC_BEACON_RX (may recover here). When it reaches 3, or 1 for a member with no beacon since its join: listens in every slot it would sleep in
3. When the counter reaches 5 (five consecutive missed beacons): transitions to `FAULT_RECOVERY` state
4. Clears stale routing information via `RemoveInactiveNodes()`
5. Resets synchronization state
6. Role NODE_ONLY: returns to `DISCOVERY` state to rejoin network. Role AUTO or NETWORK_MANAGER:
   starts the election backoff and, when it expires, sends an NM_CLAIM and enters `NM_ELECTION`
   (Section 5.9). A sync beacon heard in `FAULT_RECOVERY` cancels the election and starts the join
   with that beacon, for every role. A node with the NETWORK_MANAGER role therefore joins the
   manager it hears and does not create a second network.

#### 8.2.4 Task Supervision (Actual Implementation)

The implementation runs three tasks: the protocol task, the superframe task and the radio
event task. The protocol task also seals and checks the frames of a network with a key, and
the radio event task also handles the end of a frame sent with the interrupt-driven transmit.

Always on:
- Each task counts the passes of its loop. `GetTaskHealth()` reports the three counters, the
  time since the schedule last started a slot, and the watchdog timeout the live
  configuration needs.

Off by default:
- The tasks subscribe to the task watchdog of the platform (`withTaskWatchdog()`), which
  restarts the node when a task stops looping. Switch it on for a device nobody can restart
  by hand. It is off by default because a restart hides the fault on a device that is being
  debugged, and because an application callback that takes longer than about a second trips
  it.

The timeout the watchdog needs is derived by the node:

```
required = max(slot duration, 1 s) + 2 x time on air of the largest frame + 1 s
```

The number of slots in the superframe does not enter, because a task waits one slot at
most. An open superframe has the same slots. The node does not change the timeout of the
platform's watchdog. `Start()` fails with the needed value when the stated timeout is
shorter, and a member that joins a network with longer slots takes its tasks out of the
watchdog and reports it. A task leaves the watchdog while the protocol is paused or
stopped, while the radio sleeps (radio event task) and while the processor sleeps. With
listen windows (Section 5.8.5) the radio sleeps after the window of a listening slot, so
the radio event task is supervised during the windows only. The close of a window is
decided by the clock of the protocol task, never by a wake-up of the radio event task.

A watchdog restart is a processor reset. The protocol has no frame for it and the other
nodes see a node that went silent and joins again (Section 6). A node with a network key
keeps only its security record. It writes a new boot number before its first join, sends a
join request with a challenge made from that number, and takes its timing from the join
answer before it seals any frame (Section 6.5 for what a state store brings back).


---

## 9. Performance Characteristics

### 9.1 Timing Requirements

| Parameter | Minimum | Typical | Maximum | Units |
|-----------|---------|---------|---------|-------|
| Slot Duration | 500 | auto-calculated | 5000 | ms |
| Superframe Duration | 4000 | 8000 | 40000 | ms |
| Route Update Interval | 5000 | 10000 | 30000 | ms |
| Join Timeout | 13 | 13 | 13 | superframes |
| Sync Tolerance | 50 | 100 | 500 | ms |

### 9.2 Scalability Limits

| Parameter | Current Limit | Design Limit | Notes |
|-----------|---------------|--------------|-------|
| Network Size | 50 nodes | 65535 nodes | Limited by 16-bit node IDs |
| Slots per Superframe | configurable | 255 | Configurable via SuperframeConfig |
| Routes per Node | 40 | 255 | Memory-dependent (std::array size) |
| Message Queue Depth | 10 | 255 | Per-slot queue |
| Hop Count Limit | 5 (default `max_hops`) | 15 | Bounds the network depth and prevents routing loops. Section 6.3.1 |

### 9.3 LoRa Air Time Calculations

| Frame Size | SF7 | SF8 | SF9 | SF10 | SF11 | SF12 |
|------------|-----|-----|-----|------|------|------|
| 24 bytes (Sync Beacon) | 62ms | 113ms | 206ms | 371ms | 823ms | 1483ms |
| 50 bytes | 98ms | 175ms | 329ms | 616ms | 1315ms | 2302ms |
| 100 bytes | 174ms | 308ms | 554ms | 1026ms | 2216ms | 3940ms |
| 200 bytes | 318ms | 564ms | 1005ms | 1845ms | 4018ms | 7217ms |
| 255 bytes | 400ms | 707ms | 1250ms | 2296ms | 5001ms | 9019ms |

*Calculated with `airtime::CalculateTimeOnAirMs` (`utils/lora_airtime.hpp`) for BW=125kHz, CR=4/5, an 8-symbol preamble, CRC on, explicit header, and Low Data Rate Optimization on at SF11 and SF12. Frames above the SF-derived `max_packet_size` (Section 7.4) are not sent with the default configuration. Optimized sync beacons significantly reduce air time and power consumption.*

### 9.4 Memory Usage

#### 9.4.1 Static Memory (per node)
- **Protocol State**: ~100 bytes
- **Configuration**: ~200 bytes  
- **Service Objects**: ~500 bytes
- **Total Static**: ~800 bytes

#### 9.4.2 Dynamic Memory (per node)
- **Routing Table**: ~50 routes × ~24 bytes (in-memory with link stats) = ~1.2KB
- **Message Queues**: ~10 messages × 255 bytes = 2.5KB
- **Network State**: ~300 bytes
- **Total Dynamic**: ~4KB (approximate, depends on configuration)

#### 9.4.3 Message Pool

The node allocates one pool at start and takes every received, queued and forwarded frame and every radio event from it. `setMessagePoolEnabled(false)` selects one heap allocation per frame instead, a path kept for one release as a fallback. The frames on the air are the same in both.

- **Message blocks**: `setMessagePoolBlocks()`, or by default `RADIO_QUEUE_SIZE (10) + 4 × (queue limit (10) + 1) + 2 = 56`: the receive queue, the four transmit queues with one frame put back each, one frame with the radio task and one being sent.
- **Block size**: one `StoredMessage` (header, pre-send callback, payload size and a pointer to the payload) followed by room for the largest payload the node allows, `max_packet_size` (after the cap of the spreading factor) minus the 6 byte header. On ESP32 a block is 36 bytes plus that payload, rounded up to 4, plus one byte of state: 273 bytes for 242 byte packets, 149 for 115, 85 for 51. A frame is built and handled as a `BaseMessage`, which has room for 255 payload bytes, and is copied into a block when it is queued and out of it when it is sent or processed.
- **Event blocks**: `RADIO_QUEUE_SIZE + 2 = 12`.
- **Total** on ESP32 with the default 56 blocks, the two full-size blocks included: about 16.2 KB for 242 byte packets (SF7, SF8), 9.1 KB for 115 (SF9), 5.6 KB for 51 (SF10 to SF12). With 255 byte packets every block is full size: 16.8 KB.
- **Frames longer than a block**: a pool with short message blocks also has two full-size blocks (293 bytes each on ESP32). A frame longer than the node's `max_packet_size`, received from a node that allows more or handed to `SendMessage()` by the application, takes one of them and is handled as before. With both in use such a frame is dropped and counted (`long_messages.exhausted_count`). Short blocks are used only when they save more memory than the two full-size blocks take.
- **Exhaustion**: a request that finds no free block returns an error and is counted. The frame is dropped. The node does not wait and does not use the heap in its place.

**Working memory.** At `Start()` the node also reserves, for a routing table of `max_network_nodes` entries, the buffers it works with while it runs: two copies of the routing table (expected routing messages, slot table rebuild), the two lists the routing slice is built from, the slice itself (24 entries) and the list of join requests that wait for the next superframe. A change of the network (formation, join, leave, route change) then takes no memory from the heap. Calls of the application that return a copy (`GetRoutingTable()`, `GetNetworkNodes()`) allocate that copy.

#### 9.4.4 Total Memory Footprint
- **ESP32 Usage**: Fits comfortably within ESP32's 520KB SRAM
- **Acceptable for**: ESP32 with >100KB RAM available

### 9.5 Duty Cycle Ledger

Every node keeps an account of its own time on air. It is local to the node:
nothing about it is sent, and it does not change the schedule.

- **What is counted.** Every frame the hardware layer hands to the radio
  successfully: sync beacons, routing tables, join frames, data,
  acknowledgements and forwarded frames. The time on air is computed with
  `airtime::CalculateTimeOnAirUs` (`utils/lora_airtime.hpp`) from the radio
  configuration and the frame length, rounded up to a microsecond. The radio
  is not read.
- **Window.** A sliding window, one hour by default (the reference period of
  the European sub-band rules), configurable from 1 s to 24 h.
- **Limit.** A share of the window, 1 % by default. `window × limit` is the
  budget: 36 s per hour with the defaults.
- **Resolution.** The window is kept in 60 buckets plus the bucket in
  progress, in fixed memory (about 300 bytes). The account spans between one
  window and one window plus one bucket (one minute with the default window),
  so the reported airtime is never below the airtime of the last window.
- **Clock.** The 32-bit millisecond tick counter. The time since the bucket
  in progress began is the unsigned difference of two readings, so the
  account stays right across the wrap of the counter (every 49.7 days) and
  after any silence. A reading up to one window older than the last one
  changes nothing.
- **Reported values.** Airtime in the window, the budget, the airtime as a
  share of the window and as a share of the budget, and the time until a
  frame of a given length fits the budget (0 when it fits now, no finite
  value when the frame alone exceeds the budget).
- **What is held back.** A frame of a discovery slot (a join request, a
  join answer, a forwarded join frame, an election claim) that does not
  fit the budget stays at the head of its queue and is tried again in the
  node's next discovery slot. It is delayed, not dropped: it leaves when
  enough earlier airtime has left the window. A joiner whose answer waits
  sees an unanswered request and asks again after its usual pause. On by
  default, with the limit of the ledger.
- **What is never held.** Sync beacons, routing frames, data frames,
  acknowledgements and forwarded data are sent on schedule whatever the
  account says. When these frames alone are past the budget, holding join
  frames would keep every new node out without bringing the node under
  the limit, so discovery slot frames are sent as well, and the node logs
  one `DUTY over limit` warning per window: the configuration cannot meet
  the limit.
- **What this guarantees.** The airtime of a node inside one window, by
  counting, stays within the limit as long as its beacons, routing frames
  and data fit the limit by themselves. The Network Manager sizes the
  superframe for exactly that (Section 5.8) when `target_duty_cycle` is
  not above the limit. Both are 1 % by default.
- **What it does not guarantee.** A reading over a window shorter than the
  configured one: the node can send a whole window's budget in a burst.
  A limit per sub-band. Airtime sent before a reset or a deep sleep. A
  node whose application fills its data slots beyond the plan, or whose
  limit is set below `target_duty_cycle`.
- **Reported values of the hold.** `held_frames` and `holding` in
  `DutyCycleStatus`, one `DUTY hold start` line at INFO when the first
  frame waits and one `DUTY hold end` line when a discovery slot frame
  fits again.
- **Limits of the account.** It lives in RAM: it starts empty after a reset
  and after a wake-up from deep sleep. It counts one limit for the whole
  node and does not separate sub-bands. A frame that the radio reports as
  failed is not counted.

`target_duty_cycle` (Section 5.8) is a different thing: it sizes the superframe
so that the planned airtime of the Network Manager stays under a target. The
ledger shows what a node really sent.

---

## 10. Future Work and Research Directions

### 10.1 Open Research Questions

#### 10.1.1 Join Message Forwarding
**Problem**: Evaluate how join_request and join_response should be forwarded through the network. Multiple devices would receive the message and we need to ensure that only one message is forwarded.

**Research Direction**: 
- Use next_hop when joining a network to prevent duplicate forwarding
- Implement forwarding priority based on link quality or hop count
- Develop collision detection mechanisms for join message forwarding

#### 10.1.2 Superframe Initiation Timing
**Problem**: Evaluate how the superframe is being started when a sync beacon is received.

**Research Direction**:
- Analyze timing accuracy requirements for superframe alignment
- Develop adaptive timing correction algorithms
- Study impact of propagation delay on superframe synchronization

#### 10.1.3 Requests in the First Discovery Slot
**Known limit of 3.0.0**: A join request through a sponsor and a timing renewal request both use the first discovery slot of the superframe, and the answer or the forward of a sponsor uses the next one. The slot is fixed and not drawn at random (Section 6.3.3), and the first retry of a join waits at most one drawn superframe. A node that joins through a sponsor can therefore lose a try while the manager answers a renewal of the timing proof (Section 3.4.3.1). Each such collision delays the join by 2 to 4 superframes.

**Planned for 3.1**:
- Spread these requests and their answers over the discovery slots with a random draw
- Spread the first retries over more superframes

### 10.2 Implementation and Testing Requirements

#### 10.2.1 Critical Testing Needs
- **Collision Mitigation Testing**: Test the collision mitigation in a separate test to ensure this works, as it is a really critical part of the code
- **Multi-Node Network Simulation**: Validate protocol behavior in 2-50 node networks
- **Real-World Deployment**: Field testing in various environmental conditions

#### 10.2.2 Regulatory Compliance
- **Duty Cycle Configuration**: Ensure regulations compliance with configurable duty cycle limits
- **Duty Cycle Enforcement**: the node holds back discovery slot frames that do not fit the budget of Section 9.5. Beacons, routing frames and data are never held. One account per sub-band is not implemented
- **Power Output Control**: Adaptive power control to meet regional regulations
- **Frequency Management**: Dynamic frequency selection within ISM bands

### 10.3 System Architecture Evolution

#### 10.3.1 Service Decomposition
**Problem**: Separate network_service.cpp into different files. 

**Research Direction**:
- **Superframe Service**: Slot allocations inside the superframe_service
- **Routing Service**: Distance-vector routing logic separation
- **Join Management Service**: Dedicated service for network joining
- **Power Management Service**: Battery-aware scheduling and power optimization

#### 10.3.2 Advanced Power Management
- **Battery-Aware Scheduling**: Dynamic slot allocation based on battery levels
- **Network-Wide Power Optimization**: Coordinated power saving across all nodes
- **Emergency Wake-Up Protocols**: Critical message delivery during sleep periods
- **Measured Boot Time**: Learn each node's boot time to shorten the deep-sleep wake margin of
  Section 5.8.4

### 10.4 Protocol Extensions

#### 10.4.1 Security Enhancements
- **Message Authentication**: Cryptographic message integrity
- **Key Distribution**: Secure key exchange mechanisms
- **Network Access Control**: Authentication for network joining

#### 10.4.2 Quality of Service
- **Priority-Based Routing**: Different service levels for message types
- **Bandwidth Allocation**: Guaranteed bandwidth for critical applications
- **Latency Optimization**: Real-time message delivery guarantees

#### 10.4.3 Scalability Improvements
- **Hierarchical Network Management**: Multiple network managers for large networks
- **Network Clustering**: Logical network partitioning for improved scalability
- **Inter-Network Communication**: Bridge protocols between multiple mesh networks

### 10.5 Performance Optimization

#### 10.5.1 Adaptive Algorithms
- **Dynamic Slot Allocation**: Real-time adjustment based on traffic patterns
- **Intelligent Route Selection**: Machine learning for optimal path selection
- **Predictive Maintenance**: Proactive detection of network issues

#### 10.5.2 Energy Efficiency Research
- **Ultra-Low Power Modes**: Sub-milliwatt sleep states
- **Energy Harvesting Integration**: Solar/RF energy harvesting support
- **Lifetime Prediction**: Battery life estimation and optimization

### 10.6 Planned Message Types and Protocols

This section documents message types and protocols that are specified but not yet implemented.

#### 10.6.1 Data Message Extensions

**DATA_BROADCAST (0x12)** — **Implemented**: Network-wide broadcast using TTL-based controlled flooding.
- Broadcast addressing uses destination `0xFFFF`
- Each node delivers to application layer AND forwards with TTL-1
- Loop prevention via TTL field (default 10) and per-source sequence number
- De-duplication: unified 32-entry circular cache shared with unicast DATA messages
- API: `LoraMesher::SendBroadcast(std::span<const uint8_t>)`
- See Section 3.2.6 for wire format details

**DATA_RELIABLE (0x13)** — **Implemented**: Acknowledged point-to-point delivery with bounded retransmission and a per-message outcome (delivered with RTT, or failed). See Section 3.2.6.

**DATA_GROUP (0x14) / ACK (0x21)** — **Implemented**: Group multicast via member-gated flooding with local (per-node) group membership (`JoinGroup`/`LeaveGroup`), plus library-generated ACKs for reliable unicast and per-recipient group acknowledgement. See Sections 1.2.1 and 3.2.6.

**Routed (non-flood) multicast and mesh-wide membership propagation** — **Planned**: the current group implementation floods and keeps membership local. Propagating group membership across the mesh (e.g. via routing-table or a dedicated membership message) would enable routed multicast and guaranteed delivery to a known member set.

#### 10.6.2 HELLO Message Protocol
```cpp
// Planned neighbor discovery message
HELLO = 0x31,  // Hello packet for neighbor discovery (reserved)

struct HelloMessage {
    // Standard message header (6 bytes)
    AddressType destination;     // Broadcast or target (2 bytes)
    AddressType source;          // Sending node address (2 bytes)
    MessageType type = HELLO;    // Message type 0x31 (1 byte)
    uint8_t payload_size;        // Size of hello payload (1 byte)

    // Hello-specific fields
    uint32_t timestamp;          // Transmission timestamp (4 bytes)
    uint8_t sequence_number;     // Message sequence for tracking (1 byte)
    uint8_t link_quality;        // Local link quality assessment (1 byte)
};
```

**Purpose**: HELLO messages will enable neighbor discovery and link quality assessment separate from routing table updates.

#### 10.6.3 Discovery Message Protocol
```cpp
// Planned discovery messages (proposed codes)
DISCOVERY_REQUEST = 0x47,   // Explicit network discovery request (planned)
DISCOVERY_RESPONSE = 0x48,  // Response with network information (planned)

struct DiscoveryRequest {
    uint8_t messageType;     // DISCOVERY_REQUEST (0x47)
    uint16_t nodeId;         // Discovering node ID
    uint8_t capabilities;    // Node capabilities
    uint8_t preferredRole;   // Preferred network role
    uint8_t maxHops;         // Maximum network diameter
    uint8_t checksum;        // Message integrity
};

struct DiscoveryResponse {
    uint8_t messageType;     // DISCOVERY_RESPONSE (0x48)
    uint16_t managerId;      // Network manager ID
    uint16_t networkId;      // Network identifier
    uint8_t networkSize;     // Number of active nodes
    uint8_t availableSlots;  // Number of free slots
    uint8_t networkQuality;  // Overall network quality
    uint32_t uptime;         // Network uptime
    uint8_t checksum;        // Message integrity
};
```

**Purpose**: Explicit discovery messages will allow nodes to actively query for available networks instead of passively waiting for sync beacons.

**Note**: Original type code 0x24 was reassigned because 0x24 is reserved. The proposed code 0x47 for DISCOVERY_REQUEST also conflicts with NM_CLAIM (0x47, now implemented). New type codes must be allocated if this protocol is implemented.

#### 10.6.4 Network Manager Election Protocol

`NM_CLAIM = 0x47` is now implemented (see Section 5.9 and Section 3.2.5). No further election messages are planned.

#### 10.6.5 Configuration Parameters

`min_sleep_fraction` (default 30%) is **implemented**. It ensures a minimum percentage of superframe slots are reserved for sleep. Configured via `config.setMinSleepFraction(0.30f)` (range 0.0–0.9).

`link_quality_ewma_alpha` (default 0.30) is **implemented**. EWMA smoothing factor for link quality tracking. Higher values make quality respond faster to changes. Configured via `config.setLinkQualityEwmaAlpha(0.30f)` (range 0.05–0.95).

`consecutive_missed_for_inactivation` (default 10) is **implemented**. Number of consecutive superframes without a routing message before a direct neighbor is marked inactive. Configured via `config.setConsecutiveMissedForInactivation(10)` (range 4–30).

`min_consecutive_for_reactivation` (default 2) is **implemented**. Number of consecutive routing message receptions required before an inactive route is re-activated (hysteresis). Configured via `config.setMinConsecutiveForReactivation(2)` (range 1–10).

```cpp
// Remaining planned additions
uint32_t sync_tolerance_ms;    // Acceptable sync drift (ms) — not yet implemented
```

**Purpose**: These parameters will enable fine-grained control over synchronization accuracy and power management.

#### 10.6.6 Frame Header Extensions

TTL and sequence number are now implemented in the DataHeader extension (see Section 3.2.6) for DATA, DATA_RELIABLE, DATA_GROUP, DATA_BROADCAST, and ACK messages. Remaining planned additions to the BaseHeader:

```cpp
// Remaining planned fields
uint8_t flags;           // Protocol flags (ACK required, priority, etc.)
uint8_t checksum;        // XOR checksum of entire frame
```

#### 10.6.7 Routing Algorithm Enhancements

**Weighted Cost Metric** (Implemented):

A composite cost formula combining hop count and link quality has been implemented.
See Section 4.1 for details on the `CalculateRouteCost()` function and `IsBetterRouteThan()` method.

**EWMA Link Quality and Re-activation Hysteresis** (Implemented):

EWMA-based link quality tracking and hysteresis-based re-activation are implemented.
See Section 4.3 for details on EWMA quality calculation, multi-hop quality capping, and the `recovery_counter` mechanism.

**Direct Neighbor Stability Enhancements** (Implemented):

Mitigations for the direct neighbor abandonment cascade (see Section 4.3):

- **Weighted bottleneck quality**: Replaced `min(local, remote)` with `(min × 7 + avg × 3) / 10` for bidirectional links. At local=63, remote=238: result=89 (cost=736) preserves the direct link vs 3-hop (cost=882), while still penalizing true asymmetry
- **Hard unidirectional penalty**: Quality is set to 1 (minimum) when a link is confirmed unidirectional, producing cost=65535 (maximum). This ensures any bidirectional alternative is always preferred

**Explicit Route Poisoning**:
```cpp
// Planned function for route invalidation
void BroadcastRoutePoison(AddressType destination) {
    RoutingTableEntry poison_entry;
    poison_entry.destination = destination;
    poison_entry.hop_count = 255;      // INFINITE_HOPS
    poison_entry.link_quality = 0;
    BroadcastRoutingUpdate(poison_entry);
}
```

**True Split Horizon**:
```cpp
// Planned: Filter by next_hop instead of destination
std::vector<RoutingTableEntry> GetRoutingEntriesWithSplitHorizon(
    AddressType target_node) const {
    std::vector<RoutingTableEntry> entries;
    for (const auto& node : nodes_) {
        if (node.is_active && node.next_hop != target_node) {
            entries.push_back(node.ToRoutingTableEntry());
        }
    }
    return entries;
}
```

**Multi-Metric Route Selection** (Planned):

**Enhanced Metrics Framework**:
The current implementation prepares infrastructure for sophisticated routing algorithms:

```cpp
struct AdvancedRoutingMetrics {
    uint8_t hop_count;              // Current: hop count (implemented)
    uint8_t link_quality;           // Current: signal quality (implemented)
    uint8_t delivery_success_rate;  // Future: message delivery statistics
    uint16_t latency_ms;            // Future: round-trip time measurements
    uint8_t load_factor;            // Future: route congestion metrics
    uint32_t last_success_time;     // Future: route freshness tracking
};
```

**Planned Advanced Features**:
1. **Delivery Success Tracking**: Monitor successful message delivery per route
2. **Latency-Aware Routing**: Factor in round-trip times for route selection
3. **Load Balancing**: Distribute traffic across equal-cost paths
4. **Adaptive Route Selection**: Dynamic routing based on network conditions
5. **Congestion Detection**: Identify and avoid overloaded routes

**Route Selection Algorithm (Future)**:
```cpp
AddressType FindNextHop(AddressType destination) const {
    // Multi-metric route evaluation
    float best_score = 0;
    AddressType best_next_hop = 0;

    for (const auto& route : available_routes) {
        float score = CalculateRouteScore(route);
        if (score > best_score) {
            best_score = score;
            best_next_hop = route.next_hop;
        }
    }

    return best_next_hop;
}

float CalculateRouteScore(const Route& route) {
    // Weighted multi-metric scoring
    float hop_score = (256.0 - route.hop_count) / 256.0;
    float quality_score = route.link_quality / 255.0;
    float delivery_score = route.delivery_success_rate / 100.0;
    float latency_score = 1.0 / (1.0 + route.latency_ms / 1000.0);

    return (hop_score * 0.2) + (quality_score * 0.3) +
           (delivery_score * 0.4) + (latency_score * 0.1);
}
```

#### 10.6.8 Fault Recovery Protocol (Planned)

Network partition recovery using explicit route poisoning (ROUTE_POISON messages with infinite metric) and healing beacons (NETWORK_HEALING_BEACON). Currently, partition recovery relies on timeout-based route aging and state machine transitions to FAULT_RECOVERY → DISCOVERY.

---

## 11. Conclusion

The LoRaMesher protocol provides a robust, scalable solution for LoRa mesh networking with the following key features:

### Core Capabilities (Implemented)
- **Distance-Vector Routing**: Link quality-based route selection with timeout-based route aging
- **TDMA Coordination**: Superframe-based slot allocation with deterministic control slot ordering
- **Multi-Hop Synchronization**: Hop-layered sync beacon forwarding with propagation delay compensation
- **Sponsor-Based Joining**: Nodes beyond Network Manager range can join via intermediate sponsor nodes
- **Broadcast Messaging**: TTL-based flooding with de-duplication for network-wide data delivery
- **Reliable Delivery**: Acknowledged point-to-point delivery with bounded retransmission and per-message delivery/RTT outcomes
- **Group Multicast**: Member-gated flooding with local group membership and optional per-recipient acknowledgement
- **Loop Prevention**: TTL and sequence numbers in data messages prevent routing loops

### Technical Specifications
- **BaseHeader Size**: 6 bytes (destination, source, type, payload_size)
- **Sync Beacon Size**: 24 bytes total (6 base + 18 sync-specific)
- **Maximum Data Payload**: 245 bytes (255-byte frame - 6 BaseHeader - 4 data header extension)
- **Route Timeout**: Default 180,000 ms (3 minutes)
- **Memory Footprint**: Designed for resource-constrained MCUs; fits within ESP32's available SRAM

### Implementation Notes
This specification has been synchronized with the actual codebase as of version 1.7. Several features documented in earlier versions are marked as planned in Section 10:

**v1.7 Changelog**:
- **EWMA link quality** (Section 4.3): Uses deferred decay — quality only degrades when a message is actually missed, ensuring perfect reception converges to ~255. Configurable via `setLinkQualityEwmaAlpha()`.
- **Re-activation hysteresis** (Section 4.3): Routes must receive `min_consecutive_for_reactivation` (default 2) consecutive messages before re-activation, preventing oscillation on marginal links.
- **Multi-hop quality capping** (Section 4.3): Multi-hop cascade uses `min()` cap instead of quality halving; EWMA provides smooth degradation.
- **Link quality configuration** (Section 10.6.5): New parameters `link_quality_ewma_alpha`, `consecutive_missed_for_inactivation`, `min_consecutive_for_reactivation`.

**v1.6 Changelog**:
- **NM_ELECTION state** (Section 2.2): New state added; node broadcasts NM_CLAIM and waits for counter-claims before calling `CreateNetwork()`.
- **NM_CLAIM message** (Section 3.2.5): `NM_CLAIM = 0x47` implemented with 4-byte payload carrying `election_priority`, `network_node_count`, and `network_id`.
- **Network Manager election algorithm** (Section 5.9): Full staggered-backoff election with weighted priority (role + address component). Replaces the "planned but not implemented" placeholder.

**v1.5 Changelog**:
- **Route re-activation fix** (Section 4.3): `UpdateRoute()` no longer overwrites an inactive route with a worse advertisement; the existing (better) route is preserved and the node is simply re-activated. Prevents false `max_hops` inflation that shifted the superframe structure.
- **`GetMaxHopsFromRoutingTable()` fix**: Inactive nodes are now skipped so stale hop counts cannot inflate the NM's `current_network_depth_`.
- **`min_sleep_fraction` configuration** (Section 5.8.2): New parameter (default 30%) guarantees a minimum sleep budget in large dense networks where the TX-duty-cycle formula alone would produce zero sleep slots.
- Frame header fields (Flags, TTL, Sequence Number, Checksum)
- Explicit route poisoning and network healing beacons
- Hop count as primary routing metric
- Explicit discovery request/response messages

The protocol is specifically designed for embedded systems with limited resources while maintaining the flexibility to scale to larger networks.

**Current Status**: Core protocol implemented. See Section 10 for planned enhancements and research directions.