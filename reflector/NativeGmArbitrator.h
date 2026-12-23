#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>

class CClient;

// Guard all access with the reflector clients lock. Voice opens preempt a
// reservation; a stale burst token can never release a newer reservation.
class CNativeGmArbitrator
{
public:
	uint64_t Reserve(char module, bool voiceBusy, const std::shared_ptr<CClient> &source)
	{
		if (voiceBusy || m_Reservations.count(module) != 0U)
			return 0U;
		const uint64_t token = ++m_NextToken;
		m_Reservations[module] = {token, source};
		return token;
	}

	bool Owns(char module, uint64_t token) const
	{
		const auto it = m_Reservations.find(module);
		return token != 0U && it != m_Reservations.end() && it->second.token == token;
	}

	bool Owns(char module, uint64_t token, const std::shared_ptr<CClient> &source) const
	{
		const auto it = m_Reservations.find(module);
		return source != nullptr && Owns(module, token) && it->second.source.lock() == source;
	}

	std::shared_ptr<CClient> Source(char module) const
	{
		const auto it = m_Reservations.find(module);
		return it == m_Reservations.end() ? nullptr : it->second.source.lock();
	}

	void Release(char module, uint64_t token)
	{
		if (Owns(module, token))
			m_Reservations.erase(module);
	}

	void Preempt(char module) { m_Reservations.erase(module); }

private:
	uint64_t m_NextToken = 0U;
	struct SReservation
	{
		uint64_t token;
		std::weak_ptr<CClient> source;
	};
	std::unordered_map<char, SReservation> m_Reservations;
};
