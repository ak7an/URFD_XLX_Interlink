#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

#include "Global.h"
#include "CRC.h"
#include "YSFDefines.h"
#include "YSFFich.h"
#include "YSFPayload.h"
#include "YSFProtocol.h"
#include "YSFClient.h"

SJsonKeys   g_Keys;
CReflector  g_Reflector;
CGateKeeper g_GateKeeper;
CConfigure  g_Configure;
CVersion    g_Version(3, 1, 4);
CLookupDmr  g_LDid;
CLookupNxdn g_LNid;
CLookupYsf  g_LYtr;
CTCServer   g_TCServer;

class CNativeGmTestAccess
{
public:
	static void BlockCallsign(const std::string &callsign)
	{
		g_GateKeeper.m_BlackSet.Lock();
		g_GateKeeper.m_BlackSet.m_Callsigns.insert(callsign);
		g_GateKeeper.m_BlackSet.Unlock();
	}
	static void ClearBlockedCallsigns()
	{
		g_GateKeeper.m_BlackSet.Lock();
		g_GateKeeper.m_BlackSet.m_Callsigns.clear();
		g_GateKeeper.m_BlackSet.Unlock();
	}
	static void ConfigureModules()
	{
		g_Reflector.m_Modules = "AB";
		g_Reflector.m_Stream['A'] = std::make_shared<CPacketStream>('A');
		g_Reflector.m_Stream['B'] = std::make_shared<CPacketStream>('B');
	}
};

