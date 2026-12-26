/-
  LoRaMesher.Fsm.Node
  Per-node protocol state machine: discovery, joining, fault recovery,
  network manager election, claim handling and role changes. Mirrors the
  decision logic of `NetworkService` and of the protocol task
  (src/protocols/lora_mesh/services/network_service.cpp and
  src/protocols/lora_mesh_protocol.cpp, commit 6f8ef0a).

  Timers are abstracted to events ("the deadline was reached"). What is kept
  exact: which state each handler accepts, every comparison that decides a
  role or a state, and every field a handler writes.
-/
import LoRaMesher.Fsm.Election

namespace LoRaMesher.Fsm

/-- `ProtocolState`, src/types/protocols/lora_mesh/protocol_state.hpp:16-24. -/
inductive PState where
  | initializing
  | discovery
  | joining
  | normalOperation
  | networkManager
  | faultRecovery
  | nmElection
  deriving DecidableEq, Repr

/-- `JoinResponseHeader::ResponseStatus`. -/
inductive JoinStatus where
  | accepted
  | rejected
  | retryLater
  deriving DecidableEq, Repr

/-- The frames that decide state and role. Fields are the ones the handlers
    read. -/
inductive Msg where
  /-- SYNC_BEACON: transmitter, network manager, network id. -/
  | syncBeacon (src nm : Addr) (netId : UInt16)
  /-- NM_CLAIM: claimant, priority, network id. -/
  | nmClaim (src : Addr) (prio : UInt8) (netId : UInt16)
  /-- JOIN_REQUEST: joiner, destination, sponsor, next hop. -/
  | joinRequest (src dest sponsor nextHop : Addr)
  /-- JOIN_RESPONSE: manager, destination, target, next hop, status, network
      id, control slot index. -/
  | joinResponse (src dest target nextHop : Addr) (status : JoinStatus) (netId : UInt16)
      (ctrl : UInt8)
  deriving DecidableEq, Repr

/-- Which variant of the firmware is modelled. `firmware` is the audited
    commit. Each flag switches one proposed fix on. `mergeEnabled` is
    `kNetworkMergeEnabled` (network_service.hpp:56, `false` in the audited
    commit). -/
structure Cfg where
  mergeEnabled : Bool := false
  /-- Fix: non-overlapping priority ranges (`computeElectionPriorityFixed`). -/
  fixPriority : Bool := false
  /-- Fix: break equal priorities by address (`yieldsToFixed`). -/
  fixTie : Bool := false
  /-- Fix: a manager answers a JOIN_REQUEST only in NETWORK_MANAGER state and
      only when it is the destination. A joiner accepts a JOIN_RESPONSE only
      from the manager and network it is joining. -/
  fixJoin : Bool := false
  /-- Fix: a role change to NODE_ONLY cancels a running election. -/
  fixRole : Bool := false

def Cfg.firmware : Cfg := {}
def Cfg.fixed : Cfg :=
  { fixPriority := true, fixTie := true, fixJoin := true, fixRole := true }

/-- The fields of `NetworkService` that decide state and role. -/
structure Node where
  addr : Addr
  role : Role
  state : PState := .initializing
  /-- `network_id_`, 0 means unknown. -/
  networkId : UInt16 := 0
  /-- `network_manager_`. -/
  networkManager : Addr := 0
  /-- `election_priority_`, 0xFF after a reset. -/
  electionPriority : UInt8 := 0xFF
  /-- `election_deadline_ms_.has_value()`. -/
  electionPending : Bool := false
  /-- `surrendered_in_election_`. -/
  surrendered : Bool := false
  /-- `surrender_discovery_retries_`. -/
  surrenderRetries : UInt8 := 0
  /-- `selected_sponsor_`. -/
  selectedSponsor : Addr := 0
  /-- `no_received_sync_beacon_count_`. -/
  missedBeacons : UInt8 := 0
  /-- `my_control_slot_index_`. -/
  controlSlot : UInt8 := 0xFF
  networkFound : Bool := false
  networkCreator : Bool := false
  deriving DecidableEq, Repr

