#include "pch.h"

#include "Engine/World/Object/Component/BlendVolumeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    BlendVolumeComponent::BlendVolumeComponent( GameObject& owner )
        : SceneComponent{ owner }
    {
    }

    float32 BlendVolumeComponent::computeWeight( const float3& position ) const
    {
        return MathUtil::saturate( _blendWeight ) * _volume.computeBlendWeight( position - getWorldPosition(), _blendRadius );
    }

    float32 BlendVolumeComponent::computeActiveWeight( const float3& position ) const
    {
        if ( isPendingDestroy() || isActiveInHierarchy() == false )
            return 0.0f;
        return computeWeight( position );
    }

    bool BlendVolumeComponent::tryComputeStreamingBounds( AABB& outBox ) const
    {
        // 무한 볼륨은 덮는 자리가 없다(늘 올려 둘 것은 오브젝트가 `_bAlwaysLoaded` 로 정한다).
        return _volume.tryComputeBounds( getWorldPosition(), _blendRadius, outBox );
    }

    void BlendVolumeComponent::setVolume( const VolumeShape& volume, float32 blendRadius, float32 blendWeight, float32 priority )
    {
        _volume      = volume;
        _blendRadius = MathUtil::max( blendRadius, 0.0f );
        _blendWeight = MathUtil::saturate( blendWeight );
        _priority    = priority;
    }

    void BlendVolumeComponent::setBlendTime( Duration blendTime )
    {
        _blendTime = MathUtil::max( blendTime, Duration::zero() );
    }

    void BlendVolumeComponent::sortByPriority( ContributionList& inoutList )
    {
        VectorUtil::sort<SortStability::Stable>( inoutList, []( const Contribution& left, const Contribution& right )
        { return left._pVolume->_priority < right._pVolume->_priority; } );
    }
} // namespace sw
