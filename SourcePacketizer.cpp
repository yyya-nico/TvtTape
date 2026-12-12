#include "SourcePacketizer.h"

namespace {

constexpr uint64_t PCR_CLOCK = 27000000;
constexpr uint64_t PCR_MODULO = (1ULL << 33) * 300;
constexpr uint64_t PCR_MAX_INTERVAL = 3000000;  // 約111ms。これ以上の飛びは不連続とみなす

constexpr uint64_t CYCLE_CLOCK = 24576000;
constexpr uint32_t CYCLES_PER_SECOND = 8000;
constexpr uint32_t OFFSETS_PER_CYCLE = 3072;
constexpr uint64_t INITIAL_TIME = 3000 * (PCR_CLOCK / CYCLES_PER_SECOND);  // サイクル3000から始める

// 基準PCRがこれだけのパケット数の間現れなければ、基準を選び直す
constexpr size_t MAX_PENDING_PACKETS = 65536;

void AppendSourcePacket(uint64_t time, const uint8_t *pTsPacket, std::vector<uint8_t> &out)
{
    const uint64_t ticks = time * (CYCLE_CLOCK / 1000) / (PCR_CLOCK / 1000);
    const uint32_t offset = static_cast<uint32_t>(ticks % OFFSETS_PER_CYCLE);
    const uint32_t cycle = static_cast<uint32_t>((ticks / OFFSETS_PER_CYCLE) % CYCLES_PER_SECOND);
    const uint32_t header = (cycle << 12) | offset;

    out.push_back(static_cast<uint8_t>(header >> 24));
    out.push_back(static_cast<uint8_t>(header >> 16));
    out.push_back(static_cast<uint8_t>(header >> 8));
    out.push_back(static_cast<uint8_t>(header));
    out.insert(out.end(), pTsPacket, pTsPacket + CSourcePacketizer::TS_PACKET_SIZE);
}

} // namespace

CSourcePacketizer::CSourcePacketizer()
{
    Reset();
}

void CSourcePacketizer::Reset()
{
    m_Pending.clear();
    m_Time = INITIAL_TIME;
    m_ReferencePid = -1;
    m_ReferencePcr = 0;
    m_PacketsSincePcr = 0;
    m_LastInterval = 0;
    m_LastPackets = 0;
}

void CSourcePacketizer::Push(const uint8_t *pTsPacket, std::vector<uint8_t> &out)
{
    m_Pending.insert(m_Pending.end(), pTsPacket, pTsPacket + TS_PACKET_SIZE);
    ++m_PacketsSincePcr;

    const int pid = ((pTsPacket[1] & 0x1F) << 8) | pTsPacket[2];

    // アダプテーションフィールドがあり、PCRが入る長さで、PCR_flagが立っている
    const bool hasPcr = (pTsPacket[3] & 0x20) && pTsPacket[4] >= 7 && (pTsPacket[5] & 0x10);

    if (!hasPcr || (m_ReferencePid >= 0 && pid != m_ReferencePid)) {
        if (m_Pending.size() >= MAX_PENDING_PACKETS * TS_PACKET_SIZE) {
            // 間隔が一度も決まっていなければ、時刻を付けられないので捨てる
            Flush(out);
            m_ReferencePid = -1;
        }
        return;
    }

    const uint64_t base =
        (static_cast<uint64_t>(pTsPacket[6]) << 25) |
        (static_cast<uint64_t>(pTsPacket[7]) << 17) |
        (static_cast<uint64_t>(pTsPacket[8]) << 9) |
        (static_cast<uint64_t>(pTsPacket[9]) << 1) |
        (pTsPacket[10] >> 7);
    const uint64_t pcr = base * 300 + (((pTsPacket[10] & 1) << 8) | pTsPacket[11]);

    if (m_ReferencePid >= 0) {
        // 逆行した場合は差が大きな値になるので、上限の判定で不連続になる
        const uint64_t interval = (pcr + PCR_MODULO - m_ReferencePcr) % PCR_MODULO;
        const bool discontinuity =
            (pTsPacket[5] & 0x80) || interval == 0 || interval >= PCR_MAX_INTERVAL;

        if (!discontinuity) {
            m_LastInterval = interval;
            m_LastPackets = m_PacketsSincePcr;
            Emit(interval, m_PacketsSincePcr, false, out);
        } else if (m_LastPackets != 0) {
            // PCR差が使えないので、直前の区間の間隔で代用する
            Emit(m_LastInterval, m_LastPackets, true, out);
        }
    }

    m_ReferencePid = pid;
    m_ReferencePcr = pcr;
    m_PacketsSincePcr = 0;
}

void CSourcePacketizer::Flush(std::vector<uint8_t> &out)
{
    if (m_LastPackets != 0)
        Emit(m_LastInterval, m_LastPackets, false, out);
    m_Pending.clear();
    m_PacketsSincePcr = 0;
}

// ためたパケットに、interval / packets ずつ進めた時刻を付けて出力する。
// discontinuity の場合は、最後のパケット(PCRを持つ)に discontinuity_indicator を立てる。
void CSourcePacketizer::Emit(uint64_t interval, uint64_t packets, bool discontinuity, std::vector<uint8_t> &out)
{
    const size_t count = m_Pending.size() / TS_PACKET_SIZE;
    if (count == 0)
        return;

    if (discontinuity)
        m_Pending[m_Pending.size() - TS_PACKET_SIZE + 5] |= 0x80;

    out.reserve(out.size() + count * SOURCE_PACKET_SIZE);
    for (size_t i = 1; i <= count; ++i)
        AppendSourcePacket(m_Time + interval * i / packets, &m_Pending[(i - 1) * TS_PACKET_SIZE], out);

    m_Time += interval * count / packets;
    m_Pending.clear();
}