def prioOf (cfg : Cfg) (role : Role) (addr : Addr) : UInt8 :=
  if cfg.fixPriority then computeElectionPriorityFixed role addr
  else computeElectionPriority role addr

/-- `their_priority < election_priority_` (network_service.cpp:4127, 4182),
    or its fixed form. -/
def yields (cfg : Cfg) (n : Node) (theirPrio : UInt8) (theirAddr : Addr) : Bool :=
  if cfg.fixTie then yieldsToFixed ⟨n.electionPriority, n.addr⟩ ⟨theirPrio, theirAddr⟩
  else yieldsTo ⟨n.electionPriority, n.addr⟩ ⟨theirPrio, theirAddr⟩

/-- `their_priority > election_priority_` (network_service.cpp:4203), or its
    fixed form. -/
def outranks (cfg : Cfg) (n : Node) (theirPrio : UInt8) (theirAddr : Addr) : Bool :=
  if cfg.fixTie then yieldsToFixed ⟨theirPrio, theirAddr⟩ ⟨n.electionPriority, n.addr⟩
  else decide (theirPrio > n.electionPriority)

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ResetNetworkState
/-- network_service.cpp:3877-3943, `ResetNetworkState` (cold start). -/
def reset (n : Node) : Node := { addr := n.addr, role := n.role }

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::CreateNetwork
/-- network_service.cpp:1445-1541, `CreateNetwork`. `rnd` is
    `GetRTOS().GetRandom() & 0xFFFF`. Failures of the superframe service are
    not modelled. Note that `election_deadline_ms_` is not touched. -/
def createNetwork (cfg : Cfg) (rnd : UInt16) (n : Node) : Node :=
  { n with
    electionPriority := prioOf cfg n.role n.addr
    surrendered := false
    surrenderRetries := 0
    networkId :=
      if n.networkId == 0 then
        (if (n.addr ^^^ rnd) == 0 then n.addr else n.addr ^^^ rnd)
      else n.networkId
    networkManager := n.addr
    networkFound := true
    networkCreator := true
    controlSlot := 0
    state := .networkManager }

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::StartDiscovery
/-- network_service.cpp:659-709, `StartDiscovery`, without the warm restart
    branch. -/
def startDiscovery (cfg : Cfg) (rnd : UInt16) (n : Node) : Node :=
  let n := { n with networkFound := false, networkCreator := false, selectedSponsor := 0 }
  if n.role = .networkManager then createNetwork cfg rnd n
  else { n with state := .discovery }

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::StartElectionBackoff
/-- network_service.cpp:4003-4047, `StartElectionBackoff`. -/
def startElectionBackoff (cfg : Cfg) (n : Node) : Node :=
  if n.role = .nodeOnly then { n with electionPending := false }
  else { n with electionPriority := prioOf cfg n.role n.addr, electionPending := true }

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::SendNMClaim
/-- network_service.cpp:4075-4098, `SendNMClaim`. -/
def claimOf (n : Node) : Msg := .nmClaim n.addr n.electionPriority n.networkId

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::CheckElectionBackoff
/-- network_service.cpp:4059-4073, `CheckElectionBackoff` when the deadline
    has been reached. -/
def electionBackoffExpired (n : Node) : Node × List Msg :=
  if n.state ≠ .faultRecovery || !n.electionPending then (n, [])
  else ({ n with electionPending := false, state := .nmElection }, [claimOf n])

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessNMClaim
/-- The surrender block shared by network_service.cpp:4133-4148,
    4187-4202. -/
def surrender (n : Node) (netId : UInt16) : Node :=
  { n with
    networkId := if netId != 0 then netId else n.networkId
    surrendered := true
    networkFound := false
    networkCreator := false
    selectedSponsor := 0
    state := .discovery }

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::PerformDiscovery
-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::ProtocolTaskFunction (state effects only)
/-- network_service.cpp:2878-2938, `PerformDiscovery` when the discovery
    window has ended (protocol task, lora_mesh_protocol.cpp:1196-1203), without
    the warm restart branch. -/
