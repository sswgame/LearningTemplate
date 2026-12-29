#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceStampDef.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct SurfaceStampDefInternal
        {
            /** @brief 바닥이 평평한 안쪽의 비율입니다 — 이 반경 비율까지는 가장 깊고, 바깥 가장자리까지 부드럽게 올라온다(발바닥 · 바퀴 자국의 평평한 바닥). */
            static constexpr float32 kFlatBottomRatio = 0.55f;
            /** @brief 깔때기 홈이 바깥으로 갈수록 감기는 정도(라디안) — 홈이 곧은 바큇살이 아니라 나선이 된다. */
            static constexpr float32 kFunnelTwist = 6.0f;
            /** @brief 깔때기 홈의 깊이 비율 — 홈 사이 둔덕은 이만큼 덜 꺼진다. */
            static constexpr float32 kFunnelGrooveShare = 0.3f;

            /** @brief 정규 반경 @p radius01(0 = 중심, 1 = 가장자리)의 꺼짐 비율(0..1)입니다. */
            static float32 computeBowl( float32 radius01 ) { return 1.0f - MathUtil::smoothstep( kFlatBottomRatio, 1.0f, radius01 ); }

            /** @brief 가장자리 바깥 @p outside(m)의 테두리 높이(m)입니다 — 폭 안에서 0 → 높이 → 0 으로 솟는다. */
            static float32 computeRim( const SurfaceStampDef& def, float32 outside )
            {
                const bool bNoRim      = def._rimHeight <= 0.0f || def._rimWidth <= 0.0f;
                const bool bOutsideRim = outside < 0.0f || outside >= def._rimWidth;
                if ( bNoRim || bOutsideRim )
                    return 0.0f;
                const float32 ratio = outside / def._rimWidth;
                return def._rimHeight * MathUtil::kUnitArcScale * ratio * ( 1.0f - ratio );
            }

            static float32 computePrintHeight( const SurfaceStampDef& def, float32 right, float32 forward, float32 /*length*/, float32 /*phase*/ )
            {
                const float32 halfWidth  = def._size._x * 0.5f;
                const float32 halfLength = def._size._y * 0.5f;
                const float32 scaledX    = right / halfWidth;
                const float32 scaledZ    = forward / halfLength;
                const float32 radius01   = MathUtil::sqrt( scaledX * scaledX + scaledZ * scaledZ );
                if ( radius01 < 1.0f )
                    return -def._depth * computeBowl( radius01 );
                // 타원 바깥 거리는 짧은 반지름으로 어림한다 — 테두리 폭이 반지름보다 훨씬 작아 모양 차이가 보이지 않는다.
                return computeRim( def, ( radius01 - 1.0f ) * MathUtil::min( halfWidth, halfLength ) );
            }

            static float32 computeTrailHeight( const SurfaceStampDef& def, float32 right, float32 forward, float32 length, float32 /*phase*/ )
            {
                const float32 halfWidth   = def._size._x * 0.5f;
                const float32 halfSegment = ( length > 0.0f ? length : def._size._y ) * 0.5f;
                const float32 along       = MathUtil::clamp( forward, -halfSegment, halfSegment );
                const float32 aside       = forward - along;
                const float32 distance    = MathUtil::sqrt( right * right + aside * aside );
                if ( distance < halfWidth )
                    return -def._depth * computeBowl( distance / halfWidth );
                return computeRim( def, distance - halfWidth );
            }

            static float32 computeFunnelHeight( const SurfaceStampDef& def, float32 right, float32 forward, float32 /*length*/, float32 phase )
            {
                const float32 radius   = def._size._x * 0.5f;
                const float32 distance = MathUtil::sqrt( right * right + forward * forward );
                if ( distance >= radius )
                    return computeRim( def, distance - radius );
                const float32 radius01 = distance / radius;
                float32       share    = 1.0f;
                if ( def._armCount > 0 )
                {
                    const float32 angle  = MathUtil::atan2( right, forward );
                    const float32 groove = 0.5f + 0.5f * MathUtil::cos( static_cast<float32>( def._armCount ) * ( angle - phase ) + radius01 * kFunnelTwist );
                    share                = 1.0f - kFunnelGrooveShare + kFunnelGrooveShare * groove;
                }
                return -def._depth * ( 1.0f - radius01 ) * share;
            }

            static float32 computePrintRadius( const SurfaceStampDef& def, float32 /*length*/ ) { return MathUtil::max( def._size._x, def._size._y ) * 0.5f + def._rimWidth; }

            static float32 computeTrailRadius( const SurfaceStampDef& def, float32 length )
            {
                return ( length > 0.0f ? length : def._size._y ) * 0.5f + def._size._x * 0.5f + def._rimWidth;
            }

            static float32 computeFunnelRadius( const SurfaceStampDef& def, float32 /*length*/ ) { return def._size._x * 0.5f + def._rimWidth; }
        };

        /** @brief 도장 모양 하나의 코드와 성질입니다. */
        struct SurfaceStampShapeInfo
        {
            float32 ( *_pComputeHeight )( const SurfaceStampDef& def, float32 right, float32 forward, float32 length, float32 phase );
            float32 ( *_pComputeInfluenceRadius )( const SurfaceStampDef& def, float32 length );
            bool _bUsesSizeLength; ///< `_size.y`(길이)가 있어야 합니다.
        };

        using Shapes = SurfaceStampDefInternal;

        /** @brief 모양의 표입니다. 줄 순서가 열거자 순서입니다(순서 · 줄 수가 틀리면 컴파일되지 않는다). */
        constexpr EnumArray<SurfaceStampShape, SurfaceStampShapeInfo> kArrShapeInfo = EnumArray<SurfaceStampShape, SurfaceStampShapeInfo>::makeKeyed( {
            { SurfaceStampShape::Print,    { &Shapes::computePrintHeight, &Shapes::computePrintRadius, true }},
            { SurfaceStampShape::Trail,    { &Shapes::computeTrailHeight, &Shapes::computeTrailRadius, true }},
            {SurfaceStampShape::Funnel, { &Shapes::computeFunnelHeight, &Shapes::computeFunnelRadius, false }},
        } );
    } // namespace

    bool SurfaceStampDef::validate( string_view path, string_view owner ) const
    {
        if ( isSet() == false )
            return true;
        bool       bOk            = true;
        const bool bLengthMissing = kArrShapeInfo[_shape]._bUsesSizeLength && _size._y <= 0.0f;
        if ( _size._x <= 0.0f || bLengthMissing )
        {
            SW_LOG_ERROR_ID( "Surface.StampSizeMissing", "%#: stamp of '%#' sinks or raises the ground but has no _size", path, owner );
            bOk = false;
        }
        // 메워지지 않는 도장은 영영 남는다 — 빠뜨린 칸이다(끝없이 남길 자국은 높이장 편집이지 변형 층이 아니다).
        if ( _fillSpeed <= 0.0f )
        {
            SW_LOG_ERROR_ID( "Surface.StampFillMissing", "%#: stamp of '%#' has no _fillSpeed and would never fill back", path, owner );
            bOk = false;
        }
        if ( ( _rimHeight > 0.0f ) != ( _rimWidth > 0.0f ) )
        {
            SW_LOG_ERROR_ID( "Surface.StampRimHalf", "%#: stamp of '%#' sets only one of _rimHeight and _rimWidth", path, owner );
            bOk = false;
        }
        return bOk;
    }

    bool SurfaceRippleDef::validate( string_view path, string_view owner ) const
    {
        if ( ( _depth > 0.0f ) == ( _radius > 0.0f ) )
            return true;
        SW_LOG_ERROR_ID( "Surface.RippleHalf", "%#: '%#' 의 물결이 _depth 와 _radius 가운데 하나만 적었습니다", path, owner );
        return false;
    }

    float32 SurfaceStampDef::computeHeight( float32 right, float32 forward, float32 length, float32 phase ) const
    {
        return kArrShapeInfo[_shape]._pComputeHeight( *this, right, forward, length, phase );
    }

    float32 SurfaceStampDef::computeInfluenceRadius( float32 length ) const
    { return kArrShapeInfo[_shape]._pComputeInfluenceRadius( *this, length ); }
} // namespace sw
