#include "pch.h"

#include "Engine/Destruction/Fracture/FractureSettings.h"

namespace sw
{
    FractureSettings::FractureSettings()
        : _listLevelCount{}
        , _interiorColor{ 0.809f, 0.786f, 0.748f, 1.0f }
        , _impactPoint{}
        , _clusterRadius{ 0.5f }
        , _clusterFraction{ 0.7f }
        , _interiorUvScale{ 1.0f }
        , _sliceJitter{ 0.15f }
        , _seed{ 1 }
        , _pieceCount{ 16 }
        , _arrSliceCount{ 4, 1, 1 }
        , _maxHullPoint{ 48 }
        , _pattern{ FracturePattern::Uniform }
        , _volume{ FractureVolume::Mesh }
    {
    }
} // namespace sw
