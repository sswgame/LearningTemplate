#include "pch.h"

#include "Engine/World/Destruction/Fracture/FractureSettings.h"

namespace sw
{
    FractureSettings::FractureSettings() = default;

    bool FractureSettings::isWithinLimits() const
    {
        const uint64 sliceCellCount = static_cast<uint64>( _sliceCounts[0] ) * _sliceCounts[1] * _sliceCounts[2];
        return _levelCounts.size() <= kMaxLevelCount && _pieceCount <= kMaxPieceCount && sliceCellCount <= kMaxPieceCount;
    }
} // namespace sw