namespace
{
class TestYsfProtocol : public CYsfProtocol
{
public:
	struct SentPacket { CBuffer packet; CIp endpoint; };
	void enableForwarding(bool enabled) { m_NativeGmForwardingEnabled = enabled; }
	void enableVD2(bool enabled) { m_NativeVD2PreservationEnabled = enabled; }
	bool encodeVoice(const CDvHeaderPacket &header, const CDvFramePacket *frames, CBuffer *buffer) const
	{ return EncodeYSFPacket(header, frames, buffer); }
	void process(std::chrono::steady_clock::time_point now) { ProcessNativeGmForwarding(now); }
	std::size_t forwarding() const { return m_NativeGmForwards.size(); }
	bool echo(const std::vector<CBuffer> &packets, const CIp &ip,
		std::chrono::steady_clock::time_point started, std::chrono::steady_clock::time_point now)
	{
		SNativeGmBurst burst;
		burst.endpoint = ip;
		burst.packets = packets;
		burst.started = started;
		return IsNativeGmEcho(burst, now);
	}
	std::vector<SentPacket> sent;
	void SendNativeGmPacket(const CBuffer &packet, const CIp &ip) override { sent.push_back({packet, ip}); }
	void observe(const CBuffer &buffer, const CIp &ip) { ObserveNativeGmPacket(buffer, ip); }
	void setPendingStart(std::chrono::steady_clock::time_point when)
	{
		for (auto &burst : m_NativeGmBursts)
			burst.started = when;
	}
	void expire() { ExpireNativeGmBursts(); }
	std::size_t pending() const { return m_NativeGmBursts.size(); }
	uint64_t pendingReservation() const { return m_NativeGmBursts.empty() ? 0U : m_NativeGmBursts.front().reservation; }
	std::size_t savedPackets() const { return m_NativeGmBursts.empty() ? 0U : m_NativeGmBursts.front().packets.size(); }
	bool savedPacketEquals(std::size_t index, const CBuffer &packet) const
	{
		return !m_NativeGmBursts.empty() && index < m_NativeGmBursts.front().packets.size() &&
			m_NativeGmBursts.front().packets[index] == packet;
	}
	void ageAll()
	{
		for (auto &burst : m_NativeGmBursts)
			burst.started -= std::chrono::seconds(2);
	}
};

class CoutCapture
{
public:
	CoutCapture() : m_Previous(std::cout.rdbuf(m_Log.rdbuf())) {}
	~CoutCapture() { std::cout.rdbuf(m_Previous); }
	std::string str() const { return m_Log.str(); }

private:
	std::ostringstream m_Log;
	std::streambuf *m_Previous;
};

void require(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

void testNativeVD2Preservation()
{
	TestYsfProtocol protocol;
	protocol.enableVD2(true);
	const uint8_t voice[9] = {0};
	const CCallsign station("N0TEST");
	CDvHeaderPacket header(station, CCallsign("CQCQCQ"), station, station, 123, uint8_t{0});
	for (uint8_t fn = 0; fn <= 7; ++fn)
	{
		CDvFramePacket frames[5];
		for (uint8_t sid = 0; sid < 5; ++sid)
			frames[sid] = CDvFramePacket(voice, 123, fn, sid, static_cast<uint8_t>(2 * fn), station, false);
		CDvFramePacket::YsfNativeVD2 native;
		native.present = native.crcValid = true;
		native.frameNumber = fn;
		native.frameTotal = fn == 7 ? 6 : 7;
		native.networkFrame = static_cast<uint8_t>(2 * fn);
		for (unsigned i = 0; i < native.data.size(); ++i)
			native.data[i] = static_cast<uint8_t>(0x30 + fn + i);
		frames[0].SetYsfNativeVD2(native);
		frames[0].SetLocalStreamGeneration(99);
		auto copied = frames[0].Copy();
		auto &copy = static_cast<CDvFramePacket &>(*copied);
		STCPacket transcoded = *copy.GetCodecPacket();
		copy.SetCodecData(&transcoded);
		require(copy.GetYsfNativeVD2().data == native.data, "VD2 metadata lost through copy/transcoder update");
		require(copy.GetLocalStreamGeneration() == 99, "stream generation lost through copy/transcoder update");
		copy.SetTCParams(0);
		CBuffer interlink;
		copy.EncodeInterlinkPacket(interlink);
		CDvFramePacket received(interlink);
		require(!received.GetYsfNativeVD2().present && received.GetLocalStreamGeneration() == 0,
			"local metadata crossed the interlink wire format");
		frames[0] = copy;
		CBuffer encoded;
		require(protocol.encodeVoice(header, frames, &encoded), "VD2 voice encode failed");
		CYSFFICH fich;
		require(fich.decode(encoded.data() + 40), "encoded VD2 FICH invalid");
		require(fich.getFN() == fn && fich.getFT() == native.frameTotal, "native FICH numbering lost");
		uint8_t data[10] = {};
		CYSFPayload payload;
		require(payload.readVDMode2Data(encoded.data() + 35, data), "encoded VD2 CRC invalid");
		require(std::equal(data, data + 10, native.data.begin()), "native VD2 bytes changed");
		if (fn == 6)
		{
			native.crcValid = false;
			frames[0].SetYsfNativeVD2(native);
			CBuffer invalid;
			require(protocol.encodeVoice(header, frames, &invalid), "invalid VD2 voice encode failed");
			CYSFFICH invalidFich;
			require(invalidFich.decode(invalid.data() + 40) && invalidFich.getFN() == fn &&
				invalidFich.getFT() == native.frameTotal, "invalid VD2 lost native numbering");
			require(payload.readVDMode2Data(invalid.data() + 35, data), "invalid VD2 erasure CRC invalid");
			require(std::all_of(data, data + 10, [](uint8_t byte) { return byte == ' '; }),
				"invalid VD2 emitted native or synthetic GPS data");
			protocol.enableVD2(false);
			CBuffer disabled;
			require(protocol.encodeVoice(header, frames, &disabled), "disabled VD2 voice encode failed");
			CYSFFICH disabledFich;
			require(disabledFich.decode(disabled.data() + 40) && disabledFich.getFT() == 6,
				"disabled VD2 changed legacy FICH");
			protocol.enableVD2(true);
			frames[0].SetRemotePeerOrigin();
			CBuffer remote;
			require(protocol.encodeVoice(header, frames, &remote), "remote fallback encode failed");
			CYSFFICH remoteFich;
			require(remoteFich.decode(remote.data() + 40) && remoteFich.getFT() == 6,
				"remote metadata crossed interlink boundary");
			require(remote == disabled, "disabled output differs from remote legacy fallback");
			frames[0].SetLocalOrigin();
			frames[0].SetYsfNativeVD2(CDvFramePacket::YsfNativeVD2{});
			CBuffer nonNative;
			require(protocol.encodeVoice(header, frames, &nonNative) && nonNative == disabled,
				"non-native source changed legacy synthetic output");
		}
	}
}

void testYsfAssembly()
{
	const uint8_t voice[9] = {};
	const CCallsign station("N0TEST");
	auto frame = [&](uint16_t stream, uint8_t fn, uint8_t sid, uint8_t network) {
		return CDvFramePacket(voice, stream, fn, sid, network, station, false);
	};
	CYsfStreamCacheItem a, b;
	a.Start(CDvHeaderPacket(station, CCallsign("CQCQCQ"), station, station, 12, uint8_t{0}));
	b.Start(CDvHeaderPacket(station, CCallsign("CQCQCQ"), station, station, 13, uint8_t{0}));
	require(!a.AddFrame(frame(12, 0, 4, 0)), "last subframe accepted without first four");
	require(!a.AddFrame(frame(12, 0, 0, 0)), "first subframe completed group");
	require(!a.AddFrame(frame(12, 0, 1, 0)), "second subframe completed group");
	require(!a.AddFrame(frame(12, 0, 1, 0)), "duplicate subframe accepted");
	require(!a.AddFrame(frame(12, 0, 2, 0)), "subframe accepted after duplicate");
	require(!a.AddFrame(frame(12, 0, 0, 2)), "new first subframe completed group");
	require(!a.AddFrame(frame(12, 0, 1, 4)), "different network frame accepted");
	require(!a.AddFrame(frame(13, 0, 0, 2)), "different stream accepted");
	require(!b.AddFrame(frame(13, 0, 0, 2)), "module B first subframe completed group");
	require(!a.AddFrame(frame(12, 0, 0, 2)), "restart completed group");
	for (uint8_t sid = 1; sid < 4; ++sid)
		require(!a.AddFrame(frame(12, 0, sid, 2)), "early group completion");
	require(a.AddFrame(frame(12, 0, 4, 2)), "complete group was not accepted");
	require(!a.AddFrame(frame(12, 0, 4, 2)), "delayed duplicate completed group");
	require(a.End(12, 0), "terminator did not end matching stream");
	require(!a.AddFrame(frame(12, 0, 0, 4)), "terminated stream accepted a frame");
	a.Start(CDvHeaderPacket(station, CCallsign("CQCQCQ"), station, station, 14, uint8_t{0}));
	require(!a.AddFrame(frame(12, 0, 0, 4)), "previous stream accepted after reset");
	require(!a.AddFrame(frame(14, 0, 0, 4)), "successive stream first frame completed group");
	require(!a.End(12, 0), "unrelated terminator ended active stream");
	a.Start(CDvHeaderPacket(station, CCallsign("CQCQCQ"), station, station, 14, uint8_t{0}));
	require(!a.AddFrame(frame(14, 0, 1, 4)), "repeated header retained incomplete group");
	require(!a.AddFrame(frame(14, 0, 0, 6)), "late entry header first frame completed group");
	CDvHeaderPacket next(station, CCallsign("CQCQCQ"), station, station, 14, uint8_t{0});
	next.SetLocalStreamGeneration(2);
	a.Start(next);
	auto stale = frame(14, 0, 0, 6);
	stale.SetLocalStreamGeneration(1);
	require(!a.AddFrame(stale), "previous transmission reused the current stream ID");
	require(!a.End(14, 1), "previous transmission terminator ended the current stream");
	auto current = frame(14, 0, 0, 6);
	current.SetLocalStreamGeneration(2);
	require(!a.AddFrame(current), "current transmission first frame completed group");
}

std::size_t countOccurrences(const std::string &text, const std::string &needle)
{
	std::size_t count = 0U;
	std::size_t offset = 0U;
	while ((offset = text.find(needle, offset)) != std::string::npos)
	{
		count++;
		offset += needle.size();
	}
	return count;
}

CBuffer makePacket(uint8_t fi, uint8_t fn, uint8_t sequence, uint8_t commandLead = 0x2EU,
	bool validCommandChecksum = true, bool validSignature = true, uint8_t dt = YSF_DT_DATA_FR_MODE,
	const char *hotspot = "HOTSPOT   ", const char *radio = "RADIO     ", uint8_t ft = 1U)
{
	uint8_t packet[155U] = {};
	std::memcpy(packet, "YSFD", 4U);
	std::memcpy(packet + 4U, hotspot, YSF_CALLSIGN_LENGTH);
	std::memcpy(packet + 14U, radio, YSF_CALLSIGN_LENGTH);
	std::memcpy(packet + 24U, "ALL       ", YSF_CALLSIGN_LENGTH);
	packet[34U] = sequence;
	std::memcpy(packet + 35U, YSF_SYNC_BYTES, YSF_SYNC_LENGTH_BYTES);

	CYSFFICH fich;
	fich.setFI(fi);
	fich.setFN(fn);
	fich.setFT(ft);
	fich.setDT(dt);
	fich.encode(packet + 40U);

	uint8_t data1[20U] = {};
	uint8_t data2[20U] = {};
	data2[0U] = commandLead;
	data2[1U] = validSignature ? 0x47U : 0x46U;
	data2[2U] = 0x63U;
	data2[3U] = 0x5FU;
	data2[4U] = 0x27U;
	data2[5U] = 0x30U;
	data2[6U] = 0x03U;
	data2[7U] = CCRC::addCRC(data2, 7U);
	if (!validCommandChecksum)
		data2[7U] ^= 0x01U;

	CYSFPayload payload;
	payload.writeDataFRModeData1(data1, packet + 35U);
	payload.writeDataFRModeData2(data2, packet + 35U);
	return CBuffer(packet, sizeof(packet));
}

std::array<uint8_t, 20U> syntheticExtendedCommand(uint8_t variant)
{
	std::array<uint8_t, 20U> command{};
	command[0U] = static_cast<uint8_t>(0x30U + variant);
	command[1U] = 0x47U;
	command[2U] = 0x64U;
	command[3U] = 0x5FU;
	for (std::size_t i = 4U; i < command.size(); i++)
		command[i] = static_cast<uint8_t>(0x40U + i + variant);
	return command;
}

CBuffer makeExtendedPacket(uint8_t fi, uint8_t fn, uint8_t sequence, uint8_t variant = 0U,
	bool validApplicationChecksum = true, const char *hotspot = "HOTSPOT   ",
	const char *radio = "RADIO     ", bool validData1Padding = true, bool validData2Padding = true)
{
	CBuffer packet = makePacket(fi, fn, sequence, 0x2EU, true, true,
		YSF_DT_DATA_FR_MODE, hotspot, radio, 2U);
	if (fi != YSF_FI_COMMUNICATIONS)
		return packet;

	uint8_t data1[20U] = {};
	uint8_t data2[20U] = {};
	if (fn == 1U)
	{
		const auto command = syntheticExtendedCommand(variant);
		std::copy(command.begin(), command.end(), data2);
	}
	else if (fn == 2U)
	{
		data1[0U] = 0x47U;
		data1[1U] = 0x52U;
		data1[2U] = 0x7DU;
		data1[3U] = variant;
		data1[4U] = 0x03U;
		std::array<uint8_t, 25U> application{};
		const auto command = syntheticExtendedCommand(variant);
		std::copy(command.begin(), command.end(), application.begin());
		std::copy(data1, data1 + 5U, application.begin() + 20U);
		data1[5U] = CCRC::addCRC(application.data(), application.size());
		if (!validApplicationChecksum)
			data1[5U] ^= 0x01U;
		if (!validData1Padding)
			data1[6U] = 0x01U;
		if (!validData2Padding)
			data2[0U] = 0x01U;
	}
	CYSFPayload payload;
	payload.writeDataFRModeData1(data1, packet.data() + 35U);
	payload.writeDataFRModeData2(data2, packet.data() + 35U);
	return packet;
}

void sendValidExtendedBurst(TestYsfProtocol &protocol, const CIp &ip, uint8_t variant = 0U)
{
	protocol.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U, variant), ip);
	protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U, variant), ip);
	protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U, variant), ip);
	protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U, variant), ip);
	protocol.observe(makeExtendedPacket(YSF_FI_TERMINATOR, 0U, 0x09U, variant), ip);
}

