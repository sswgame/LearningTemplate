#include "pch.h"

#include "Engine/Environment/Terrain/TerrainLayerRule.h"

#include "terrain_layer_math.hlsli"

namespace sw
{
    float32 TerrainLayerRule::computeCoverage( float32 slopeRadians, float32 altitude ) const
    {
        return shadermath::TerrainLayerMath::computeCoverage( _strength, slopeRadians, _slopeMin.radians(), _slopeMax.radians(), _slopeFade.radians(), altitude, _altitudeRange._x, _altitudeRange._y,
                                                              _altitudeFade );
    }

    float32 TerrainLayerRule::computeBand( float32 value, float32 low, float32 high, float32 fade )
    {
        return shadermath::TerrainLayerMath::computeBand( value, low, high, fade );
    }

    float32 TerrainLayerRule::computeSlopeRadians( float32 normalY )
    {
        return shadermath::TerrainLayerMath::computeSlopeRadians( normalY );
    }
} // namespace sw
