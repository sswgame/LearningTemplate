#include "pch.h"

#include "Engine/Destruction/Fracture/FractureSettings.h"

namespace sw
{
    FractureSettings::FractureSettings()
    {
    }

    bool FractureSettings::isWithinLimits() const
    {
        const uint64 sliceCellCount = static_cast<uint64>( _arrSliceCount[0] ) * _arrSliceCount[1] * _arrSliceCount[2];
        return _listLevelCount.size() <= kMaxLevelCount && _pieceCount <= kMaxPieceCount && sliceCellCount <= kMaxPieceCount;
    }
} // namespace sw
