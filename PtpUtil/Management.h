#pragma once

#include "Util.h"
#include "Ptp.h"

/*
Read-only PTP management (IEEE 1588-2008 clause 15) for other programs on this computer.

The provider answers management GET messages on a UDP port of the loopback interface (127.0.0.1),
so that a program can find out whether the clock follows a PTP grandmaster, which one, and in
which domain: for example a media application that signals its reference clock (SMPTE ST 2110-10,
VSF TR-10-1, AMWA IS-04). The messages are the ones that linuxptp's ptp4l answers on its read-only
socket, so a client of ptp4l only needs another transport.

Registry value ManagementPort (DWORD) of the provider key: the port. Absent: 320, the PTP general
port. 0: no management socket.

Answered (GET only, sent to all clocks or to this clock):
  DEFAULT_DATA_SET          this clock: slave only, one port, clock class 255, its clock identity, the domain
  CURRENT_DATA_SET          steps removed, and the offset from the master (the filter mean)
  PARENT_DATA_SET           the selected master's port and its grandmaster
  TIME_PROPERTIES_DATA_SET  currentUtcOffset, the flags and the time source of the selected master's Announce
  PORT_DATA_SET             the port state, see below
Any other management id gets a MANAGEMENT_ERROR_STATUS TLV with NOT_SUPPORTED. SET and COMMAND
messages, and messages for other clocks, get no response.

Port state
  SLAVE         a master is selected and the provider has measurements fresh enough to give to
                w32time (the age limit of GetSamples)
  UNCALIBRATED  a master is selected but the measurements are missing or too old: w32time is
                free-running
  LISTENING     no master

The provider is a slave-only clock: it is not a PTP clock that other clocks can use, so it does not
answer management messages from the network. The responses describe what the provider measures; whether
w32time uses its samples is w32time's business (w32tm /query /source).

The responses are in the domain of the selected master, or else the configured domain (0 when any
domain is accepted). The provider answers a request in any domain, so a client does not have to
search for the domain.
*/

//IEEE 1588-2008 15.5.2.3
static const uint8_t MANAGEMENT_ACTION_GET = 0;
static const uint8_t MANAGEMENT_ACTION_RESPONSE = 2;

//IEEE 1588-2008 table 34
static const uint16_t TLV_MANAGEMENT = 0x0001;
static const uint16_t TLV_MANAGEMENT_ERROR_STATUS = 0x0002;

//IEEE 1588-2008 table 72
static const uint16_t MANAGEMENT_ERROR_NOT_SUPPORTED = 0x0006;

//IEEE 1588-2008 table 40
enum class EManagementId : uint16_t {
  DefaultDataSet = 0x2000,
  CurrentDataSet = 0x2001,
  ParentDataSet = 0x2002,
  TimePropertiesDataSet = 0x2003,
  PortDataSet = 0x2004
};

//IEEE 1588-2008 8.2.5.3.1
enum class EPortState : uint8_t {
  Listening = 4,
  Uncalibrated = 8,
  Slave = 9
};

//the default management port: the PTP general port, on the loopback interface
static const DWORD MANAGEMENT_PORT_DEFAULT = PTP_GENERAL_PORT;

//what the responses describe, collected by the provider for each request
struct SManagementState {
  TClockIdentity ClockIdentity;       //this clock, wire byte order. 0 until the adapter is known.
  uint8_t Domain;
  bool HaveMaster;
  bool Fresh;                         //the measurements are fresh enough to give to w32time
  int64_t OffsetNs;                   //filter mean, master - local
  //the selected master, if HaveMaster
  PortIdentity Parent;                //port number in host byte order
  TClockIdentity GrandmasterIdentity; //wire byte order
  uint8_t GrandmasterPriority1;
  uint8_t GrandmasterClockClass;
  uint8_t GrandmasterClockAccuracy;
  uint16_t GrandmasterOffsetScaledLogVariance;
  uint8_t GrandmasterPriority2;
  uint16_t StepsRemoved;              //from the master's Announce
  int16_t CurrentUtcOffset;
  uint8_t TimeFlags;                  //leap61, leap59, currentUtcOffsetValid, ptpTimescale, timeTraceable, frequencyTraceable: bits 0 to 5
  uint8_t TimeSource;
};

//the port state that a state gives
EPortState ManagementPortState(const SManagementState& State);

//Builds the response to a management message from another program.
//Request: Size bytes as received (network byte order). Returns the size of the response written to
//out_Response, or 0 if the message gets no response (not a GET, not for this clock, too short).
int ManagementResponse(const uint8_t* Request, int Size, const SManagementState& State, uint8_t* out_Response, int Capacity);