def discoveryTimeout (cfg : Cfg) (rnd : UInt16) (n : Node) : Node :=
  if n.state ≠ .discovery then n
  else if n.role = .nodeOnly then n
  else if n.surrendered then
    if n.surrenderRetries < 5 then { n with surrenderRetries := n.surrenderRetries + 1 }
    else
      let n := { n with surrendered := false, surrenderRetries := 0 }
      if n.role = .networkManager then
        startElectionBackoff cfg { n with state := .faultRecovery }
      else createNetwork cfg rnd n
  else createNetwork cfg rnd n

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::PerformJoining
/-- network_service.cpp:2940-2956, `PerformJoining` when the join timeout has
    elapsed. -/
def joinTimeout (n : Node) : Node :=
  if n.state = .joining then { n with state := .faultRecovery } else n

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::ProtocolTaskFunction (state effects only)
/-- lora_mesh_protocol.cpp:1214-1230: the protocol task wakes in
    FAULT_RECOVERY, the backoff has not expired. Without a pending election the
    node restarts discovery. -/
def taskTick (cfg : Cfg) (rnd : UInt16) (n : Node) : Node :=
  if n.state = .faultRecovery && !n.electionPending then startDiscovery cfg rnd n else n

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::PerformNMElection
/-- network_service.cpp:2969-2993, `PerformNMElection` when the counter-claim
    window (two slots) has closed. -/
def electionWindowClosed (cfg : Cfg) (rnd : UInt16) (n : Node) : Node :=
  if n.state ≠ .nmElection then n
  else if n.surrendered then
    { n with networkFound := false, networkCreator := false, selectedSponsor := 0,
             state := .discovery }
  else if cfg.fixRole && n.role = .nodeOnly then
    { n with networkFound := false, networkCreator := false, selectedSponsor := 0,
             state := .discovery }
  else createNetwork cfg rnd n

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::HandleSuperframeStart
/-- network_service.cpp:3536-3561, `HandleSuperframeStart` in
    NORMAL_OPERATION when no beacon arrived for the superframe.
    `kMaxNoReceivedSyncBeacons` is 5. -/
def superframeNoBeacon (cfg : Cfg) (n : Node) : Node :=
  if n.state ≠ .normalOperation then n
  else
    let n := { n with missedBeacons := n.missedBeacons + 1 }
    if n.missedBeacons ≥ 5 then startElectionBackoff cfg { n with state := .faultRecovery }
    else n

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessNMClaim
/-- network_service.cpp:4108-4218, `ProcessNMClaim`, without the warm
    restart branch. -/
def processNMClaim (cfg : Cfg) (n : Node) (src : Addr) (prio : UInt8) (netId : UInt16) :
    Node × List Msg :=
  if n.state = .networkManager then
    if yields cfg n prio src then (surrender n netId, [])
    else (n, [claimOf n])
  else if n.state ≠ .faultRecovery && n.state ≠ .nmElection then (n, [])
  else if yields cfg n prio src then
    (surrender { n with electionPending := false } netId, [])
  else if outranks cfg n prio src && n.state = .faultRecovery && n.electionPending then
    electionBackoffExpired n
  else (n, [])

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::StartJoining
/-- network_service.cpp:1098-1134, `StartJoining`. -/
def startJoining (n : Node) : Node :=
  if n.state = .normalOperation then n
  else { n with state := .joining, networkFound := true, networkCreator := false }

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessSyncBeacon
/-- network_service.cpp:3109-3424, `ProcessSyncBeacon`. Not modelled: the
    plausibility check, the "too soon after the previous beacon" filter (both
    only drop beacons), timing synchronisation, routes, the warm restart
    branch. A member forwards the beacon (`ForwardSyncBeacon`), abstracted to
    "may forward". -/