void sendValidBurst(TestYsfProtocol &protocol, const CIp &ip, uint8_t commandLead = 0x2EU)
{
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U, commandLead), ip);
	protocol.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U), ip);
}

void testPreliminaryGmSignatures()
{
	const uint8_t leads[] = {0x2EU, 0x2FU, 0x30U};
	const uint8_t checksums[] = {0x91U, 0x92U, 0x93U};
	for (unsigned int i = 0U; i < 3U; i++)
	{
		const uint8_t lead = leads[i];
		uint8_t signature[7U] = {lead, 0x47U, 0x63U, 0x5FU, 0x27U, 0x30U, 0x03U};
		require(CCRC::addCRC(signature, sizeof(signature)) == checksums[i], "GM command signature checksum changed");
		TestYsfProtocol protocol;
		CoutCapture log;
		const CIp ip(AF_INET, static_cast<uint16_t>(42000U + lead), "127.0.0.1");
		sendValidBurst(protocol, ip, lead);
		protocol.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U), ip);
		require(protocol.pending() == 0U, "valid burst left pending state");
		require(log.str().find("radio RADIO via hotspot HOTSPOT") != std::string::npos,
			"valid burst was not logged with both callsigns");
		require(countOccurrences(log.str(), "YSF native GM presence burst") == 1U,
			"valid burst did not produce exactly one diagnostic");
	}
}

void testInvalidCommand()
{
	const CIp ip(AF_INET, 42001U, "127.0.0.1");
	for (bool checksumFailure : {true, false})
	{
		TestYsfProtocol protocol;
		protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
		protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U, 0x2EU,
			!checksumFailure, checksumFailure), ip);
		require(protocol.pending() == 0U, checksumFailure ? "bad command checksum accepted" : "bad signature accepted");
	}
}

void testInvalidCrcs()
{
	const CIp ip(AF_INET, 42002U, "127.0.0.1");
	TestYsfProtocol protocol;
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	CBuffer badFich = makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U);
	std::memset(badFich.data() + 40U, 0xFF, YSF_FICH_LENGTH_BYTES);
	protocol.observe(badFich, ip);
	require(protocol.pending() == 0U, "invalid FICH CRC accepted");

	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	CBuffer badPayload = makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U);
	for (unsigned int block = 0U; block < 5U; block++)
		std::memset(badPayload.data() + 65U + block * 18U, 0x00, 9U);
	protocol.observe(badPayload, ip);
	require(protocol.pending() == 0U, "invalid DATA1 payload CRC accepted");

	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	badPayload = makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U);
	for (unsigned int block = 0U; block < 5U; block++)
		std::memset(badPayload.data() + 74U + block * 18U, 0x00, 9U);
	protocol.observe(badPayload, ip);
	require(protocol.pending() == 0U, "invalid DATA2 payload CRC accepted");
}

void testOrderingAndIdentifiers()
{
	const CIp ip(AF_INET, 42003U, "127.0.0.1");
	TestYsfProtocol protocol;
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), ip);
	require(protocol.pending() == 0U, "missing frame accepted");

	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	require(protocol.pending() == 0U, "duplicate frame accepted");

	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	CBuffer malformed = makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U);
	malformed.resize(154U);
	protocol.observe(malformed, ip);
	require(protocol.pending() == 0U, "malformed burst frame accepted");

	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	protocol.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U), ip);
	require(protocol.pending() == 0U, "out-of-order frame accepted");

	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U, 0x2EU, true, true,
		YSF_DT_DATA_FR_MODE, "OTHER     "), ip);
	require(protocol.pending() == 0U, "inconsistent source identifiers accepted");
}

void testTimeoutAndIndependentEndpoints()
{
	const CIp first(AF_INET, 42004U, "127.0.0.1");
	const CIp second(AF_INET, 42005U, "127.0.0.1");
	TestYsfProtocol protocol;
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), first);
	protocol.ageAll();
	protocol.expire();
	require(protocol.pending() == 0U, "expired burst retained without packet arrival");

	CoutCapture log;
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), first);
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), second);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), first);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), second);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), first);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), second);
	protocol.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U), first);
	protocol.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U), second);
	require(protocol.pending() == 0U, "independent endpoint bursts interfered");
	require(countOccurrences(log.str(), "YSF native GM presence burst") == 2U,
		"independent endpoint bursts did not both produce diagnostics");
}

void testDnVoiceInterruptsIncompleteBurst()
{
	TestYsfProtocol protocol;
	const CIp ip(AF_INET, 42006U, "127.0.0.1");
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U, 0x2EU, true, true, YSF_DT_VD_MODE2), ip);
	require(protocol.pending() == 0U, "DN voice did not invalidate an incomplete GM burst");
	CoutCapture log;
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), ip);
	protocol.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U), ip);
	require(log.str().empty(), "interrupted GM burst produced a diagnostic");
}

void testMalformedCallsignsAreSanitized()
{
	TestYsfProtocol protocol;
	const CIp ip(AF_INET, 42007U, "127.0.0.1");
	const char hotspot[YSF_CALLSIGN_LENGTH + 1U] = {'H', 'O', 'T', '\n', 'S', 'P', 'O', 'T', ' ', ' ', '\0'};
	const char radio[YSF_CALLSIGN_LENGTH + 1U] = {'R', 'A', '\x01', 'I', 'O', '\x7F', ' ', ' ', ' ', ' ', '\0'};
	CoutCapture log;
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U, 0x2EU, true, true,
		YSF_DT_DATA_FR_MODE, hotspot, radio), ip);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U, 0x2EU, true, true,
		YSF_DT_DATA_FR_MODE, hotspot, radio), ip);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U, 0x2EU, true, true,
		YSF_DT_DATA_FR_MODE, hotspot, radio), ip);
	protocol.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U, 0x2EU, true, true,
		YSF_DT_DATA_FR_MODE, hotspot, radio), ip);
	require(log.str().find("radio RA?IO? via hotspot HOT?SPOT") != std::string::npos,
		"malformed callsigns were not safely sanitized");
	require(log.str().find('\x01') == std::string::npos && log.str().find('\x7F') == std::string::npos,
		"diagnostic retained callsign control characters");
}

void testIpv6EndpointIsolation()
{
	const CIp first(AF_INET6, 42008U, "2001:db8::1");
	const CIp second(AF_INET6, 42008U, "2001:db8::2");
	TestYsfProtocol protocol;
	CoutCapture log;
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), first);
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), second);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), first);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), second);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), first);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), second);
	protocol.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U), first);
	protocol.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U), second);
	require(protocol.pending() == 0U, "IPv6 endpoint bursts interfered");
	require(countOccurrences(log.str(), "YSF native GM presence burst") == 2U,
		"IPv6 endpoint bursts did not both produce diagnostics");
}

