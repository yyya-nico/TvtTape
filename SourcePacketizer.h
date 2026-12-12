#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// 188バイトのTSパケットを、D-VHSへの送出に使う192バイトのソースパケットに変換する。
// 先頭4バイトは IEC 61883-4 の時刻(サイクル番号13ビット + オフセット12ビット)。
// 次のPCRが来るまでパケットをためて、前後2つのPCRの間に時刻を均等に割り振る。
// 基準にするのは、最初にPCRが現れたPIDの1つだけ(1番組のTSを想定)。
class CSourcePacketizer
{
public:
    static constexpr size_t TS_PACKET_SIZE = 188;
    static constexpr size_t SOURCE_PACKET_SIZE = 192;

    CSourcePacketizer();

    void Reset();

    // pTsPacket は同期の取れた188バイト。時刻が確定したソースパケットを out の末尾に追加する。
    // PCR区間の分だけ出力が遅れる。
    void Push(const uint8_t *pTsPacket, std::vector<uint8_t> &out);

    // ストリームの終端で、残っているパケットを直前の区間の間隔で出力する。
    // 続けて別のストリームを変換する場合は Reset() する。
    void Flush(std::vector<uint8_t> &out);

private:
    void Emit(uint64_t interval, uint64_t packets, bool discontinuity, std::vector<uint8_t> &out);

    std::vector<uint8_t> m_Pending;  // 時刻が未確定の188バイトパケット
    uint64_t m_Time;                 // 出力済みの最後のパケットの時刻(27MHz)
    int m_ReferencePid;
    uint64_t m_ReferencePcr;
    uint64_t m_PacketsSincePcr;
    uint64_t m_LastInterval;         // 直前に確定した区間のPCR差
    uint64_t m_LastPackets;          // 同、パケット数(0なら未確定)
};
