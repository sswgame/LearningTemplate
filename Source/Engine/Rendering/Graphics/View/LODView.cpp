#include "pch.h"

#include "Engine/Rendering/Graphics/View/LODView.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    namespace
    {
        struct LODViewInternal
        {
            /** @brief 경계 구 자리의 투영 항입니다. 눈이 구 안이거나 클립 w 가 하한(`SW_LOD_MIN_CLIP_W`) 이하면 `_bMeasurable` 이 false 다. */
            struct SphereProjection
            {
                float32 _clipW{ 0.0f };
                float32 _scaleY{ 0.0f };
                float32 _eyeDistance{ 0.0f }; ///< 눈에서 구 중심까지의 거리
                bool    _bEyeInside{ false };
                bool    _bMeasurable{ false };
            };

            static SphereProjection projectSphere( const LODView& view, const float3& center, float32 radius )
            {
                float32          arrDepthRow[4];
                SphereProjection result{};
                LODView::computeProjectionTerms( view._viewProj, arrDepthRow, result._scaleY );
                result._clipW       = center._x * arrDepthRow[0] + center._y * arrDepthRow[1] + center._z * arrDepthRow[2] + arrDepthRow[3];
                result._eyeDistance = ( center - view._position ).getLength();
                result._bEyeInside  = result._eyeDistance <= radius;
                result._bMeasurable = result._bEyeInside == false && result._clipW > SW_LOD_MIN_CLIP_W;
                return result;
            }
        };
    } // namespace

    float32 LODView::computeScreenSize( const LODView& view, const float3& center, float32 radius )
    {
        // 절두체 밖이면 0 — 판정 식은 GPU 컬링과 같다(Frustum 의 여섯 평면).
        if ( view._frustum.overlapsSphere( center, radius ) == false )
            return 0.0f;
        const LODViewInternal::SphereProjection projection = LODViewInternal::projectSphere( view, center, radius );
        return projection._bMeasurable ? radius * projection._scaleY / projection._clipW : 1.0f;
    }

    float32 LODView::computeAllowedError( const LODView& view, const float3& center, float32 radius, float32 errorNDC )
    {
        if ( view._frustum.overlapsSphere( center, radius ) == false )
            return MathUtil::kMaxFloat;
        const LODViewInternal::SphereProjection projection = LODViewInternal::projectSphere( view, center, radius );
        if ( projection._bEyeInside || projection._scaleY <= 0.0f )
            return 0.0f;
        const float32 depth = projection._bMeasurable ? projection._clipW : projection._eyeDistance;
        return errorNDC * depth / projection._scaleY;
    }

    float32 LODViewSet::computeScreenSize( const float3& center, float32 radius ) const
    {
        float32 screenSize = 0.0f;
        for ( const LODView& view : _listView )
        {
            screenSize = MathUtil::max( screenSize, LODView::computeScreenSize( view, center, radius ) );
        }
        if ( _pendingView.has_value() )
            screenSize = MathUtil::max( screenSize, LODView::computeScreenSize( *_pendingView, center, radius ) );
        return screenSize;
    }

    float32 LODViewSet::computeShadowScreenSize( const float3& center, float32 radius, const float3& shadowEnd, float32 endRadius ) const
    {
        float32    screenSize = 0.0f;
        const auto measure    = [&]( const LODView& view )
        {
            if ( view._frustum.overlapsSweptSphere( center, radius, shadowEnd, endRadius ) == false )
                return;
            const LODViewInternal::SphereProjection projection = LODViewInternal::projectSphere( view, center, radius );
            const float32                           depth      = projection._bMeasurable ? projection._clipW : MathUtil::max( projection._eyeDistance, radius );
            screenSize                                         = MathUtil::max( screenSize, depth > MathUtil::kEpsilon ? radius * projection._scaleY / depth : 1.0f );
        };
        for ( const LODView& view : _listView )
        {
            measure( view );
        }
        if ( _pendingView.has_value() )
            measure( *_pendingView );
        return screenSize;
    }

    float32 LODViewSet::computeAllowedError( const float3& center, float32 radius, float32 errorNDC ) const
    {
        float32 allowed = MathUtil::kMaxFloat;
        for ( const LODView& view : _listView )
        {
            allowed = MathUtil::min( allowed, LODView::computeAllowedError( view, center, radius, errorNDC ) );
        }
        if ( _pendingView.has_value() )
            allowed = MathUtil::min( allowed, LODView::computeAllowedError( *_pendingView, center, radius, errorNDC ) );
        return allowed;
    }

    void LODView::computeProjectionTerms( const float4x4& viewProj, float32 ( &outArrDepthRow )[4], float32& outScaleY )
    {
        outArrDepthRow[0] = viewProj._14;
        outArrDepthRow[1] = viewProj._24;
        outArrDepthRow[2] = viewProj._34;
        outArrDepthRow[3] = viewProj._44;
        outScaleY         = MathUtil::sqrt( viewProj._12 * viewProj._12 + viewProj._22 * viewProj._22 + viewProj._32 * viewProj._32 );
    }
} // namespace sw
