#include "pch.h"

#include "Engine/Animation/Skeletal/Pose.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Skeletal/Skeleton.h"

namespace sw
{
    namespace
    {
        struct PoseInternal
        {
            /** @brief 성분별 나눗셈입니다. 0 에 가까운 분모는 1 로 봅니다(스케일 0 인 레퍼런스는 비율이 없다). */
            static float3 computeScaleRatio( const float3& lhs, const float3& rhs )
            {
                const float32 x = MathUtil::abs( rhs._x ) > MathUtil::kEpsilon ? lhs._x / rhs._x : 1.0f;
                const float32 y = MathUtil::abs( rhs._y ) > MathUtil::kEpsilon ? lhs._y / rhs._y : 1.0f;
                const float32 z = MathUtil::abs( rhs._z ) > MathUtil::kEpsilon ? lhs._z / rhs._z : 1.0f;
                return float3{ x, y, z };
            }

            /** @brief 가산 회전을 가중치만큼 줄입니다. 단위 회전에서 짧은 쪽 nlerp 입니다. */
            static quaternion scaleRotation( const quaternion& delta, float32 weight )
            {
                return ( weight >= 1.0f ) ? delta : quaternion::lerp( quaternion::Identity, delta, weight );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    BoneTransform BoneTransform::makeFromMatrix( const float4x4& matrix )
    {
        BoneTransform transform{};
        (void)matrix.decomposeLossy( transform._scale, transform._rotation, transform._translation );
        return transform;
    }

    BoneTransform BoneTransform::blend( const BoneTransform& from, const BoneTransform& to, float32 weight )
    {
        BoneTransform result{};
        result._translation = float3::lerp( from._translation, to._translation, weight );
        result._rotation    = quaternion::lerp( from._rotation, to._rotation, weight );
        result._scale       = float3::lerp( from._scale, to._scale, weight );
        return result;
    }

    void Pose::setArena( const shared_ptr<AnimationBoneArena>& pArena )
    {
        if ( _block.getArena() != pArena )
            reallocate( pArena, _boneCount );
    }

    void Pose::resize( uint32 boneCount )
    {
        if ( boneCount > _boneCapacity )
            reallocate( _block.getArena(), boneCount );
        for ( uint32 index = _boneCount; index < boneCount; ++index )
        {
            _pTranslation[index] = float3{};
            _pRotation[index]    = quaternion::Identity;
            _pScale[index]       = float3{ 1.0f, 1.0f, 1.0f };
        }
        _boneCount = boneCount;
    }

    void Pose::copyFrom( const Pose& other )
    {
        if ( other._boneCount > _boneCapacity )
            reallocate( _block.getArena(), other._boneCount );
        _boneCount = other._boneCount;
        Memory::copy( _pTranslation, other._pTranslation, _boneCount * sizeof( float3 ) );
        Memory::copy( _pRotation, other._pRotation, _boneCount * sizeof( quaternion ) );
        Memory::copy( _pScale, other._pScale, _boneCount * sizeof( float3 ) );
    }

    void Pose::swap( Pose& other ) noexcept
    {
        _block.swap( other._block );
        std::swap( _pTranslation, other._pTranslation );
        std::swap( _pRotation, other._pRotation );
        std::swap( _pScale, other._pScale );
        std::swap( _boneCount, other._boneCount );
        std::swap( _boneCapacity, other._boneCapacity );
    }

    void Pose::reallocate( const shared_ptr<AnimationBoneArena>& pArena, uint32 capacity )
    {
        static_assert( alignof( quaternion ) <= AnimationBoneArena::kAlignment, "블록 정렬이 quaternion 정렬보다 작습니다" );
        const size_t       rotationOffset = MathUtil::align( capacity * sizeof( float3 ), AnimationBoneArena::kAlignment );
        const size_t       scaleOffset    = rotationOffset + capacity * sizeof( quaternion );
        AnimationBoneBlock block{ pArena, capacity > 0 ? scaleOffset + capacity * sizeof( float3 ) : 0 };
        float3*            pTranslation = reinterpret_cast<float3*>( block.data() );
        quaternion*        pRotation    = capacity > 0 ? reinterpret_cast<quaternion*>( block.data() + rotationOffset ) : nullptr;
        float3*            pScale       = capacity > 0 ? reinterpret_cast<float3*>( block.data() + scaleOffset ) : nullptr;
        Memory::copy( pTranslation, _pTranslation, _boneCount * sizeof( float3 ) );
        Memory::copy( pRotation, _pRotation, _boneCount * sizeof( quaternion ) );
        Memory::copy( pScale, _pScale, _boneCount * sizeof( float3 ) );
        _block.swap( block );
        _pTranslation = pTranslation;
        _pRotation    = pRotation;
        _pScale       = pScale;
        _boneCapacity = capacity;
    }

    void Pose::setToIdentity()
    {
        for ( uint32 index = 0; index < _boneCount; ++index )
        {
            _pTranslation[index] = float3{};
            _pRotation[index]    = quaternion::Identity;
            _pScale[index]       = float3{ 1.0f, 1.0f, 1.0f };
        }
    }

    void Pose::setToReference( const Skeleton& skeleton )
    {
        const uint32 boneCount = skeleton.getBoneCount();
        resize( boneCount );
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            setBoneTransform( boneIndex, skeleton.getBone( boneIndex )._referencePose );
        }
    }