void testPacketContentsRemainUnchanged()
{
	TestYsfProtocol protocol;
	const CIp ip(AF_INET, 42009U, "127.0.0.1");
	CoutCapture log;
	const uint8_t fi[] = {YSF_FI_HEADER, YSF_FI_COMMUNICATIONS, YSF_FI_COMMUNICATIONS, YSF_FI_TERMINATOR};
	const uint8_t fn[] = {0U, 0U, 1U, 0U};
	const uint8_t sequence[] = {0x00U, 0x02U, 0x04U, 0x07U};
	for (unsigned int i = 0U; i < 4U; i++)
	{
		CBuffer packet = makePacket(fi[i], fn[i], sequence[i]);
		const std::string before(reinterpret_cast<const char *>(packet.data()), packet.size());
		protocol.observe(packet, ip);
		const std::string after(reinterpret_cast<const char *>(packet.data()), packet.size());
		require(before == after, "observer modified original packet contents");
	}
}

void testPendingBound()
{
	TestYsfProtocol protocol;

	for (unsigned int i = 0U; i < 129U; i++)
	{
		const CIp endpoint(AF_INET, static_cast<uint16_t>(43000U + i), "127.0.0.1");
		protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), endpoint);
	}
	require(protocol.pending() == 128U, "pending burst bound is not 128 endpoints");
}

void testCloseClearsPendingState()
{
	TestYsfProtocol protocol;
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), CIp(AF_INET, 42010U, "127.0.0.1"));
	require(protocol.pending() == 1U, "close-state test did not create pending state");
	protocol.Close();
	require(protocol.pending() == 0U, "protocol close retained pending GM state");
}

void testExtendedBurstsAndRawPackets()
{
	TestYsfProtocol protocol;
	const CIp ip(AF_INET, 44010U, "127.0.0.1");
	CoutCapture log;
	for (uint8_t variant = 0U; variant < 3U; variant++)
	{
		sendValidExtendedBurst(protocol, ip, variant);
		require(protocol.pending() == 0U, "complete extended burst left pending state");
	}
	require(countOccurrences(log.str(), "YSF native GM presence burst") == 3U,
		"three complete extended bursts were not recognized");

	const CBuffer header = makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U, 3U);
	const CBuffer comm0 = makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U, 3U);
	const CBuffer comm1 = makeExtendedPacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U, 3U);
	const CBuffer comm2 = makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U, 3U);
	const CBuffer packets[] = {header, comm0, comm1, comm2};
	for (std::size_t i = 0U; i < 4U; i++)
	{
		protocol.observe(packets[i], ip);
		require(protocol.savedPackets() == i + 1U && protocol.savedPacketEquals(i, packets[i]),
			"observer did not preserve an original extended packet");
	}
	require(protocol.pending() == 1U, "incomplete extended burst was not retained");
	protocol.ageAll();
	protocol.expire();
	require(protocol.pending() == 0U, "incomplete extended burst did not expire");
	require(countOccurrences(log.str(), "YSF native GM presence burst") == 3U,
		"incomplete extended burst produced a diagnostic");
}

void testExtendedValidation()
{
	const CIp ip(AF_INET, 44011U, "127.0.0.1");
	auto prefix = [&ip](TestYsfProtocol &protocol) {
		protocol.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), ip);
	};
	CoutCapture log;
	for (unsigned int fault = 0U; fault < 3U; fault++)
	{
		TestYsfProtocol protocol;
		prefix(protocol);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U, 0U,
			fault != 0U, "HOTSPOT   ", "RADIO     ", fault != 1U, fault != 2U), ip);
		require(protocol.pending() == 0U, "invalid extended checksum or padding was accepted");
	}
	{
		TestYsfProtocol protocol;
		prefix(protocol);
		CBuffer bad = makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U);
		std::memset(bad.data() + 40U, 0xFF, YSF_FICH_LENGTH_BYTES);
		protocol.observe(bad, ip);
		require(protocol.pending() == 0U, "invalid extended FICH was accepted");
	}
	for (unsigned int dataBlock = 0U; dataBlock < 2U; dataBlock++)
	{
		TestYsfProtocol protocol;
		prefix(protocol);
		CBuffer bad = makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U);
		for (unsigned int block = 0U; block < 5U; block++)
			std::memset(bad.data() + 65U + block * 18U + dataBlock * 9U, 0x00, 9U);
		protocol.observe(bad, ip);
		require(protocol.pending() == 0U, "invalid extended payload CRC was accepted");
	}
	{
		TestYsfProtocol protocol;
		protocol.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), ip);
		require(protocol.pending() == 0U, "missing extended frame was accepted");
	}
	{
		TestYsfProtocol protocol;
		protocol.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
		require(protocol.pending() == 0U, "duplicate extended frame was accepted");
	}
	{
		TestYsfProtocol protocol;
		protocol.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U), ip);
		require(protocol.pending() == 0U, "out-of-order extended frame was accepted");
	}
	{
		TestYsfProtocol protocol;
		protocol.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
		require(protocol.pending() == 0U, "mixed FT formats were accepted");
	}
	{
		TestYsfProtocol protocol;
		protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
		require(protocol.pending() == 0U, "reverse mixed FT formats were accepted");
	}
	{
		TestYsfProtocol protocol;
		protocol.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
		protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U, 0x2EU,
			true, true, YSF_DT_DATA_FR_MODE, "HOTSPOT   ", "RADIO     ", 2U), ip);
		require(protocol.pending() == 0U, "Gc signature accepted in an extended burst");
	}
	{
		TestYsfProtocol protocol;
		protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), ip);
		CBuffer mixed = makeExtendedPacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U);
		CYSFFICH fich;
		require(fich.decode(mixed.data() + 40U), "synthetic mixed-format FICH could not decode");
		fich.setFT(1U);
		fich.encode(mixed.data() + 40U);
		protocol.observe(mixed, ip);
		require(protocol.pending() == 0U, "Gd signature accepted in a short burst");
	}
	{
		TestYsfProtocol protocol;
		protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U, 0x2EU,
			true, true, YSF_DT_DATA_FR_MODE, "HOTSPOT   ", "RADIO     ", 3U), ip);
		require(protocol.pending() == 0U, "unsupported FT header was accepted");
	}
	{
		TestYsfProtocol protocol;
		protocol.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 1U, 0x02U), ip);
		require(protocol.pending() == 0U, "incorrect extended FN was accepted");
	}
	{
		TestYsfProtocol protocol;
		prefix(protocol);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U, 0U,
			true, "OTHER     "), ip);
		require(protocol.pending() == 0U, "extended source identity change was accepted");
	}
	{
		TestYsfProtocol protocol;
		prefix(protocol);
		protocol.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U), ip);
		protocol.observe(makeExtendedPacket(YSF_FI_TERMINATOR, 0U, 0x07U), ip);
		require(protocol.pending() == 0U, "incorrect extended terminator sequence was accepted");
	}
	require(log.str().empty(), "invalid extended burst produced a diagnostic");
}

