#include "pch.h"

#include "Engine/Animation/Facial/WrinkleMap.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    WrinkleMap::WrinkleMap()
        : _regions{}
        , _intensity{ 1.0f }
    {
    }

    WrinkleMap::WrinkleMap( vector<WrinkleRegionDef> regions, float32 intensity )
        : _regions{ std::move( regions ) }
        , _intensity{ intensity }
    {
    }

    void WrinkleMap::evaluate( span<const hashed_string> expressionNames, span<const float32> expressionWeights, WrinkleWeights& outWeights ) const
    {
        float32 channels[kMaskChannelCount] = {};
        for ( const WrinkleRegionDef& region : _regions )
        {
            if ( region._mask >= kMaskChannelCount )
                continue; // 범위는 PROPERTY( Max ) 가 로드에서 막았다
            float32 sum = 0.0f;
            for ( const WrinkleSourceDef& source : region._sources )
            {
                for ( size_t index = 0; index < expressionNames.size() && index < expressionWeights.size(); ++index )
                {
                    if ( expressionNames[index] == source._expression )
                        sum += source._weight * expressionWeights[index];
                }
            }
            channels[region._mask] += sum * _intensity;
        }
        outWeights._maskA = float4{ MathUtil::saturate( channels[0] ), MathUtil::saturate( channels[1] ), MathUtil::saturate( channels[2] ), MathUtil::saturate( channels[3] ) };
        outWeights._maskB = float4{ MathUtil::saturate( channels[4] ), MathUtil::saturate( channels[5] ), MathUtil::saturate( channels[6] ), MathUtil::saturate( channels[7] ) };
    }

    bool WrinkleMap::validateExpressions( span<const hashed_string> expressionNames, vector<hashed_string>* pOutMissing ) const
    {
        bool bValid = true;
        for ( const WrinkleRegionDef& region : _regions )
        {
            for ( const WrinkleSourceDef& source : region._sources )
            {
                if ( VectorUtil::contains( expressionNames, source._expression ) )
                    continue;
                bValid = false;
                if ( pOutMissing != nullptr )
                    VectorUtil::addUnique( *pOutMissing, source._expression );
            }
        }
        return bValid;
    }
} // namespace sw
