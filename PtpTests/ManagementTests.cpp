#include "..\PtpUtil\Management.h"
#include "..\PtpUtil\Bmca.h"
#include "CppUnitTest.h"

#include "TestMessages.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

/*
The read-only management responses (Management.h): what other programs on this computer read on the
loopback management socket. The requests are the GET requests of a client of ptp4l.
*/

namespace PtpTests {

static ULONGLONG g_management_now;
static ULONGLONG WINAPI ManagementTick() { return g_management_now; }

static const uint64_t LOCAL = 0xD4A2CDFFFEAB9490ULL;
static const uint64_t GM = 0x001122FFFE334455ULL;
static const uint64_t MASTER = 0x0C42A1FFFE800A54ULL;
static const uint64_t REQUESTER = 0x4F52494700001234ULL;

//a management GET for all clocks and all ports, from REQUESTER
static std::vector<uint8_t> Get(uint16_t Id, uint8_t Domain, uint16_t Sequence) {
  std::vector<uint8_t> m(54, 0);
  m[0] = 0x0D;
  m[1] = 0x02;
  m[3] = 54;
  m[4] = Domain;
  IdOctets(REQUESTER, &m[20]);
  m[30] = (uint8_t)(Sequence >> 8);
  m[31] = (uint8_t)Sequence;
  m[32] = 0x04;
  m[33] = 0x7F;
  for (int i = 34; i < 44; ++i)
    m[i] = 0xFF;
  m[46] = MANAGEMENT_ACTION_GET;
  m[49] = 0x01;      //TLV_MANAGEMENT
  m[51] = 2;
  m[52] = (uint8_t)(Id >> 8);
  m[53] = (uint8_t)Id;
  return m;
}

static uint16_t U16(const std::vector<uint8_t>& B, size_t At) {
  return (uint16_t)((B[At] << 8) | B[At + 1]);
}

static uint64_t U64(const std::vector<uint8_t>& B, size_t At) {
  uint64_t v = 0;
  for (size_t i = 0; i < 8; ++i)
    v = (v << 8) | B[At + i];
  return v;
}

//a clock identity written in a response, as a number (first octet most significant)
static uint64_t IdAt(const std::vector<uint8_t>& B, size_t At) {
  return U64(B, At);
}

TEST_CLASS(Management) {
  SManagementState s;

  std::vector<uint8_t> Respond(const std::vector<uint8_t>& Request) {
    std::vector<uint8_t> response(MAX_PTP_PACKET_SIZE);
    int size = ManagementResponse(Request.data(), (int)Request.size(), s, response.data(), (int)response.size());
    response.resize(size);
    return response;
  }

  //a response to a GET: its data, after checking the header and the TLV
  std::vector<uint8_t> Data(uint16_t Id) {
    std::vector<uint8_t> r = Respond(Get(Id, 0, 77));
    Assert::IsTrue(r.size() >= 54);
    Assert::AreEqual((uint8_t)0x0D, (uint8_t)(r[0] & 0x0F));
    Assert::AreEqual((size_t)U16(r, 2), r.size());
    Assert::AreEqual((uint16_t)77, U16(r, 30));
    Assert::AreEqual(MANAGEMENT_ACTION_RESPONSE, (uint8_t)(r[46] & 0x0F));
    Assert::AreEqual(TLV_MANAGEMENT, U16(r, 48));
    Assert::AreEqual((size_t)U16(r, 50), r.size() - 52);
    Assert::AreEqual(Id, U16(r, 52));
    return std::vector<uint8_t>(r.begin() + 54, r.end());
  }

  void SelectMaster(bool Fresh) {
    s.HaveMaster = true;
    s.Domain = 127;
    s.Parent = Pid(MASTER, 3);
    s.GrandmasterIdentity = WireId(GM);
    s.GrandmasterPriority1 = 128;
    s.GrandmasterClockClass = 6;
    s.GrandmasterClockAccuracy = 0x21;
    s.GrandmasterOffsetScaledLogVariance = 0x4E5D;
    s.GrandmasterPriority2 = 127;
    s.StepsRemoved = 1;
    s.CurrentUtcOffset = 37;
    s.TimeFlags = 0x1C;   //currentUtcOffsetValid, ptpTimescale, timeTraceable
    s.TimeSource = 0x20;
    s.Fresh = Fresh;
    s.OffsetNs = 1500;
  }

public:
  TEST_METHOD_INITIALIZE(Init) {
    ZeroMemory(&s, sizeof(s));
    s.ClockIdentity = WireId(LOCAL);
  }

  TEST_METHOD(DefaultDataSetDescribesASlaveOnlyClock) {
    s.Domain = 127;
    std::vector<uint8_t> d = Data(0x2000);
    Assert::AreEqual((size_t)20, d.size());
    Assert::AreEqual((uint8_t)0x02, d[0]);          //slave only
    Assert::AreEqual((uint16_t)1, U16(d, 2));       //numberPorts
    Assert::AreEqual((uint8_t)255, d[5]);           //clockClass
    Assert::AreEqual(LOCAL, IdAt(d, 10));
    Assert::AreEqual((uint8_t)127, d[18]);
  }

  TEST_METHOD(PortStateFollowsTheMasterAndTheMeasurements) {
    Assert::AreEqual((uint8_t)EPortState::Listening, Data(0x2004)[10]);
    SelectMaster(false);
    Assert::AreEqual((uint8_t)EPortState::Uncalibrated, Data(0x2004)[10]);
    SelectMaster(true);
    std::vector<uint8_t> d = Data(0x2004);
    Assert::AreEqual((size_t)26, d.size());
    Assert::AreEqual(LOCAL, IdAt(d, 0));
    Assert::AreEqual((uint16_t)1, U16(d, 8));
    Assert::AreEqual((uint8_t)EPortState::Slave, d[10]);
    Assert::AreEqual((uint8_t)1, d[23]);            //delayMechanism E2E
  }

  TEST_METHOD(ParentDataSetGivesTheGrandmasterOfTheSelectedMaster) {
    SelectMaster(true);
    std::vector<uint8_t> d = Data(0x2002);
    Assert::AreEqual((size_t)32, d.size());
    Assert::AreEqual(MASTER, IdAt(d, 0));
    Assert::AreEqual((uint16_t)3, U16(d, 8));
    Assert::AreEqual((uint8_t)128, d[18]);          //grandmasterPriority1
    Assert::AreEqual((uint8_t)6, d[19]);            //clockClass
    Assert::AreEqual((uint8_t)0x21, d[20]);
    Assert::AreEqual((uint16_t)0x4E5D, U16(d, 21));
    Assert::AreEqual((uint8_t)127, d[23]);          //grandmasterPriority2
    Assert::AreEqual(GM, IdAt(d, 24));
  }

  TEST_METHOD(WithoutAMasterTheClockIsItsOwnParentAndGrandmaster) {
    std::vector<uint8_t> d = Data(0x2002);
    Assert::AreEqual(LOCAL, IdAt(d, 0));
    Assert::AreEqual(LOCAL, IdAt(d, 24));
    Assert::AreEqual((uint8_t)255, d[19]);
  }

  TEST_METHOD(CurrentDataSetOffsetIsSlaveMinusMaster) {
    SelectMaster(true);
    std::vector<uint8_t> d = Data(0x2001);
    Assert::AreEqual((size_t)18, d.size());
    Assert::AreEqual((uint16_t)2, U16(d, 0));       //one step further than the master
    //the filter mean is master - local = 1500 ns: offsetFromMaster is -1500 ns, in ns * 2^16
    Assert::AreEqual((int64_t)(-1500LL * 65536), (int64_t)U64(d, 2));
    //measurements too old: no offset
    s.Fresh = false;
    Assert::AreEqual((uint64_t)0, U64(Data(0x2001), 2));
  }

  TEST_METHOD(TimePropertiesComeFromTheSelectedMaster) {
    SelectMaster(true);
    std::vector<uint8_t> d = Data(0x2003);
    Assert::AreEqual((size_t)4, d.size());
    Assert::AreEqual((uint16_t)37, U16(d, 0));
    Assert::AreEqual((uint8_t)0x1C, d[2]);
    Assert::AreEqual((uint8_t)0x20, d[3]);
  }

  TEST_METHOD(ResponseIsInTheProviderDomainWhateverTheRequestDomain) {
    SelectMaster(true);
    std::vector<uint8_t> r = Respond(Get(0x2000, 0, 1));
    Assert::AreEqual((uint8_t)127, r[4]);
    r = Respond(Get(0x2000, 44, 1));
    Assert::AreEqual((uint8_t)127, r[4]);
  }

  TEST_METHOD(ResponseIsAddressedToTheRequester) {
    std::vector<uint8_t> r = Respond(Get(0x2000, 0, 5));
    Assert::AreEqual(REQUESTER, IdAt(r, 34));
    Assert::AreEqual(LOCAL, IdAt(r, 20));
    Assert::AreEqual((uint16_t)1, U16(r, 28));
  }

  TEST_METHOD(OtherIdsAreNotSupported) {
    //TIME_STATUS_NP, an id of linuxptp
    std::vector<uint8_t> r = Respond(Get(0xC000, 0, 9));
    Assert::AreEqual((size_t)60, r.size());
    Assert::AreEqual(TLV_MANAGEMENT_ERROR_STATUS, U16(r, 48));
    Assert::AreEqual((uint16_t)8, U16(r, 50));
    Assert::AreEqual(MANAGEMENT_ERROR_NOT_SUPPORTED, U16(r, 52));
    Assert::AreEqual((uint16_t)0xC000, U16(r, 54));
  }

  TEST_METHOD(OnlyGetForThisClockIsAnswered) {
    std::vector<uint8_t> set = Get(0x2000, 0, 1);
    set[46] = 1;  //SET
    Assert::AreEqual((size_t)0, Respond(set).size());

    std::vector<uint8_t> other = Get(0x2000, 0, 1);
    IdOctets(GM, &other[34]);
    Assert::AreEqual((size_t)0, Respond(other).size());

    std::vector<uint8_t> ours = Get(0x2000, 0, 1);
    IdOctets(LOCAL, &ours[34]);
    Assert::AreNotEqual((size_t)0, Respond(ours).size());

    std::vector<uint8_t> sync = Get(0x2000, 0, 1);
    sync[0] = 0x00;
    Assert::AreEqual((size_t)0, Respond(sync).size());

    std::vector<uint8_t> shortRequest = Get(0x2000, 0, 1);
    shortRequest.resize(53);
    Assert::AreEqual((size_t)0, Respond(shortRequest).size());
  }

  TEST_METHOD(BmcaKeepsTheTimePropertiesOfTheSelectedMaster) {
    CBmca b;
    g_management_now = 1000000;
    b.SetTickSource(ManagementTick);
    b.SetLocalPort(Pid(LOCAL, 1));
    TestMaster m(MASTER, Ip(192, 168, 0, 10));
    m.Gm = GM;
    for (int i = 0; i < 2; ++i) {
      Received r = m.Announce();
      r.Msg.Header._ByteSwap();
      r.Msg.Message.Announce._ByteSwap();
      b.OnAnnounce(r.Msg.Header, r.Msg.Message.Announce, m.Address);
      g_management_now += 1000;
    }
    CBmca::SForeignMaster selected;
    Assert::IsTrue(b.GetSelected(selected));
    Assert::AreEqual((int16_t)37, selected.CurrentUtcOffset);
    Assert::AreEqual((uint8_t)0x08, selected.TimeFlags);   //ptpTimescale (TestMaster's Announce)
    Assert::AreEqual((uint8_t)0x20, selected.TimeSource);
    Assert::AreEqual(WireId(LOCAL), b.GetLocalPort().clockIdentity);
  }
};

}