void testNativeGmArbitration()
{
	CNativeGmTestAccess::ConfigureModules();
	const CCallsign radio("RADIO");
	const CIp firstIp(AF_INET, 44001U, "127.0.0.1");
	const CIp secondIp(AF_INET, 44002U, "127.0.0.1");
	const CIp destinationIp(AF_INET, 44003U, "127.0.0.1");
	const CIp otherModuleIp(AF_INET, 44004U, "127.0.0.1");
	const CIp otherProtocolIp(AF_INET, 44005U, "127.0.0.1");
	const auto first = std::make_shared<CYsfClient>(CCallsign("HOTSPOT"), firstIp, 'A');
	const auto second = std::make_shared<CYsfClient>(CCallsign("SECOND"), secondIp, 'A');
	const auto destination = std::make_shared<CYsfClient>(CCallsign("TARGET"), destinationIp, 'A');
	const auto otherModule = std::make_shared<CYsfClient>(CCallsign("THIRD"), otherModuleIp, 'B');
	const auto otherProtocol = std::make_shared<CClient>(CCallsign("OTHER"), otherProtocolIp, 'A');
	CClients *clients = g_Reflector.GetClients();
	clients->AddClient(first);
	clients->AddClient(second);
	clients->AddClient(destination);
	clients->AddClient(otherModule);
	clients->AddClient(otherProtocol);
	g_Reflector.ReleaseClients();

	require(!g_Reflector.IsStreaming('A') && !g_Reflector.IsStreaming('B'), "idle module reported busy");
	require(g_Reflector.IsStreaming('Z'), "missing module reported idle");
	char module = ' ';
	const auto firstToken = g_Reflector.ReserveNativeGm(firstIp, "HOTSPOT", radio, module);
	require(firstToken != 0U && module == 'A', "idle module was not eligible");
	char competingModule = ' ';
	require(g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, competingModule) == 0U,
		"competing burst reserved the same module");
	char independentModule = ' ';
	const auto independentToken = g_Reflector.ReserveNativeGm(otherModuleIp, "THIRD", radio, independentModule);
	require(independentToken != 0U && independentModule == 'B', "independent module was blocked");
	const auto targets = g_Reflector.CompleteNativeGm(firstIp, "HOTSPOT", radio, module, firstToken);
	require(targets.size() == 2U && targets[0] == secondIp && targets[1] == destinationIp,
		"destination filter included source, non-YSF, or another module");
	require(g_Reflector.CompleteNativeGm(secondIp, "SECOND", radio, 'A', 0U).empty(),
		"unreserved competing burst became eligible");
	g_Reflector.CompleteNativeGm(otherModuleIp, "THIRD", radio, independentModule, independentToken);
	module = ' ';
	const auto oldToken = g_Reflector.ReserveNativeGm(firstIp, "HOTSPOT", radio, module);
	g_Reflector.ReleaseNativeGm(module, oldToken);
	const auto newerToken = g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, module);
	require(newerToken != 0U && newerToken != oldToken, "reservation tokens were reused");
	g_Reflector.ReleaseNativeGm(module, oldToken);
	require(g_Reflector.ReserveNativeGm(firstIp, "HOTSPOT", radio, module) == 0U,
		"stale token released a newer reservation");
	g_Reflector.ReleaseNativeGm(module, newerToken);

	module = ' ';
	const auto preemptedToken = g_Reflector.ReserveNativeGm(firstIp, "HOTSPOT", radio, module);
	require(preemptedToken != 0U, "could not reserve before voice");
	CCallsign rpt2("URFABC");
	rpt2.SetCSModule('A');
	auto header = std::make_unique<CDvHeaderPacket>(radio, CCallsign("CQCQCQ"),
		first->GetCallsign(), rpt2, static_cast<uint16_t>(0x1234U), static_cast<uint8_t>(0U));
	clients = g_Reflector.GetClients();
	const auto voice = g_Reflector.OpenStream(header, first);
	g_Reflector.ReleaseClients();
	require(voice != nullptr && voice->IsOpen() && g_Reflector.IsStreaming('A'), "voice did not open over GM");
	require(g_Reflector.CompleteNativeGm(firstIp, "HOTSPOT", radio, 'A', preemptedToken).empty(),
		"preempted GM burst remained eligible");
	require(g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, module) == 0U,
		"busy voice module accepted GM");
	TestYsfProtocol busyExtended;
	busyExtended.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), firstIp);
	busyExtended.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), firstIp);
	busyExtended.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), firstIp);
	busyExtended.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U), firstIp);
	require(busyExtended.pendingReservation() == 0U, "extended GM reserved a busy voice module");
	busyExtended.observe(makeExtendedPacket(YSF_FI_TERMINATOR, 0U, 0x09U), firstIp);
	independentModule = ' ';
	const auto busyIndependent = g_Reflector.ReserveNativeGm(otherModuleIp, "THIRD", radio, independentModule);
	require(busyIndependent != 0U, "voice on another module blocked GM");
	g_Reflector.ReleaseNativeGm(independentModule, busyIndependent);
	voice->Pop();
	g_Reflector.CloseStream(voice);
	require(!g_Reflector.IsStreaming('A'), "voice close left module busy");

	TestYsfProtocol preemptedExtended;
	preemptedExtended.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), firstIp);
	preemptedExtended.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), firstIp);
	preemptedExtended.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), firstIp);
	preemptedExtended.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U), firstIp);
	require(preemptedExtended.pendingReservation() != 0U, "idle extended GM was not reserved");
	auto nextHeader = std::make_unique<CDvHeaderPacket>(radio, CCallsign("CQCQCQ"),
		first->GetCallsign(), rpt2, static_cast<uint16_t>(0x1235U), static_cast<uint8_t>(0U));
	clients = g_Reflector.GetClients();
	const auto nextVoice = g_Reflector.OpenStream(nextHeader, first);
	g_Reflector.ReleaseClients();
	require(nextVoice != nullptr && nextVoice->IsOpen(), "voice did not preempt extended GM");
	nextVoice->Pop();
	g_Reflector.CloseStream(nextVoice);
	char afterVoiceModule = ' ';
	const auto afterVoiceToken = g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, afterVoiceModule);
	require(afterVoiceToken != 0U, "preempted extended GM still held module");
	preemptedExtended.observe(makeExtendedPacket(YSF_FI_TERMINATOR, 0U, 0x09U), firstIp);
	require(g_Reflector.ReserveNativeGm(destinationIp, "TARGET", radio, afterVoiceModule) == 0U,
		"preempted extended GM released a newer reservation");
	g_Reflector.ReleaseNativeGm(afterVoiceModule, afterVoiceToken);
	TestYsfProtocol expiringExtended;
	expiringExtended.observe(makeExtendedPacket(YSF_FI_HEADER, 0U, 0x00U), firstIp);
	expiringExtended.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), firstIp);
	expiringExtended.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), firstIp);
	expiringExtended.observe(makeExtendedPacket(YSF_FI_COMMUNICATIONS, 2U, 0x06U), firstIp);
	require(expiringExtended.pendingReservation() != 0U, "incomplete extended burst had no reservation");
	expiringExtended.ageAll();
	expiringExtended.expire();
	afterVoiceModule = ' ';
	const auto afterExtendedExpiry = g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, afterVoiceModule);
	require(afterExtendedExpiry != 0U, "expired extended burst kept module reserved");
	g_Reflector.ReleaseNativeGm(afterVoiceModule, afterExtendedExpiry);

	module = ' ';
	const auto relinkToken = g_Reflector.ReserveNativeGm(firstIp, "HOTSPOT", radio, module);
	clients = g_Reflector.GetClients();
	first->SetReflectorModule('B');
	g_Reflector.ReleaseClients();
	char replacementModule = ' ';
	const auto afterRelink = g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, replacementModule);
	require(afterRelink != 0U, "relinked source blocked a new burst on its old module");
	require(g_Reflector.CompleteNativeGm(firstIp, "HOTSPOT", radio, 'A', relinkToken).empty(),
		"relinked source retained eligibility");
	require(g_Reflector.ReserveNativeGm(destinationIp, "TARGET", radio, replacementModule) == 0U,
		"old relinked burst released a new reservation");
	g_Reflector.ReleaseNativeGm(replacementModule, afterRelink);
	clients = g_Reflector.GetClients();
	first->SetReflectorModule('A');
	g_Reflector.ReleaseClients();
	module = ' ';
	const auto disconnectedToken = g_Reflector.ReserveNativeGm(firstIp, "HOTSPOT", radio, module);
	clients = g_Reflector.GetClients();
	clients->RemoveClient(first);
	const auto replacement = std::make_shared<CYsfClient>(CCallsign("HOTSPOT"), firstIp, 'A');
	clients->AddClient(replacement);
	g_Reflector.ReleaseClients();
	replacementModule = ' ';
	const auto afterDisconnect = g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, replacementModule);
	require(afterDisconnect != 0U, "disconnected source blocked a new burst");
	require(g_Reflector.CompleteNativeGm(firstIp, "HOTSPOT", radio, module, disconnectedToken).empty(),
		"reconnected endpoint inherited an old reservation");
	require(g_Reflector.ReserveNativeGm(destinationIp, "TARGET", radio, replacementModule) == 0U,
		"old disconnected burst released a new reservation");
	g_Reflector.ReleaseNativeGm(replacementModule, afterDisconnect);
	require(g_Reflector.ReserveNativeGm(firstIp, "SPOOF", radio, module) == 0U,
		"spoofed hotspot identity accepted");
	require(g_Reflector.ReserveNativeGm(firstIp, "HOTSPOT", CCallsign("BAD?"), module) == 0U,
		"invalid radio identity accepted");

	// An incomplete or expired observer burst must release its reservation.
	TestYsfProtocol protocol;
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), firstIp);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), firstIp);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), firstIp);
	require(g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, module) == 0U,
		"incomplete burst did not hold its module reservation");
	protocol.ageAll();
	protocol.expire();
	module = ' ';
	const auto afterExpiry = g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, module);
	require(afterExpiry != 0U, "expired burst kept module reserved");
	g_Reflector.ReleaseNativeGm(module, afterExpiry);
	protocol.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U), firstIp);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), firstIp);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U), firstIp);
	protocol.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U), firstIp);
	module = ' ';
	const auto afterInvalid = g_Reflector.ReserveNativeGm(secondIp, "SECOND", radio, module);
	require(afterInvalid != 0U, "invalid burst kept module reserved");
	g_Reflector.ReleaseNativeGm(module, afterInvalid);

	clients = g_Reflector.GetClients();
	clients->RemoveClient(replacement);
	clients->RemoveClient(second);
	clients->RemoveClient(destination);
	clients->RemoveClient(otherModule);
	clients->RemoveClient(otherProtocol);
	g_Reflector.ReleaseClients();
}

