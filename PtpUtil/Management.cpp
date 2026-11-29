#include "Management.h"
#include <string.h>

/*
Message layout, IEEE 1588-2008 13.3 (header) and 15.4.1 (management message):

  0   messageType (low nibble)        34  targetPortIdentity (10)
  1   versionPTP (low nibble)         44  startingBoundaryHops
  2   messageLength (2)               45  boundaryHops
  4   domainNumber                    46  actionField (low nibble)
  6   flagField (2)                   47  reserved
  8   correctionField (8)             48  tlvType (2)
  20  sourcePortIdentity (10)         50  lengthField (2)
  30  sequenceId (2)                  52  managementId (2)
  32  controlField                    54  dataField
  33  logMessageInterval

Everything is written byte by byte, in network byte order.
*/

static const int HEADER_SIZE = 34;
static const int TLV_OFFSET = 48;
static const int DATA_OFFSET = 54;

//clockClass of a slave-only clock (IEEE 1588-2008 table 5), and "unknown" accuracy and variance
static const uint8_t SLAVE_ONLY_CLOCK_CLASS = 255;
static const uint8_t ACCURACY_UNKNOWN = 0xFE;
static const uint16_t VARIANCE_UNKNOWN = 0xFFFF;

//the offset of the leap second table in Ptp.cpp, for TIME_PROPERTIES_DATA_SET without a master
static const int16_t DEFAULT_UTC_OFFSET = 37;

//timeSource INTERNAL_OSCILLATOR (IEEE 1588-2008 table 7)
static const uint8_t TIME_SOURCE_INTERNAL_OSCILLATOR = 0xA0;

namespace {

struct SWriter {
  uint8_t* Buf;
  int Capacity;
  int Size;
  bool Ok;

  SWriter(uint8_t* ABuf, int ACapacity) : Buf(ABuf), Capacity(ACapacity), Size(0), Ok(true) {}

  void U8(uint8_t V) {
    if (Size >= Capacity) {
      Ok = false;
      return;
    }
    Buf[Size++] = V;
  }
  void U16(uint16_t V) {
    U8((uint8_t)(V >> 8));
    U8((uint8_t)V);
  }
  void U32(uint32_t V) {
    U16((uint16_t)(V >> 16));
    U16((uint16_t)V);
  }
  void U64(uint64_t V) {
    U32((uint32_t)(V >> 32));
    U32((uint32_t)V);
  }
  //a clock identity as it is held: the 8 octets in wire order
  void Identity(TClockIdentity Id) {
    const uint8_t* octets = (const uint8_t*)&Id;
    for (int i = 0; i < 8; ++i)
      U8(octets[i]);
  }
  void Bytes(const uint8_t* Src, int Count) {
    for (int i = 0; i < Count; ++i)
      U8(Src[i]);
  }
  void Put16(int At, uint16_t V) {
    Buf[At] = (uint8_t)(V >> 8);
    Buf[At + 1] = (uint8_t)V;
  }
};

uint16_t Get16(const uint8_t* P) {
  return (uint16_t)((P[0] << 8) | P[1]);
}

//TimeInterval: nanoseconds * 2^16 (IEEE 1588-2008 5.3.2)
uint64_t ScaledNanoseconds(int64_t Ns) {
  static const int64_t LIMIT = 0x7FFFFFFFFFFFLL;
  if (Ns > LIMIT)
    Ns = LIMIT;
  if (Ns < -LIMIT)
    Ns = -LIMIT;
  return (uint64_t)(Ns * 65536);
}

void WriteDefaultDataSet(SWriter& W, const SManagementState& S) {
  W.U8(0x02);                         //flags: SO (slave only), not TSC
  W.U8(0);
  W.U16(1);                           //numberPorts
  W.U8(255);                          //priority1
  W.U8(SLAVE_ONLY_CLOCK_CLASS);
  W.U8(ACCURACY_UNKNOWN);
  W.U16(VARIANCE_UNKNOWN);
  W.U8(255);                          //priority2
  W.Identity(S.ClockIdentity);
  W.U8(S.Domain);
  W.U8(0);
}

void WriteCurrentDataSet(SWriter& W, const SManagementState& S) {
  //8.2.2: a slave is one step further from the grandmaster than its master
  W.U16(S.HaveMaster ? (uint16_t)(S.StepsRemoved + 1) : 0);
  //offsetFromMaster is slave - master; the filter mean is master - slave
  W.U64((S.HaveMaster && S.Fresh) ? ScaledNanoseconds(-S.OffsetNs) : 0);
  W.U64(0);                           //meanPathDelay: not kept
}

void WriteParentDataSet(SWriter& W, const SManagementState& S) {
  //without a master, this clock is its own parent and grandmaster (8.2.3)
  if (S.HaveMaster) {
    W.Identity(S.Parent.clockIdentity);
    W.U16(S.Parent.portNumber);
  }
  else {
    W.Identity(S.ClockIdentity);
    W.U16(1);
  }
  W.U8(0);                            //flags: PS false, no parent statistics
  W.U8(0);
  W.U16(0xFFFF);                      //observedParentOffsetScaledLogVariance
  W.U32(0x7FFFFFFF);                  //observedParentClockPhaseChangeRate
  if (S.HaveMaster) {
    W.U8(S.GrandmasterPriority1);
    W.U8(S.GrandmasterClockClass);
    W.U8(S.GrandmasterClockAccuracy);
    W.U16(S.GrandmasterOffsetScaledLogVariance);
    W.U8(S.GrandmasterPriority2);
    W.Identity(S.GrandmasterIdentity);
  }
  else {
    W.U8(255);
    W.U8(SLAVE_ONLY_CLOCK_CLASS);
    W.U8(ACCURACY_UNKNOWN);
    W.U16(VARIANCE_UNKNOWN);
    W.U8(255);
    W.Identity(S.ClockIdentity);
  }
}

void WriteTimePropertiesDataSet(SWriter& W, const SManagementState& S) {
  if (S.HaveMaster) {
    W.U16((uint16_t)S.CurrentUtcOffset);
    W.U8(S.TimeFlags & 0x3F);
    W.U8(S.TimeSource);
  }
  else {
    W.U16((uint16_t)DEFAULT_UTC_OFFSET);
    W.U8(0);
    W.U8(TIME_SOURCE_INTERNAL_OSCILLATOR);
  }
}

void WritePortDataSet(SWriter& W, const SManagementState& S) {
  W.Identity(S.ClockIdentity);
  W.U16(1);
  W.U8((uint8_t)ManagementPortState(S));
  W.U8(0);                            //logMinDelayReqInterval
  W.U64(0);                           //peerMeanPathDelay
  W.U8(1);                            //logAnnounceInterval: the default profile's default
  W.U8(3);                            //announceReceiptTimeout
  W.U8(0);                            //logSyncInterval
  W.U8(1);                            //delayMechanism: E2E
  W.U8(0);                            //logMinPdelayReqInterval
  W.U8(2);                            //versionNumber
}

} //namespace