def processSyncBeacon (cfg : Cfg) (n : Node) (src nm : Addr) (bid : UInt16) :
    Node × List Msg :=
  if n.state = .networkManager then
    if n.networkId != 0 && bid != 0 && bid != n.networkId && cfg.mergeEnabled then
      (n, [claimOf n])
    else (n, [])
  else if n.state = .initializing then (n, [])
  else if n.networkId != 0 && bid != 0 && bid != n.networkId &&
      (n.state = .normalOperation || n.state = .joining) then (n, [])
  else
    let n := { n with
      networkManager := nm
      networkId := if bid != 0 then bid else n.networkId
      electionPending :=
        if n.state = PState.faultRecovery || n.state = PState.nmElection then false
        else n.electionPending }
    let n := if n.state = .nmElection then { n with selectedSponsor := 0, state := .discovery }
             else n
    if n.state = .discovery then
      let n := { n with selectedSponsor := if n.selectedSponsor == 0 then src
                                           else n.selectedSponsor }
      ({ startJoining n with missedBeacons := 0 }, [])
    else
      ({ n with missedBeacons := 0 },
        if n.state = .normalOperation then [.syncBeacon n.addr nm n.networkId] else [])

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessJoinResponse
/-- network_service.cpp:2075-2193, `ProcessJoinResponse`. The relay branches
    (3710-3871) need NORMAL_OPERATION or NETWORK_MANAGER state. The routing
    table is abstracted: the next hop toward the sponsor is the sponsor. -/
def processJoinResponse (cfg : Cfg) (n : Node) (src dest target nextHop : Addr)
    (status : JoinStatus) (netId : UInt16) (ctrl : UInt8) : Node × List Msg :=
  if dest = n.addr && target != 0 then
    if n.state = .normalOperation || n.state = .networkManager then
      (n, [.joinResponse src target 0 target status netId ctrl])
    else (n, [])
  else if dest ≠ n.addr && nextHop = n.addr then
    if n.state = .normalOperation || n.state = .networkManager then
      (n, [.joinResponse src dest target dest status netId ctrl])
    else (n, [])
  else if dest ≠ n.addr then (n, [])
  else if n.state ≠ .joining then (n, [])
  else if cfg.fixJoin && (src ≠ n.networkManager || (netId != 0 && netId != n.networkId)) then
    (n, [])
  else
    match status with
    | .accepted =>
      ({ n with
          controlSlot := ctrl
          networkManager := src
          networkFound := true
          state := .normalOperation
          surrendered := false
          surrenderRetries := 0
          selectedSponsor := 0 }, [])
    | .retryLater => (n, [])
    | .rejected => ({ n with selectedSponsor := 0, state := .faultRecovery }, [])

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessJoinRequest
-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::SendJoinResponse (output message only)
/-- network_service.cpp:1856-2073, `ProcessJoinRequest`, and 2195-2267,
    `SendJoinResponse`. The manager branch is taken when
    `network_manager_ == node_address_`: neither the protocol state nor the
    destination of the request is checked. Admission (capacity, slots) is
    modelled in `LoRaMesher.Fsm.Join`. Here the manager accepts and answers
    with control slot index `ctrl`. -/
def processJoinRequest (cfg : Cfg) (n : Node) (src dest sponsor nextHop : Addr) (ctrl : UInt8) :
    Node × List Msg :=
  if n.networkManager ≠ n.addr then
    if sponsor != 0 && nextHop = n.addr then
      if n.state = .normalOperation || n.state = .networkManager then
        (n, [.joinRequest src dest sponsor n.networkManager])
      else (n, [])
    else (n, [])
  else if cfg.fixJoin && (n.state ≠ .networkManager || dest ≠ n.addr) then (n, [])
  else if sponsor != 0 && sponsor ≠ n.addr then
    (n, [.joinResponse n.addr sponsor src sponsor .accepted n.networkId ctrl])
  else
    (n, [.joinResponse n.addr src 0 0 .accepted n.networkId ctrl])

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ApplyRoleChange
/-- network_service.cpp:4220-4297, `ApplyRoleChange`. -/
def applyRoleChange (cfg : Cfg) (rnd : UInt16) (n : Node) (newRole : Role) : Node × List Msg :=
  if n.role = newRole then (n, [])
  else
    let oldState := n.state
    let n := { n with role := newRole }
    if newRole = .networkManager then
      match oldState with
      | .networkManager => ({ n with electionPriority := prioOf cfg n.role n.addr }, [])
      | .initializing | .discovery | .faultRecovery | .nmElection =>
        (createNetwork cfg rnd n, [])
      | .joining => ({ n with electionPriority := prioOf cfg n.role n.addr }, [])
      | .normalOperation =>
        let n := { n with electionPriority := prioOf cfg n.role n.addr }
        (n, [claimOf n])
    else if oldState = .networkManager then
      ({ n with
          surrendered := true
          networkFound := false
          networkCreator := false
          selectedSponsor := 0
          state := .discovery
          electionPending :=
            if cfg.fixRole && newRole = Role.nodeOnly then false else n.electionPending
          electionPriority := prioOf cfg newRole n.addr }, [])
    else
      let n := { n with electionPriority := prioOf cfg n.role n.addr }
      if cfg.fixRole && newRole = .nodeOnly then
        if n.state = .nmElection then
          ({ n with electionPending := false, networkFound := false, networkCreator := false,
                    selectedSponsor := 0, state := .discovery }, [])
        else ({ n with electionPending := false }, [])
      else (n, [])