void testNativeGmForwarding()
{
	CNativeGmTestAccess::ConfigureModules();
	const CIp sourceIp(AF_INET, 44101U, "127.0.0.1");
	const CIp destinationIp(AF_INET, 44102U, "127.0.0.1");
	const CIp otherIp(AF_INET, 44103U, "127.0.0.1");
	const CIp nonYsfIp(AF_INET, 44104U, "127.0.0.1");
	const auto source = std::make_shared<CYsfClient>(CCallsign("HOTSPOT"), sourceIp, 'A');
	// The destination's hotspot callsign matches the originating radio.
	const auto destination = std::make_shared<CYsfClient>(CCallsign("RADIO"), destinationIp, 'A');
	const auto other = std::make_shared<CYsfClient>(CCallsign("OTHER"), otherIp, 'B');
	const auto nonYsf = std::make_shared<CClient>(CCallsign("ANOTHER"), nonYsfIp, 'A');
	CClients *clients = g_Reflector.GetClients();
	clients->AddClient(source);
	clients->AddClient(destination);
	clients->AddClient(other);
	clients->AddClient(nonYsf);
	g_Reflector.ReleaseClients();

	{
		TestYsfProtocol disabled;
		CoutCapture log;
		sendValidBurst(disabled, sourceIp);
		disabled.process(std::chrono::steady_clock::now());
		require(disabled.forwarding() == 0U && disabled.sent.empty(), "disabled GM forwarding sent packets");
		require(countOccurrences(log.str(), "YSF native GM presence burst") == 1U,
			"disabled forwarding stopped the observer");
	}
	for (bool extended : {false, true})
	{
		TestYsfProtocol protocol;
		protocol.enableForwarding(true);
		CoutCapture log;
		if (extended)
			sendValidExtendedBurst(protocol, sourceIp);
		else
			sendValidBurst(protocol, sourceIp);
		require(protocol.forwarding() == 1U && protocol.sent.empty(), "complete burst was not scheduled");
		const auto start = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
		const std::size_t packetCount = extended ? 5U : 4U;
		const uint8_t fi[] = {YSF_FI_HEADER, YSF_FI_COMMUNICATIONS, YSF_FI_COMMUNICATIONS,
			YSF_FI_COMMUNICATIONS, YSF_FI_TERMINATOR};
		const uint8_t fn[] = {0U, 0U, 1U, 2U, 0U};
		const uint8_t sequence[] = {0x00U, 0x02U, 0x04U, 0x06U, 0x09U};
		for (std::size_t i = 0U; i < packetCount; i++)
		{
			const auto when = start + std::chrono::milliseconds(100 * i);
			protocol.process(when);
			require(protocol.sent.size() == i + 1U, "paced GM packet was not delivered once");
			const CBuffer original = extended ? makeExtendedPacket(fi[i], fn[i], sequence[i]) :
				makePacket(fi[i == 3U ? 4U : i], i == 3U ? 0U : fn[i],
					i == 3U ? 0x07U : sequence[i]);
			require(protocol.sent.back().endpoint == destinationIp && protocol.sent.back().packet == original,
				"forwarding changed packet bytes, order, or destination");
			if (i + 1U < packetCount)
			{
				protocol.process(when + std::chrono::milliseconds(50));
				require(protocol.sent.size() == i + 1U, "GM packets were sent without pacing");
			}
		}
		require(protocol.forwarding() == 0U, "completed forwarded burst was retained");
		std::vector<CBuffer> forwarded;
		std::vector<CBuffer> nextBeacon;
		for (std::size_t i = 0U; i < packetCount; i++)
		{
			forwarded.push_back(protocol.sent[i].packet);
			nextBeacon.push_back(extended ? makeExtendedPacket(fi[i], fn[i], sequence[i], 1U) :
				makePacket(fi[i == 3U ? 4U : i], i == 3U ? 0U : fn[i],
					i == 3U ? 0x07U : sequence[i], i == 2U ? 0x2FU : 0x2EU));
		}
		const auto completedAt = start + std::chrono::milliseconds(100 * (packetCount - 1U));
		require(protocol.echo(forwarded, destinationIp, start, completedAt), "complete returned burst was not recognized");
		require(!protocol.echo(forwarded, sourceIp, start, completedAt), "originating hotspot was suppressed");
		require(!protocol.echo(forwarded, destinationIp, start - std::chrono::milliseconds(1), completedAt),
			"burst begun before delivery was suppressed");
		require(!protocol.echo({forwarded.front()}, destinationIp, start, completedAt),
			"identical header was suppressed as a complete echo");
		require(!protocol.echo({forwarded.back()}, destinationIp, start, completedAt),
			"identical terminator was suppressed as a complete echo");
		require(!protocol.echo(nextBeacon, destinationIp, start, completedAt),
			"successive beacon with identical header and terminator was suppressed");
		require(!protocol.echo(forwarded, destinationIp, completedAt + std::chrono::milliseconds(1),
			completedAt + std::chrono::milliseconds(1)), "new burst after delivery was suppressed");
		require(!protocol.echo(forwarded, destinationIp, start,
			completedAt + std::chrono::seconds(2)), "expired echo entry was retained");
	}
	TestYsfProtocol beforeVoice;
	beforeVoice.enableForwarding(true);
	sendValidBurst(beforeVoice, sourceIp);
	require(beforeVoice.forwarding() == 1U, "pre-voice test did not schedule GM");
	CCallsign rpt2("URFABC");
	rpt2.SetCSModule('A');
	auto earlyHeader = std::make_unique<CDvHeaderPacket>(CCallsign("RADIO"), CCallsign("CQCQCQ"),
		source->GetCallsign(), rpt2, static_cast<uint16_t>(0x3001U), static_cast<uint8_t>(0U));
	clients = g_Reflector.GetClients();
	const auto earlyVoice = g_Reflector.OpenStream(earlyHeader, source);
	g_Reflector.ReleaseClients();
	require(earlyVoice != nullptr && earlyVoice->IsOpen(), "voice could not preempt GM before its first packet");
	beforeVoice.process(std::chrono::steady_clock::now() + std::chrono::milliseconds(1));
	require(beforeVoice.sent.empty() && beforeVoice.forwarding() == 0U,
		"GM transmitted or retained packets after voice opened first");
	earlyVoice->Pop();
	g_Reflector.CloseStream(earlyVoice);
	char freeModule = ' ';
	const auto freeToken = g_Reflector.ReserveNativeGm(sourceIp, "HOTSPOT", CCallsign("RADIO"), freeModule);
	require(freeToken != 0U, "preempted GM left a stale module reservation");
	g_Reflector.ReleaseNativeGm(freeModule, freeToken);
	TestYsfProtocol recovered;
	recovered.enableForwarding(true);
	sendValidBurst(recovered, sourceIp);
	recovered.process(std::chrono::steady_clock::now() + std::chrono::milliseconds(1));
	require(recovered.sent.size() == 1U, "GM did not recover after voice closed");
	recovered.Close();

	TestYsfProtocol independent;
	independent.enableForwarding(true);
	sendValidBurst(independent, sourceIp);
	char otherModule = ' ';
	const auto otherToken = g_Reflector.ReserveNativeGm(otherIp, "OTHER", CCallsign("RADIO"), otherModule);
	require(otherToken != 0U && otherModule == 'B', "GM on module A blocked independent module B");
	g_Reflector.ReleaseNativeGm(otherModule, otherToken);
	independent.Close();

	TestYsfProtocol destinationRelinked;
	destinationRelinked.enableForwarding(true);
	sendValidBurst(destinationRelinked, sourceIp);
	const auto destinationStart = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
	destinationRelinked.process(destinationStart);
	clients = g_Reflector.GetClients();
	destination->SetReflectorModule('B');
	g_Reflector.ReleaseClients();
	destinationRelinked.process(destinationStart + std::chrono::milliseconds(101));
	require(destinationRelinked.sent.size() == 1U && destinationRelinked.forwarding() == 0U,
		"destination module change did not cancel remaining GM packets");
	clients = g_Reflector.GetClients();
	destination->SetReflectorModule('A');
	g_Reflector.ReleaseClients();

	for (const std::string &blocked : {std::string("HOTSPOT"), std::string("RADIO")})
	{
		TestYsfProtocol permissionChanged;
		permissionChanged.enableForwarding(true);
		if (blocked == "RADIO")
		{
			permissionChanged.observe(makePacket(YSF_FI_HEADER, 0U, 0x00U, 0x2EU, true, true,
				YSF_DT_DATA_FR_MODE, "HOTSPOT   ", "BEACON    "), sourceIp);
			permissionChanged.observe(makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U, 0x2EU, true, true,
				YSF_DT_DATA_FR_MODE, "HOTSPOT   ", "BEACON    "), sourceIp);
			permissionChanged.observe(makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U, 0x2EU, true, true,
				YSF_DT_DATA_FR_MODE, "HOTSPOT   ", "BEACON    "), sourceIp);
			permissionChanged.observe(makePacket(YSF_FI_TERMINATOR, 0U, 0x07U, 0x2EU, true, true,
				YSF_DT_DATA_FR_MODE, "HOTSPOT   ", "BEACON    "), sourceIp);
		}
		else
			sendValidBurst(permissionChanged, sourceIp);
		const auto permissionStart = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
		permissionChanged.process(permissionStart);
		CNativeGmTestAccess::BlockCallsign(blocked);
		permissionChanged.process(permissionStart + std::chrono::milliseconds(101));
		CNativeGmTestAccess::ClearBlockedCallsigns();
		require(permissionChanged.sent.size() == 1U && permissionChanged.forwarding() == 0U,
			"permission change did not cancel remaining GM packets");
	}
	clients = g_Reflector.GetClients();
	clients->RemoveClient(destination);
	const auto sameHotspot = std::make_shared<CYsfClient>(CCallsign("HOTSPOT"), destinationIp, 'A');
	clients->AddClient(sameHotspot);
	g_Reflector.ReleaseClients();
	{
		TestYsfProtocol returned;
		returned.enableForwarding(true);
		CoutCapture log;
		sendValidBurst(returned, sourceIp);
		const auto start = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
		for (unsigned int i = 0U; i < 4U; i++)
			returned.process(start + std::chrono::milliseconds(100U * i));
		require(returned.sent.size() == 4U, "same-callsign hotspot did not receive the original burst");
		for (std::size_t i = 0U; i < returned.sent.size(); i++)
		{
			returned.observe(returned.sent[i].packet, destinationIp);
			if (i == 0U)
				returned.setPendingStart(start + std::chrono::milliseconds(1));
		}
		require(returned.forwarding() == 0U && returned.sent.size() == 4U,
			"exact returned burst was forwarded again");
		require(countOccurrences(log.str(), "YSF native GM presence burst") == 2U,
			"echo suppression hid a valid observer diagnostic");
		sendValidBurst(returned, destinationIp, 0x2FU);
		require(returned.forwarding() == 1U,
			"independent GM burst with identical callsigns was suppressed");
		returned.Close();
	}
	clients = g_Reflector.GetClients();
	clients->RemoveClient(sameHotspot);
	clients->AddClient(destination);
	g_Reflector.ReleaseClients();

	TestYsfProtocol interrupted;
	interrupted.enableForwarding(true);
	sendValidBurst(interrupted, sourceIp);
	const auto start = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
	interrupted.process(start);
	require(interrupted.sent.size() == 1U, "interruption setup did not send first packet");
	auto header = std::make_unique<CDvHeaderPacket>(CCallsign("RADIO"), CCallsign("CQCQCQ"),
		source->GetCallsign(), rpt2, static_cast<uint16_t>(0x2000U), static_cast<uint8_t>(0U));
	clients = g_Reflector.GetClients();
	const auto voice = g_Reflector.OpenStream(header, source);
	g_Reflector.ReleaseClients();
	require(voice != nullptr && voice->IsOpen(), "voice did not preempt paced GM");
	interrupted.process(start + std::chrono::milliseconds(101));
	require(interrupted.sent.size() == 1U && interrupted.forwarding() == 0U,
		"voice did not cancel remaining GM packets");
	require(interrupted.sent.front().packet == makePacket(YSF_FI_HEADER, 0U, 0x00U),
		"interrupted GM sent a fabricated packet");
	voice->Pop();
	g_Reflector.CloseStream(voice);
	interrupted.process(start + std::chrono::milliseconds(301));
	require(interrupted.sent.size() == 1U, "interrupted GM resumed after voice");
	char afterInterruptionModule = ' ';
	const auto afterInterruptionToken = g_Reflector.ReserveNativeGm(sourceIp, "HOTSPOT",
		CCallsign("RADIO"), afterInterruptionModule);
	require(afterInterruptionToken != 0U, "voice interruption left a stale GM reservation");
	g_Reflector.ReleaseNativeGm(afterInterruptionModule, afterInterruptionToken);
	auto subsequentHeader = std::make_unique<CDvHeaderPacket>(CCallsign("RADIO"), CCallsign("CQCQCQ"),
		source->GetCallsign(), rpt2, static_cast<uint16_t>(0x2001U), static_cast<uint8_t>(0U));
	clients = g_Reflector.GetClients();
	const auto subsequentVoice = g_Reflector.OpenStream(subsequentHeader, source);
	g_Reflector.ReleaseClients();
	require(subsequentVoice != nullptr && subsequentVoice->IsOpen(), "voice did not open after GM interruption");
	subsequentVoice->Pop();
	g_Reflector.CloseStream(subsequentVoice);

	TestYsfProtocol relinked;
	relinked.enableForwarding(true);
	sendValidExtendedBurst(relinked, sourceIp);
	const auto relinkStart = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
	relinked.process(relinkStart);
	clients = g_Reflector.GetClients();
	source->SetReflectorModule('B');
	g_Reflector.ReleaseClients();
	relinked.process(relinkStart + std::chrono::milliseconds(101));
	require(relinked.sent.size() == 1U && relinked.forwarding() == 0U,
		"source relink did not cancel scheduled GM");
	clients = g_Reflector.GetClients();
	source->SetReflectorModule('A');
	g_Reflector.ReleaseClients();

	TestYsfProtocol disconnected;
	disconnected.enableForwarding(true);
	sendValidBurst(disconnected, sourceIp);
	const auto disconnectStart = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
	disconnected.process(disconnectStart);
	clients = g_Reflector.GetClients();
	clients->RemoveClient(destination);
	const auto replacement = std::make_shared<CYsfClient>(CCallsign("RADIO"), destinationIp, 'A');
	clients->AddClient(replacement);
	g_Reflector.ReleaseClients();
	disconnected.process(disconnectStart + std::chrono::milliseconds(101));
	require(disconnected.sent.size() == 1U && disconnected.forwarding() == 0U,
		"reconnected destination inherited a partial GM burst");
	require(!disconnected.echo({makePacket(YSF_FI_HEADER, 0U, 0x00U),
		makePacket(YSF_FI_COMMUNICATIONS, 0U, 0x02U),
		makePacket(YSF_FI_COMMUNICATIONS, 1U, 0x04U),
		makePacket(YSF_FI_TERMINATOR, 0U, 0x07U)}, destinationIp,
		disconnectStart, disconnectStart + std::chrono::milliseconds(101)),
		"partially delivered burst entered the echo cache");
	TestYsfProtocol sourceReconnected;
	sourceReconnected.enableForwarding(true);
	sendValidBurst(sourceReconnected, sourceIp);
	const auto sourceStart = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
	sourceReconnected.process(sourceStart);
	clients = g_Reflector.GetClients();
	clients->RemoveClient(source);
	const auto replacementSource = std::make_shared<CYsfClient>(CCallsign("HOTSPOT"), sourceIp, 'A');
	clients->AddClient(replacementSource);
	g_Reflector.ReleaseClients();
	sourceReconnected.process(sourceStart + std::chrono::milliseconds(101));
	require(sourceReconnected.sent.size() == 1U && sourceReconnected.forwarding() == 0U,
		"reconnected source inherited a partial GM burst");
	TestYsfProtocol stale;
	stale.enableForwarding(true);
	sendValidBurst(stale, sourceIp);
	stale.process(std::chrono::steady_clock::now() + std::chrono::milliseconds(200));
	require(stale.sent.empty() && stale.forwarding() == 0U, "late GM job was delivered");
	TestYsfProtocol closing;
	closing.enableForwarding(true);
	sendValidBurst(closing, sourceIp);
	require(closing.forwarding() == 1U, "shutdown test did not schedule GM");
	closing.Close();
	require(closing.forwarding() == 0U, "shutdown retained scheduled GM");
	char releasedModule = ' ';
	const auto releasedToken = g_Reflector.ReserveNativeGm(sourceIp, "HOTSPOT", CCallsign("RADIO"), releasedModule);
	require(releasedToken != 0U, "shutdown retained module reservation");
	g_Reflector.ReleaseNativeGm(releasedModule, releasedToken);

	clients = g_Reflector.GetClients();
	clients->RemoveClient(replacementSource);
	clients->RemoveClient(replacement);
	clients->RemoveClient(other);
	clients->RemoveClient(nonYsf);
	g_Reflector.ReleaseClients();
}