    BoneTransform Pose::getBoneTransform( uint32 boneIndex ) const
    {
        BoneTransform transform{};
        if ( boneIndex >= getBoneCount() )
            return transform;
        transform._translation = _pTranslation[boneIndex];
        transform._rotation    = _pRotation[boneIndex];
        transform._scale       = _pScale[boneIndex];
        return transform;
    }

    void Pose::setBoneTransform( uint32 boneIndex, const BoneTransform& transform )
    {
        if ( boneIndex >= getBoneCount() )
            return;
        _pTranslation[boneIndex] = transform._translation;
        _pRotation[boneIndex]    = transform._rotation;
        _pScale[boneIndex]       = transform._scale;
    }

    void Pose::blend( const Pose& from, const Pose& to, float32 weight, Pose& outPose )
    {
        blendMasked( from, to, weight, nullptr, outPose );
    }

    void Pose::blendMasked( const Pose& base, const Pose& layer, float32 weight, const float32* pBoneWeight, Pose& outPose )
    {
        const uint32 boneCount = MathUtil::min( base.getBoneCount(), layer.getBoneCount() );
        outPose.resize( boneCount );
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const float32 boneWeight         = ( pBoneWeight != nullptr ) ? weight * pBoneWeight[boneIndex] : weight;
            outPose._pTranslation[boneIndex] = float3::lerp( base._pTranslation[boneIndex], layer._pTranslation[boneIndex], boneWeight );
            outPose._pRotation[boneIndex]    = quaternion::lerp( base._pRotation[boneIndex], layer._pRotation[boneIndex], boneWeight );
            outPose._pScale[boneIndex]       = float3::lerp( base._pScale[boneIndex], layer._pScale[boneIndex], boneWeight );
        }
    }

    void Pose::blendWeighted( const Pose* const* ppPose, const float32* pWeight, uint32 poseCount, Pose& outPose )
    {
        uint32  boneCount   = MathUtil::kMaxUInt32;
        float32 totalWeight = 0.0f;
        int32   firstPose   = constant::invalid_index::kInt32;
        for ( uint32 poseIndex = 0; poseIndex < poseCount; ++poseIndex )
        {
            if ( pWeight[poseIndex] <= 0.0f )
                continue;
            boneCount = MathUtil::min( boneCount, ppPose[poseIndex]->getBoneCount() );
            totalWeight += pWeight[poseIndex];
            if ( firstPose < 0 )
                firstPose = static_cast<int32>( poseIndex );
        }
        if ( firstPose < 0 || totalWeight <= 0.0f )
        {
            outPose.resize( 0 );
            return;
        }
        outPose.resize( boneCount );
        const float32 inverseTotal = 1.0f / totalWeight;
        const Pose&   reference    = *ppPose[firstPose];
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            float3           translation{};
            float3           scale{};
            quaternion       rotation{ 0.0f, 0.0f, 0.0f, 0.0f };
            const quaternion hemisphere = reference._pRotation[boneIndex];
            for ( uint32 poseIndex = static_cast<uint32>( firstPose ); poseIndex < poseCount; ++poseIndex )
            {
                const float32 weight = pWeight[poseIndex] * inverseTotal;
                if ( weight <= 0.0f )
                    continue;
                const Pose& pose = *ppPose[poseIndex];
                translation += pose._pTranslation[boneIndex] * weight;
                scale += pose._pScale[boneIndex] * weight;
                // 같은 회전의 두 부호(q 와 -q)가 섞여 상쇄되지 않게 첫 포즈 쪽 반구로 맞춘다.
                const quaternion& sampleRotation = pose._pRotation[boneIndex];
                rotation += ( hemisphere.dot( sampleRotation ) < 0.0f ) ? sampleRotation * -weight : sampleRotation * weight;
            }
            outPose._pTranslation[boneIndex] = translation;
            outPose._pRotation[boneIndex]    = rotation.normalize();
            outPose._pScale[boneIndex]       = scale;
        }
    }

    void Pose::makeAdditive( const Pose& pose, const Pose& referencePose, Pose& outAdditive )
    {
        const uint32 boneCount = MathUtil::min( pose.getBoneCount(), referencePose.getBoneCount() );
        outAdditive.resize( boneCount );
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            outAdditive._pTranslation[boneIndex] = pose._pTranslation[boneIndex] - referencePose._pTranslation[boneIndex];
            outAdditive._pRotation[boneIndex]    = ( referencePose._pRotation[boneIndex].inverse() * pose._pRotation[boneIndex] ).normalize();
            outAdditive._pScale[boneIndex]       = PoseInternal::computeScaleRatio( pose._pScale[boneIndex], referencePose._pScale[boneIndex] );
        }
    }

    void Pose::applyAdditive( const Pose& additive, float32 weight, const float32* pBoneWeight )
    {
        const uint32 boneCount = MathUtil::min( getBoneCount(), additive.getBoneCount() );
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const float32 boneWeight = ( pBoneWeight != nullptr ) ? weight * pBoneWeight[boneIndex] : weight;
            if ( boneWeight <= 0.0f )
                continue;
            _pTranslation[boneIndex] = _pTranslation[boneIndex] + additive._pTranslation[boneIndex] * boneWeight;
            _pRotation[boneIndex]    = ( _pRotation[boneIndex] * PoseInternal::scaleRotation( additive._pRotation[boneIndex], boneWeight ) ).normalize();
            const float3 scaleRatio  = float3::lerp( float3{ 1.0f, 1.0f, 1.0f }, additive._pScale[boneIndex], boneWeight );
            _pScale[boneIndex]       = float3::multiply( _pScale[boneIndex], scaleRatio );
        }
    }
} // namespace sw
