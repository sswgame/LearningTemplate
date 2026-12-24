#include "pch.h"

#include "Engine/Rendering/Visual/StrandHairShape.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct StrandHairShapeInternal
        {
            static constexpr float32 kGoldenAngle = 2.39996323f;
            static constexpr float32 kMinLength   = 0.001f;
        };
    } // namespace
} // namespace sw

namespace sw
{
    void StrandHairShape::sanitize()
    {
        _strandCount = MathUtil::clamp( _strandCount, 1u, kMaxStrandCount );
        _pointCount  = MathUtil::clamp( _pointCount, kMinPointCount, kMaxPointCount );
        _length      = MathUtil::max( _length, StrandHairShapeInternal::kMinLength );
        _rootRadius  = MathUtil::max( _rootRadius, StrandHairShapeInternal::kMinLength );
        _capAngle    = MathUtil::clamp( _capAngle, 0.0f, MathUtil::kPi );
        _droop       = MathUtil::max( _droop, 0.0f );
    }

    void StrandHairShape::buildRestPoints( vector<float4>& outListPoint ) const
    {
        outListPoint.clear();
        outListPoint.reserve( static_cast<size_t>( _strandCount ) * _pointCount );
        const float32 capHeight     = 1.0f - MathUtil::cos( _capAngle );
        const float32 segmentCount  = static_cast<float32>( _pointCount - 1 );
        const float32 segmentLength = _length / segmentCount;
        for ( uint32 strandIndex = 0; strandIndex < _strandCount; ++strandIndex )
        {
            // 높이를 고르게 나누면 구 위의 넓이가 고르다(아르키메데스). 둘레 방향은 황금각이라 줄이 생기지 않는다.
            const float32 fraction = ( static_cast<float32>( strandIndex ) + 0.5f ) / static_cast<float32>( _strandCount );
            const float32 height   = 1.0f - fraction * capHeight;
            const float32 ring     = MathUtil::sqrt( MathUtil::max( 1.0f - height * height, 0.0f ) );
            const float32 angle    = StrandHairShapeInternal::kGoldenAngle * static_cast<float32>( strandIndex );
            const float3  normal{ ring * MathUtil::cos( angle ), height, ring * MathUtil::sin( angle ) };
            const float3  root      = normal * _rootRadius;
            const float3  direction = ( normal + float3{ 0.0f, -_droop, 0.0f } ).normalize();
            for ( uint32 pointIndex = 0; pointIndex < _pointCount; ++pointIndex )
            {
                const float3 position = root + direction * ( segmentLength * static_cast<float32>( pointIndex ) );
                outListPoint.emplace_back( position, static_cast<float32>( pointIndex ) / segmentCount );
            }
        }
    }
} // namespace sw
