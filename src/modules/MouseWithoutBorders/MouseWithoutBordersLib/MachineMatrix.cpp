#include "MachineMatrix.h"

namespace mwb
{
    int MachineMatrix::IndexOf(std::wstring_view name) const
    {
        const std::wstring_view n = Trim(name);
        if (n.empty())
            return -1;
        for (size_t i = 0; i < slots.size(); ++i)
            if (!slots[i].empty() && EqualsIgnoreCase(Trim(slots[i]), n))
                return static_cast<int>(i);
        return -1;
    }


    std::array<Packet, MAX_MACHINE> EncodeMatrixPackets(const MachineMatrix& matrix) noexcept
    {
        std::array<Packet, MAX_MACHINE> packets{};
        for (size_t i = 0; i < MAX_MACHINE; ++i)
        {
            packets[i].SetType(MatrixPacketType(matrix.oneRow, matrix.circle));
            packets[i].SetSrc(static_cast<uint32_t>(i + 1));
            packets[i].SetDes(ID_ALL);
            packets[i].SetMachineName(matrix.slots[i]);
        }
        return packets;
    }

    MatrixApplyResult ApplyMatrixPacket(MachineMatrix& matrix, const Packet& packet)
    {
        const int32_t type = packet.TypeValue();
        if (!IsMatrixType(type))
            return MatrixApplyResult::Ignored;
        const uint32_t src = packet.Src();
        if (src < 1 || src > MAX_MACHINE)
            return MatrixApplyResult::Ignored;
        matrix.slots[src - 1] = packet.MachineName();
        if (src == MAX_MACHINE)
        {
            matrix.circle = (type & MatrixSwapFlag) != 0;
            matrix.oneRow = (type & MatrixTwoRowFlag) == 0;
            return MatrixApplyResult::Completed;
        }
        return MatrixApplyResult::Updated;
    }

    std::optional<size_t> NeighbourSlot(const MachineMatrix& m, size_t from, Direction dir)
    {
        if (from >= MAX_MACHINE)
            return std::nullopt;
        auto nonEmpty = [&](size_t i) { return !Trim(m.slots[i]).empty(); };

        if (m.oneRow)
        {
            if (dir == Direction::Up || dir == Direction::Down)
                return std::nullopt;
            if (dir == Direction::Right)
            {
                for (size_t i = from + 1; i < MAX_MACHINE; ++i)
                    if (nonEmpty(i))
                        return i;
                if (m.circle)
                    for (size_t i = 0; i < from; ++i)
                        if (nonEmpty(i))
                            return i;
                return std::nullopt;
            }
            // Left
            for (size_t i = from; i-- > 0;)
                if (nonEmpty(i))
                    return i;
            if (m.circle)
                for (size_t i = MAX_MACHINE; i-- > from + 1;)
                    if (nonEmpty(i))
                        return i;
            return std::nullopt;
        }

        // Two rows: [0 1 / 2 3]
        std::optional<size_t> target;
        const size_t col = from % 2;
        const size_t row = from / 2;
        switch (dir)
        {
        case Direction::Right:
            if (col == 0)
                target = from + 1;
            else if (m.circle)
                target = from - 1;
            break;
        case Direction::Left:
            if (col == 1)
                target = from - 1;
            else if (m.circle)
                target = from + 1;
            break;
        case Direction::Down:
            if (row == 0)
                target = from + 2;
            else if (m.circle)
                target = from - 2;
            break;
        case Direction::Up:
            if (row == 1)
                target = from - 2;
            else if (m.circle)
                target = from + 2;
            break;
        }
        if (target && !nonEmpty(*target))
            return std::nullopt;
        return target;
    }

    std::optional<std::wstring> NeighbourName(const MachineMatrix& matrix, std::wstring_view from, Direction dir)
    {
        const int idx = matrix.IndexOf(from);
        if (idx < 0)
            return std::nullopt;
        const auto n = NeighbourSlot(matrix, static_cast<size_t>(idx), dir);
        if (!n)
            return std::nullopt;
        return matrix.slots[*n];
    }
}