EPortState ManagementPortState(const SManagementState& State) {
  if (!State.HaveMaster)
    return EPortState::Listening;
  return State.Fresh ? EPortState::Slave : EPortState::Uncalibrated;
}

int ManagementResponse(const uint8_t* Request, int Size, const SManagementState& State, uint8_t* out_Response, int Capacity) {
  if ((Request == nullptr) || (Size < DATA_OFFSET))
    return 0;
  if (((Request[0] & 0x0F) != (uint8_t)EMessageType::Management) || ((Request[1] & 0x0F) != 2))
    return 0;
  if ((Request[46] & 0x0F) != MANAGEMENT_ACTION_GET)
    return 0;
  if (Get16(Request + TLV_OFFSET) != TLV_MANAGEMENT)
    return 0;
  uint16_t tlv_length = Get16(Request + TLV_OFFSET + 2);
  if ((tlv_length < 2) || (TLV_OFFSET + 4 + tlv_length > Size))
    return 0;

  //targetPortIdentity: all clocks (all ones) or this clock, all ports or port 1
  const uint8_t* target = Request + HEADER_SIZE;
  static const uint8_t ALL_CLOCKS[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
  bool all_clocks = memcmp(target, ALL_CLOCKS, 8) == 0;
  bool this_clock = (State.ClockIdentity != 0) && (memcmp(target, &State.ClockIdentity, 8) == 0);
  uint16_t target_port = Get16(target + 8);
  if ((!all_clocks && !this_clock) || ((target_port != 0xFFFF) && (target_port != 1)))
    return 0;

  uint16_t id = Get16(Request + DATA_OFFSET - 2);
  uint8_t hops = Request[44] - Request[45];   //15.3.3: startingBoundaryHops - boundaryHops

  SWriter w(out_Response, Capacity);
  //header
  w.U8((uint8_t)EMessageType::Management);
  w.U8(2);
  w.U16(0);                           //messageLength, set below
  w.U8(State.Domain);
  w.U8(0);
  w.U16(0);                           //flagField
  w.U64(0);                           //correctionField
  w.U32(0);
  w.Identity(State.ClockIdentity);    //sourcePortIdentity
  w.U16(1);
  w.Bytes(Request + 30, 2);           //sequenceId of the request
  w.U8((uint8_t)EControlField::Management);
  w.U8(0x7F);                         //logMessageInterval
  //management fields
  w.Bytes(Request + 20, 10);          //targetPortIdentity: the requester
  w.U8(hops);
  w.U8(hops);
  w.U8(MANAGEMENT_ACTION_RESPONSE);
  w.U8(0);

  switch ((EManagementId)id) {
  case EManagementId::DefaultDataSet:
  case EManagementId::CurrentDataSet:
  case EManagementId::ParentDataSet:
  case EManagementId::TimePropertiesDataSet:
  case EManagementId::PortDataSet: {
    w.U16(TLV_MANAGEMENT);
    int length_at = w.Size;
    w.U16(0);
    w.U16(id);
    switch ((EManagementId)id) {
    case EManagementId::DefaultDataSet: WriteDefaultDataSet(w, State); break;
    case EManagementId::CurrentDataSet: WriteCurrentDataSet(w, State); break;
    case EManagementId::ParentDataSet: WriteParentDataSet(w, State); break;
    case EManagementId::TimePropertiesDataSet: WriteTimePropertiesDataSet(w, State); break;
    default: WritePortDataSet(w, State); break;
    }
    if (w.Ok)
      w.Put16(length_at, (uint16_t)(w.Size - length_at - 2));
    break;
  }
  default:
    //15.5.4: MANAGEMENT_ERROR_STATUS, NOT_SUPPORTED
    w.U16(TLV_MANAGEMENT_ERROR_STATUS);
    w.U16(8);
    w.U16(MANAGEMENT_ERROR_NOT_SUPPORTED);
    w.U16(id);
    w.U32(0);
    break;
  }

  if (!w.Ok)
    return 0;
  w.Put16(2, (uint16_t)w.Size);
  return w.Size;
}
