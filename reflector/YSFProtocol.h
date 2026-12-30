//  Copyright © 2015 Jean-Luc Deltombe (LX3JL). All rights reserved.

// urfd -- The universal reflector
// Copyright © 2021 Thomas A. Early N7TAE
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#pragma once

#include <array>
#include <chrono>
#include <vector>

#include "Defines.h"
#include "Timer.h"
#include "Protocol.h"
#include "DVHeaderPacket.h"
#include "DVFramePacket.h"
#include "YSFDefines.h"
#include "YSFFich.h"
#include "WiresXInfo.h"
#include "WiresXCmdHandler.h"

////////////////////////////////////////////////////////////////////////////////////////
// define


// Wires-X commands
#define WIRESX_CMD_UNKNOWN          0
#define WIRESX_CMD_DX_REQ           1
#define WIRESX_CMD_ALL_REQ          2
#define WIRESX_CMD_SEARCH_REQ       3
#define WIRESX_CMD_CONN_REQ         4
#define WIRESX_CMD_DISC_REQ         5

// YSF Module ID
#define YSF_MODULE_ID             'B'

////////////////////////////////////////////////////////////////////////////////////////
// class

class CYsfStreamCacheItem
{
public:
	CYsfStreamCacheItem()     {}
	~CYsfStreamCacheItem()    {}
	void Start(const CDvHeaderPacket &header)
	{
		m_dvHeader = header;
		m_streamId = header.GetStreamId();
		m_generation = header.GetLocalStreamGeneration();
		m_frameMask = 0;
		m_hasHeader = true;
	}
	bool End(uint16_t streamId, uint64_t generation)
	{
		if (!m_hasHeader || m_streamId != streamId || m_generation != generation)
			return false;
		m_frameMask = 0;
		m_hasHeader = false;
		return true;
	}
	bool AddFrame(const CDvFramePacket &frame)
	{
		const uint8_t sid = frame.GetYsfPacketSubId();
		if (sid > 4 || !m_hasHeader || m_streamId != frame.GetStreamId() ||
			m_generation != frame.GetLocalStreamGeneration())
			return false;
		if (sid == 0)
		{
			m_frameMask = 0;
			m_networkFrame = frame.GetYsfPacketFrameId();
			m_frameNumber = frame.GetYsfPacketId();
		}
		if (m_frameMask != static_cast<uint8_t>((1U << sid) - 1U) ||
			m_networkFrame != frame.GetYsfPacketFrameId() ||
			m_frameNumber != frame.GetYsfPacketId())
		{
			m_frameMask = 0;
			return false;
		}
		m_dvFrames[sid] = frame;
		m_frameMask |= static_cast<uint8_t>(1U << sid);
		if (sid == 4)
		{
			m_frameMask = 0;
			return true;
		}
		return false;
	}

	CDvHeaderPacket m_dvHeader;
	CDvFramePacket  m_dvFrames[5];
	uint8_t m_frameMask = 0;
	uint16_t m_streamId = 0;
	uint64_t m_generation = 0;
	uint8_t m_networkFrame = 0;
	uint8_t m_frameNumber = 0;
	bool m_hasHeader = false;

	//uint8_t  m_uiSeqId;
};

class CYsfProtocol : public CProtocol
{
public:
	// constructor
	CYsfProtocol();

	// initialization
	bool Initialize(const char *type, const EProtocol ptype, const uint16_t port, const bool has_ipv4, const bool has_ipv6);
	void Close(void);

	// task
	void Task(void);

protected:
	struct SNativeGmBurst;
	// Native Yaesu GM diagnostic observer
	void ObserveNativeGmPacket(const CBuffer &, const CIp &);
	void ExpireNativeGmBursts(void);
	void ProcessNativeGmForwarding(std::chrono::steady_clock::time_point);
	bool IsNativeGmEcho(const SNativeGmBurst &, std::chrono::steady_clock::time_point);
	virtual void SendNativeGmPacket(const CBuffer &, const CIp &);

	// queue helper
	void HandleQueue(void);

	// keepalive helpers
	void HandleKeepalives(void);

	// stream helpers
	void OnDvHeaderPacketIn(std::unique_ptr<CDvHeaderPacket> &, const CIp &);

