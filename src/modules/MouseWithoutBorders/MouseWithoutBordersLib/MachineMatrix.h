#pragma once

// Machine matrix (§10): broadcast/receive and neighbour resolution.

#include "MachinePool.h"
#include "Packet.h"

namespace mwb
{
    struct MachineMatrix
    {
        std::array<std::wstring, MAX_MACHINE> slots; // empty string = empty slot
        bool oneRow = true;
        bool circle = false;

        // Index of `name` (case-insensitive), or -1.
        int IndexOf(std::wstring_view name) const;
        bool Contains(std::wstring_view name) const { return IndexOf(name) >= 0; }
        bool operator==(const MachineMatrix&) const = default;
    };

    constexpr int32_t MatrixPacketType(bool oneRow, bool circle) noexcept
    {
        return static_cast<int32_t>(PackageType::Matrix) | (circle ? MatrixSwapFlag : 0) | (oneRow ? 0 : MatrixTwoRowFlag);
    }
    // Four big packets: Type = 0x80|(circle?2:0)|(oneRow?0:4), Src = i+1, Des = ALL, MachineName = slots[i].
    std::array<Packet, MAX_MACHINE> EncodeMatrixPackets(const MachineMatrix& matrix) noexcept;

    enum class MatrixApplyResult
    {
        Ignored,   // Src not in 1..4 or not a matrix packet
        Updated,   // slot updated
        Completed, // Src == 4: flags applied; persist & reconnect
    };
    MatrixApplyResult ApplyMatrixPacket(MachineMatrix& matrix, const Packet& packet);

    enum class Direction
    {
        Left,
        Right,
        Up,
        Down,
    };
    // Returns the neighbour slot index, or nullopt if there is no move.
    std::optional<size_t> NeighbourSlot(const MachineMatrix& matrix, size_t fromSlot, Direction dir);
    // Convenience: by machine name.
    std::optional<std::wstring> NeighbourName(const MachineMatrix& matrix, std::wstring_view from, Direction dir);
}
