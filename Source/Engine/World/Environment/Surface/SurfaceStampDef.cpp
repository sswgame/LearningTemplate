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
            static float32 computePrintRadius( const SurfaceStampDef& def, float32 /*length*/ ) { return MathUtil::max( def._size._x, def._size._y ) * 0.5f + def._rimWidth; }

            static float32 computeTrailRadius( const SurfaceStampDef& def, float32 length )
            {
                return ( length > 0.0f ? length : def._size._y ) * 0.5f + def._size._x * 0.5f + def._rimWidth;
            }

            static float32 computeFunnelRadius( const SurfaceStampDef& def, float32 /*length*/ ) { return def._size._x * 0.5f + def._rimWidth; }
        };

        /** @brief 도장 모양 하나의 반경과 성질입니다. 높이 식은 셰이더와 함께 읽는 `shared/surface/surface_deform_math.hlsli` 에 있다. */
        struct SurfaceStampShapeInfo
        {
            float32 ( *_pComputeInfluenceRadius )( const SurfaceStampDef& def, float32 length );
            bool _bUsesSizeLength; ///< `_size.y`(길이)가 있어야 합니다.
        };

        using Shapes = SurfaceStampDefInternal;

        /** @brief 모양의 표입니다. 줄 순서가 열거자 순서입니다(순서 · 줄 수가 틀리면 컴파일되지 않는다). */
        constexpr EnumArray<SurfaceStampShape, SurfaceStampShapeInfo> kArrShapeInfo = EnumArray<SurfaceStampShape, SurfaceStampShapeInfo>::makeKeyed( {
            { SurfaceStampShape::Print,   { &Shapes::computePrintRadius, true }},
            { SurfaceStampShape::Trail,   { &Shapes::computeTrailRadius, true }},
            {SurfaceStampShape::Funnel, { &Shapes::computeFunnelRadius, false }},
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

    float32 SurfaceStampDef::computeInfluenceRadius( float32 length ) const
    { return kArrShapeInfo[_shape]._pComputeInfluenceRadius( *this, length ); }
} // namespace sw