	// DV packet decoding helpers
	bool IsValidConnectPacket(const CBuffer &, CCallsign *);
	bool IsValidDisconnectPacket(const CBuffer &);
	bool IsValidDvPacket(const CBuffer &, CYSFFICH *);
	bool IsValidDvHeaderPacket(const CIp &, const CYSFFICH &, const CBuffer &, std::unique_ptr<CDvHeaderPacket> &, std::array<std::unique_ptr<CDvFramePacket>, 5> &);
	bool IsValidDvFramePacket(const CIp &, const CYSFFICH &, const CBuffer &, std::unique_ptr<CDvHeaderPacket> &, std::array<std::unique_ptr<CDvFramePacket>, 5> &);
	bool IsValidDvLastFramePacket(const CIp &, const CYSFFICH &, const CBuffer &, std::unique_ptr<CDvFramePacket> &, std::unique_ptr<CDvFramePacket> &);

	// DV packet encoding helpers
	void EncodeConnectAckPacket(CBuffer *) const;
	//void EncodeConnectNackPacket(const CCallsign &, char, CBuffer *);
	//void EncodeDisconnectPacket(CBuffer *, std::shared_ptr<CClient>);
	bool EncodeYSFHeaderPacket(const CDvHeaderPacket &, CBuffer *) const;
	bool EncodeYSFPacket(const CDvHeaderPacket &, const CDvFramePacket *, CBuffer *) const;
	bool EncodeLastYSFPacket(const CDvHeaderPacket &, CBuffer *) const;

	// Wires-X packet decoding helpers
	bool IsValidwirexPacket(const CBuffer &, CYSFFICH *, CCallsign *, int *, int*);

	// server status packet decoding helpers
	bool IsValidServerStatusPacket(const CBuffer &) const;
	bool IsValidInfoPacket(const CBuffer &) const;
	bool IsValidAckPacket(const CBuffer &) const;
	bool IsValidOptionsPacket(const CBuffer &) const;
	uint32_t CalcHash(const uint8_t *, int) const;

	// server status packet encoding helpers
	bool EncodeServerStatusPacket(CBuffer *) const;

	// uiStreamId helpers
	uint32_t IpToStreamId(const CIp &) const;

	// debug
	bool DebugTestDecodePacket(const CBuffer &);
	bool DebugDumpHeaderPacket(const CBuffer &);
	bool DebugDumpDvPacket(const CBuffer &);
	bool DebugDumpLastDvPacket(const CBuffer &);

protected:
	struct SNativeGmBurst
	{
		CIp endpoint;
		std::array<uint8_t, 20U> sourceIds;
		std::array<uint8_t, 20U> extendedCommand;
		std::vector<CBuffer> packets;
		unsigned int nextFrame;
		unsigned int frameTotal;
		std::chrono::steady_clock::time_point started;
		char module = ' ';
		uint64_t reservation = 0U;
	};

	std::vector<SNativeGmBurst> m_NativeGmBursts;
	struct SNativeGmForward
	{
		CIp source;
		std::string hotspot, radio;
		char module;
		uint64_t reservation;
		std::vector<CBuffer> packets;
		std::vector<std::weak_ptr<CClient>> recipients;
		std::vector<CIp> deliveredEndpoints;
		std::size_t nextPacket = 0U;
		std::chrono::steady_clock::time_point firstSent, nextAt, expiresAt;
	};
	struct SNativeGmEcho
	{
		CIp endpoint;
		std::vector<CBuffer> packets;
		std::chrono::steady_clock::time_point firstSent, lastSent, expiresAt;
	};
	std::unordered_map<char, SNativeGmForward> m_NativeGmForwards;
	std::vector<SNativeGmEcho> m_NativeGmEchoes;
	bool m_NativeGmForwardingEnabled = false;
	bool m_NativeVD2PreservationEnabled = false;

	// for keep alive
	CTimer m_LastKeepaliveTime;

	// for queue header caches
	std::unordered_map<char, CYsfStreamCacheItem> m_StreamsCache;

	// for wires-x
	CWiresxCmdHandler   m_WiresxCmdHandler;
	unsigned char m_seqNo;

	// config data
	char m_AutolinkModule;
	unsigned m_RegistrationId;
	std::string m_RegistrationName, m_RegistrationDesc;
};
