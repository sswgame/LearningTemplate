#include "pch.h"

#include "Engine/Animation/Rig/RigPoseBuffer.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Rig/RigIKSolver.h"

namespace sw
{
    namespace
    {
        struct RigPoseBufferInternal
        {
            /** @brief 부모 스케일을 걷어 냅니다(성분별 나눗셈). 0 에 가까운 스케일 성분은 걷어 낼 수 없어 그 값을 그대로 둡니다 — `Pose` 의 스케일 비율(0 이면 1)과 뜻이 다르다. */
            static float3 removeParentScale( const float3& lhs, const float3& rhs )
            {
                const float32 x = MathUtil::abs( rhs._x ) > MathUtil::kEpsilon ? lhs._x / rhs._x : lhs._x;
                const float32 y = MathUtil::abs( rhs._y ) > MathUtil::kEpsilon ? lhs._y / rhs._y : lhs._y;
                const float32 z = MathUtil::abs( rhs._z ) > MathUtil::kEpsilon ? lhs._z / rhs._z : lhs._z;
                return float3{ x, y, z };
            }
        };
    } // namespace

    RigPoseBuffer::RigPoseBuffer()
        : _parents{}
        , _localTranslations{}
        , _localRotations{}
        , _localScales{}
        , _segmentScales{}
        , _modelPositions{}
        , _modelRotations{}
        , _modelScales{}
        , _dirtyList{}
        , _firstDirty{ 0 }
    {
    }

    void RigPoseBuffer::initialize( const Pose& localPose, const vector<int32>& parents )
    {
        const uint32 boneCount = MathUtil::min( localPose.getBoneCount(), static_cast<uint32>( parents.size() ) );
        _parents.assign( parents.begin(), parents.begin() + boneCount );
        _localTranslations.assign( localPose.getTranslations().begin(), localPose.getTranslations().begin() + boneCount );
        _localRotations.assign( localPose.getRotations().begin(), localPose.getRotations().begin() + boneCount );
        _localScales.assign( localPose.getScales().begin(), localPose.getScales().begin() + boneCount );
        _segmentScales = localPose.getSegmentScales();
        if ( _segmentScales.empty() == false )
            _segmentScales.resize( boneCount, float3{ 1.0f, 1.0f, 1.0f } );
        _modelPositions.resize( boneCount );
        _modelRotations.resize( boneCount );
        _modelScales.resize( boneCount );
        _dirtyList.assign( boneCount, SW_TRUE );
        _firstDirty = 0;
    }

