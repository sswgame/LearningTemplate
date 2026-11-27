#include "pch.h"

#include "Engine/Object/Component/BlendVolumeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct BlendVolumeComponentInternal
        {
            /// @brief 기본 상자 반 크기 · 구 반지름(m) — 방 하나.
            static constexpr float32 kDefaultHalfExtent{ 5.0f };
            /// @brief 기본 블렌드 반경(m) — 언리얼 기본 100 cm 와 같다.
            static constexpr float32 kDefaultBlendRadius{ 1.0f };
        };
    } // namespace
} // namespace sw

namespace sw
{
    BlendVolumeComponent::BlendVolumeComponent()
        : _halfExtents{ BlendVolumeComponentInternal::kDefaultHalfExtent, BlendVolumeComponentInternal::kDefaultHalfExtent, BlendVolumeComponentInternal::kDefaultHalfExtent }
        , _radius{ BlendVolumeComponentInternal::kDefaultHalfExtent }
        , _blendRadius{ BlendVolumeComponentInternal::kDefaultBlendRadius }
        , _blendWeight{ 1.0f }
        , _priority{ 0.0f }
        , _shape{ BlendVolumeShape::Box }
    {
    }

    float32 BlendVolumeComponent::computeWeight( const float3& position ) const
    {
        const float32 blendWeight = MathUtil::saturate( _blendWeight );
        // 모양 밖으로 나간 거리(안이면 0 이하). 상자는 축마다 밖으로 나간 양의 길이다(모서리 밖은 모서리까지의 거리).
        float32 outside = 0.0f;
        switch ( _shape )
        {
            case BlendVolumeShape::Unbound:
            {
                return blendWeight;
            }
            case BlendVolumeShape::Box:
            {
                const float3 offset = position - getWorldPosition();
                const float3 excess{ MathUtil::max( MathUtil::abs( offset._x ) - _halfExtents._x, 0.0f ), MathUtil::max( MathUtil::abs( offset._y ) - _halfExtents._y, 0.0f ),
                                     MathUtil::max( MathUtil::abs( offset._z ) - _halfExtents._z, 0.0f ) };
                outside = excess.getLength();
                break;
            }
            case BlendVolumeShape::Sphere:
            {
                outside = ( position - getWorldPosition() ).getLength() - _radius;
                break;
            }
        }
        if ( outside <= 0.0f )
            return blendWeight;
        if ( outside >= _blendRadius )
            return 0.0f;
        return blendWeight * ( 1.0f - outside / _blendRadius );
    }

    float32 BlendVolumeComponent::computeActiveWeight( const float3& position ) const
    {
        if ( isPendingDestroy() || isActive() == false )
            return 0.0f;
        return computeWeight( position );
    }

    bool BlendVolumeComponent::computeStreamingBounds( AABB& outBox ) const
    {
        if ( _shape == BlendVolumeShape::Unbound )
            return false; // 어디에나 — 덮는 자리가 없다(늘 올려 둘 것은 오브젝트가 `_bAlwaysLoaded` 로 정한다)
        const float3 half   = ( _shape == BlendVolumeShape::Box ? _halfExtents : float3{ _radius, _radius, _radius } ) + float3{ _blendRadius, _blendRadius, _blendRadius };
        const float3 center = getWorldPosition();
        outBox              = AABB{ center - half, center + half };
        return true;
    }

    void BlendVolumeComponent::setShape( BlendVolumeShape shape, const float3& halfExtents, float32 radius, float32 blendRadius, float32 blendWeight, float32 priority )
    {
        _shape       = shape;
        _halfExtents = halfExtents;
        _radius      = MathUtil::max( radius, 0.0f );
        _blendRadius = MathUtil::max( blendRadius, 0.0f );
        _blendWeight = MathUtil::saturate( blendWeight );
        _priority    = priority;
    }

    void BlendVolumeComponent::sortByPriority( ContributionList& inoutList )
    {
        VectorUtil::stableSort( inoutList, []( const Contribution& left, const Contribution& right )
        { return left._pVolume->_priority < right._pVolume->_priority; } );
    }
} // namespace sw
