#include "pch.h"

#include "Engine/World/Destruction/Fracture/FractureSettings.h"

namespace sw
{
    FractureSettings::FractureSettings() = default;

    bool FractureSettings::isWithinLimits() const
    {
        const uint64 sliceCellCount = static_cast<uint64>( _arrSliceCount[0] ) * _arrSliceCount[1] * _arrSliceCount[2];
        return _listLevelCount.size() <= kMaxLevelCount && _pieceCount <= kMaxPieceCount && sliceCellCount <= kMaxPieceCount;
    }
} // namespace sw