/-- What can happen to one node. -/
inductive Event where
  /-- `LoRaMeshProtocol::Start` on a cold start: `StartDiscovery`. -/
  | start
  | discoveryTimeout
  | joinTimeout
  | taskTick
  | backoffExpired
  | electionWindowClosed
  | superframeNoBeacon
  /-- SYNC_BEACON_TX slot of a manager (`SendSyncBeacon`). -/
  | beaconSlot
  /-- Discovery slot of a joiner (`HandleDiscoverySlotStart`,
      network_service.cpp:3569-3584, `SendJoinRequest` 1806-1854). -/
  | joinSlot
  /-- A received frame. `ctrl` is the control slot index a manager would
      assign if the frame is a JOIN_REQUEST. -/
  | recv (m : Msg) (ctrl : UInt8)
  /-- `RequestNodeRoleChange`. -/
  | roleChange (r : Role)
  /-- Power cycle without a stored snapshot. -/
  | reboot
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessReceivedMessage (events)
/-- One step of one node: new state and the frames it queues. -/
def step (cfg : Cfg) (rnd : UInt16) (n : Node) : Event → Node × List Msg
  | .start => if n.state = .initializing then (startDiscovery cfg rnd n, []) else (n, [])
  | .discoveryTimeout => (discoveryTimeout cfg rnd n, [])
  | .joinTimeout => (joinTimeout n, [])
  | .taskTick => (taskTick cfg rnd n, [])
  | .backoffExpired => electionBackoffExpired n
  | .electionWindowClosed => (electionWindowClosed cfg rnd n, [])
  | .superframeNoBeacon => (superframeNoBeacon cfg n, [])
  | .beaconSlot =>
    if n.state = .networkManager && n.networkManager = n.addr then
      (n, [.syncBeacon n.addr n.addr n.networkId])
    else (n, [])
  | .joinSlot =>
    if n.state = .joining then
      (n, [.joinRequest n.addr n.networkManager n.selectedSponsor n.selectedSponsor])
    else (n, [])
  | .recv (.syncBeacon src nm bid) _ => processSyncBeacon cfg n src nm bid
  | .recv (.nmClaim src prio netId) _ => processNMClaim cfg n src prio netId
  | .recv (.joinRequest src dest sponsor nextHop) ctrl =>
    processJoinRequest cfg n src dest sponsor nextHop ctrl
  | .recv (.joinResponse src dest target nextHop status netId ctrl) _ =>
    processJoinResponse cfg n src dest target nextHop status netId ctrl
  | .roleChange r => applyRoleChange cfg rnd n r
  | .reboot => (reset n, [])

/-- Run a list of events on one node, dropping the frames it sends. -/
def run (cfg : Cfg) (rnd : UInt16) (n : Node) : List Event → Node
  | [] => n
  | e :: es => run cfg rnd (step cfg rnd n e).1 es

end LoRaMesher.Fsm