uint8_t hexDigit(char value)
{
	if (value >= '0' && value <= '9')
		return static_cast<uint8_t>(value - '0');
	if (value >= 'a' && value <= 'f')
		return static_cast<uint8_t>(value - 'a' + 10);
	if (value >= 'A' && value <= 'F')
		return static_cast<uint8_t>(value - 'A' + 10);
	throw std::runtime_error("fixture contains a non-hexadecimal character");
}

void replayHexFixture(const char *path, std::size_t expectedDiagnostics, bool expectIncompleteTail)
{
	std::ifstream input(path);
	require(input.good(), "could not open hexadecimal packet fixture");
	TestYsfProtocol protocol;
	const CIp ip(AF_INET, 42100U, "127.0.0.1");
	CoutCapture log;
	std::string line;
	std::size_t packets = 0U;
	while (std::getline(input, line))
	{
		const std::size_t comment = line.find('#');
		if (comment != std::string::npos)
			line.erase(comment);
		std::string hex;
		for (char character : line)
		{
			if (!std::isspace(static_cast<unsigned char>(character)))
				hex.push_back(character);
		}
		if (hex.empty())
			continue;
		require(hex.size() == 310U, "fixture packet is not exactly 155 bytes");
		uint8_t bytes[155U];
		for (std::size_t i = 0U; i < sizeof(bytes); i++)
			bytes[i] = static_cast<uint8_t>((hexDigit(hex[i * 2U]) << 4U) | hexDigit(hex[i * 2U + 1U]));
		CBuffer packet(bytes, sizeof(bytes));
		const std::string before(reinterpret_cast<const char *>(packet.data()), packet.size());
		protocol.observe(packet, ip);
		require(before == std::string(reinterpret_cast<const char *>(packet.data()), packet.size()),
			"fixture replay modified original packet contents");
		packets++;
	}
	require(packets != 0U, "hexadecimal packet fixture was empty");
	if (expectIncompleteTail)
	{
		require(protocol.pending() == 1U, "fixture replay did not retain its incomplete trailing burst");
		protocol.ageAll();
		protocol.expire();
		require(protocol.pending() == 0U, "fixture replay incomplete trailing burst did not expire");
	}
	else
	{
		require(protocol.pending() == 0U, "fixture replay ended with an unexpected incomplete burst");
	}
	const std::string diagnostics = log.str();
	require(countOccurrences(diagnostics, "YSF native GM presence burst") == expectedDiagnostics,
		"fixture replay produced an unexpected diagnostic count");
	require(countOccurrences(diagnostics, "radio RADIO via hotspot HOTSPOT") == expectedDiagnostics,
		"fixture replay diagnostic did not identify synthetic radio and hotspot");
}
}