    void RigPoseBuffer::writeTo( Pose& outPose ) const
    {
        const uint32 boneCount    = MathUtil::min( outPose.getBoneCount(), getBoneCount() );
        float3*      pTranslation = outPose.getTranslationData();
        quaternion*  pRotation    = outPose.getRotationData();
        float3*      pScale       = outPose.getScaleData();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            pTranslation[boneIndex] = _localTranslations[boneIndex];
            pRotation[boneIndex]    = _localRotations[boneIndex];
            pScale[boneIndex]       = _localScales[boneIndex];
        }
    }

    bool RigPoseBuffer::isAncestorOf( int32 ancestorIndex, int32 boneIndex ) const
    {
        if ( ancestorIndex < 0 )
            return false;
        int32 current = boneIndex;
        while ( current >= 0 )
        {
            if ( current == ancestorIndex )
                return true;
            current = _parents[static_cast<uint32>( current )];
        }
        return false;
    }

    BoneTransform RigPoseBuffer::getLocal( uint32 boneIndex ) const
    {
        BoneTransform transform{};
        transform._translation = _localTranslations[boneIndex];
        transform._rotation    = _localRotations[boneIndex];
        transform._scale       = _localScales[boneIndex];
        return transform;
    }

    void RigPoseBuffer::setLocal( uint32 boneIndex, const BoneTransform& transform )
    {
        _localTranslations[boneIndex] = transform._translation;
        _localRotations[boneIndex]    = transform._rotation;
        _localScales[boneIndex]       = transform._scale;
        markDirty( boneIndex );
    }

    void RigPoseBuffer::setLocalRotation( uint32 boneIndex, const quaternion& rotation )
    {
        _localRotations[boneIndex] = rotation;
        markDirty( boneIndex );
    }

    void RigPoseBuffer::markDirty( uint32 boneIndex )
    {
        _dirtyList[boneIndex] = SW_TRUE;
        _firstDirty           = MathUtil::min( boneIndex, _firstDirty );
    }

    void RigPoseBuffer::refreshModel()
    {
        const uint32 boneCount = getBoneCount();
        if ( _firstDirty >= boneCount )
            return;
        for ( uint32 boneIndex = _firstDirty; boneIndex < boneCount; ++boneIndex )
        {
            const int32 parentIndex  = _parents[boneIndex];
            const bool  bParentDirty = parentIndex >= 0 && _dirtyList[static_cast<uint32>( parentIndex )] == SW_TRUE;
            if ( _dirtyList[boneIndex] == SW_FALSE && bParentDirty == false )
                continue;
            _dirtyList[boneIndex] = SW_TRUE; // 자손에게 전한다
            if ( parentIndex < 0 )
            {
                _modelPositions[boneIndex] = _localTranslations[boneIndex];
                _modelRotations[boneIndex] = _localRotations[boneIndex];
                _modelScales[boneIndex]    = _localScales[boneIndex];
                continue;
            }
            const uint32      parent         = static_cast<uint32>( parentIndex );
            const quaternion& parentRotation = _modelRotations[parent];
            const float3      scaled         = float3::multiply( _localTranslations[boneIndex], computeSegmentScaled( parent ) );
            _modelPositions[boneIndex]       = _modelPositions[parent] + float3::transform( scaled, parentRotation );
            _modelRotations[boneIndex]       = ( parentRotation * _localRotations[boneIndex] ).normalized();
            _modelScales[boneIndex]          = float3::multiply( _localScales[boneIndex], _modelScales[parent] );
        }
        for ( uint32 boneIndex = _firstDirty; boneIndex < boneCount; ++boneIndex )
        {
            _dirtyList[boneIndex] = SW_FALSE;
        }
        _firstDirty = boneCount;
    }

    float3 RigPoseBuffer::getModelPosition( uint32 boneIndex )
    {
        refreshModel();
        return _modelPositions[boneIndex];
    }

    quaternion RigPoseBuffer::getModelRotation( uint32 boneIndex )
    {
        refreshModel();
        return _modelRotations[boneIndex];
    }

    float3 RigPoseBuffer::getModelScale( uint32 boneIndex )
    {
        refreshModel();
        return computeSegmentScaled( boneIndex );
    }

    float4x4 RigPoseBuffer::getModelMatrix( uint32 boneIndex )
    {
        refreshModel();
        return float4x4::makeTrs( _modelPositions[boneIndex], _modelRotations[boneIndex], computeSegmentScaled( boneIndex ) );
    }

    float3 RigPoseBuffer::computeSegmentScaled( uint32 boneIndex ) const
    {
        return _segmentScales.empty() ? _modelScales[boneIndex] : float3::multiply( _modelScales[boneIndex], _segmentScales[boneIndex] );
    }

    void RigPoseBuffer::setModelRotation( uint32 boneIndex, const quaternion& rotation )
    {
        const int32 parentIndex = _parents[boneIndex];
        if ( parentIndex < 0 )
        {
            setLocalRotation( boneIndex, rotation.normalized() );
            return;
        }
        const quaternion parentRotation = getModelRotation( static_cast<uint32>( parentIndex ) );
        setLocalRotation( boneIndex, ( parentRotation.inverse() * rotation ).normalized() );
    }

    void RigPoseBuffer::setModelPosition( uint32 boneIndex, const float3& position )
    {
        const int32 parentIndex = _parents[boneIndex];
        if ( parentIndex < 0 )
        {
            _localTranslations[boneIndex] = position;
            markDirty( boneIndex );
            return;
        }
        const uint32     parent         = static_cast<uint32>( parentIndex );
        const float3     parentPosition = getModelPosition( parent );
        const quaternion parentRotation = getModelRotation( parent );
        const float3     unrotated      = float3::transform( position - parentPosition, parentRotation.inverse() );
        _localTranslations[boneIndex]   = RigPoseBufferInternal::removeParentScale( unrotated, computeSegmentScaled( parent ) );
        markDirty( boneIndex );
    }

    void RigPoseBuffer::rotateModel( uint32 boneIndex, const quaternion& delta )
    {
        setModelRotation( boneIndex, delta * getModelRotation( boneIndex ) );
    }

    void RigPoseBuffer::aimBoneAt( uint32 boneIndex, uint32 childIndex, const float3& newChildPosition )
    {
        const float3 bonePosition = getModelPosition( boneIndex );
        const float3 current      = getModelPosition( childIndex ) - bonePosition;
        const float3 desired      = newChildPosition - bonePosition;
        if ( current.getLengthSquared() <= MathUtil::kEpsilonSquared || desired.getLengthSquared() <= MathUtil::kEpsilonSquared )
            return;
        rotateModel( boneIndex, quaternion::fromToRotation( current, desired ) );
    }
} // namespace sw