int main(int argc, char **argv)
{
	try
	{
		require(argc == 1 || argc == 3 || argc == 4,
			"usage: ysf_native_gm_test [hex-fixture-file expected-diagnostic-count [expire-incomplete]]");
		testPreliminaryGmSignatures();
		testNativeVD2Preservation();
		testYsfAssembly();
		testInvalidCommand();
		testInvalidCrcs();
		testOrderingAndIdentifiers();
		testTimeoutAndIndependentEndpoints();
		testDnVoiceInterruptsIncompleteBurst();
		testMalformedCallsignsAreSanitized();
		testIpv6EndpointIsolation();
		testPacketContentsRemainUnchanged();
		testPendingBound();
		testCloseClearsPendingState();
		testExtendedBurstsAndRawPackets();
		testExtendedValidation();
		testNativeGmArbitration();
		testNativeGmForwarding();
		if (argc >= 3)
		{
			std::size_t parsed = 0U;
			const std::string countArgument(argv[2]);
			const unsigned long expectedDiagnostics = std::stoul(countArgument, &parsed);
			require(parsed == countArgument.size(), "expected diagnostic count is not an unsigned integer");
			const bool expectIncompleteTail = argc == 4;
			if (expectIncompleteTail)
				require(std::string(argv[3]) == "expire-incomplete",
					"fixture replay mode must be expire-incomplete");
			replayHexFixture(argv[1], static_cast<std::size_t>(expectedDiagnostics), expectIncompleteTail);
		}
	}
	catch (const std::exception &error)
	{
		std::cerr << "FAIL: " << error.what() << std::endl;
		return 1;
	}

	std::cout << "PASS: native YSF GM observer regression tests" << std::endl;
	return 0;
}
