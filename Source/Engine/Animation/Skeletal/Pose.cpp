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

    void Pose::resize( uint32 boneCount )
    {
        _listTranslation.resize( boneCount, float3{} );
        _listRotation.resize( boneCount, quaternion::Identity );
        _listScale.resize( boneCount, float3{ 1.0f, 1.0f, 1.0f } );
        if ( _listSegmentScale.empty() == false )
            _listSegmentScale.resize( boneCount, float3{ 1.0f, 1.0f, 1.0f } );
    }

    void Pose::setSegmentScale( uint32 boneIndex, const float3& scale )
    {
        if ( boneIndex >= getBoneCount() )
            return;
        if ( _listSegmentScale.empty() )
            _listSegmentScale.resize( getBoneCount(), float3{ 1.0f, 1.0f, 1.0f } );
        _listSegmentScale[boneIndex] = scale;
    }

    void Pose::setSegmentScales( const vector<float3>& listScale )
    {
        _listSegmentScale = listScale;
        resize( getBoneCount() );
    }

    // 본 루프는 `data()` 를 한 번 받아 포인터로 돈다. 검사 빌드의 `vector::operator[]` · `size()` 는 접근마다 경합 감지기의
    // 원자 연산 둘이라, 워커들이 함께 읽는 스켈레톤 · 메시 배열에서는 캐시 줄 하나를 두고 다툰다.
    void Pose::setToIdentity()
    {
        const uint32      boneCount    = getBoneCount();
        float3* const     pTranslation = _listTranslation.data();
        quaternion* const pRotation    = _listRotation.data();
        float3* const     pScale       = _listScale.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            pTranslation[boneIndex] = float3{};
            pRotation[boneIndex]    = quaternion::Identity;
            pScale[boneIndex]       = float3{ 1.0f, 1.0f, 1.0f };
        }
        _listSegmentScale.clear();
    }

    void Pose::setToReference( const Skeleton& skeleton )
    {
        const uint32 boneCount = skeleton.getBoneCount();
        _listSegmentScale.clear();
        resize( boneCount );
        if ( boneCount == 0 )
            return;
        const SkeletonBone* const pBone        = &skeleton.getBone( 0 );
        float3* const             pTranslation = _listTranslation.data();
        quaternion* const         pRotation    = _listRotation.data();
        float3* const             pScale       = _listScale.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const BoneTransform& reference = pBone[boneIndex]._referencePose;
            pTranslation[boneIndex]        = reference._translation;
            pRotation[boneIndex]           = reference._rotation;
            pScale[boneIndex]              = reference._scale;
        }
    }

    BoneTransform Pose::getBoneTransform( uint32 boneIndex ) const
    {
        BoneTransform transform{};
        if ( boneIndex >= getBoneCount() )
            return transform;
        transform._translation = _listTranslation[boneIndex];
        transform._rotation    = _listRotation[boneIndex];
        transform._scale       = _listScale[boneIndex];
        return transform;
    }

    void Pose::setBoneTransform( uint32 boneIndex, const BoneTransform& transform )
    {
        if ( boneIndex >= getBoneCount() )
            return;
        _listTranslation[boneIndex] = transform._translation;
        _listRotation[boneIndex]    = transform._rotation;
        _listScale[boneIndex]       = transform._scale;
    }

    void Pose::blend( const Pose& from, const Pose& to, float32 weight, Pose& outPose )
    {
        blendMasked( from, to, weight, nullptr, outPose );
    }

    void Pose::blendMasked( const Pose& base, const Pose& layer, float32 weight, const float32* pBoneWeight, Pose& outPose )
    {
        const uint32 boneCount = MathUtil::min( base.getBoneCount(), layer.getBoneCount() );
        outPose.resize( boneCount );
        // resize 뒤에 받는다(outPose 가 base · layer 와 같을 수 있다).
        const float3* const     pBaseTranslation  = base._listTranslation.data();
        const quaternion* const pBaseRotation     = base._listRotation.data();
        const float3* const     pBaseScale        = base._listScale.data();
        const float3* const     pLayerTranslation = layer._listTranslation.data();
        const quaternion* const pLayerRotation    = layer._listRotation.data();
        const float3* const     pLayerScale       = layer._listScale.data();
        float3* const           pOutTranslation   = outPose._listTranslation.data();
        quaternion* const       pOutRotation      = outPose._listRotation.data();
        float3* const           pOutScale         = outPose._listScale.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const float32 boneWeight   = ( pBoneWeight != nullptr ) ? weight * pBoneWeight[boneIndex] : weight;
            pOutTranslation[boneIndex] = float3::lerp( pBaseTranslation[boneIndex], pLayerTranslation[boneIndex], boneWeight );
            pOutRotation[boneIndex]    = quaternion::lerp( pBaseRotation[boneIndex], pLayerRotation[boneIndex], boneWeight );
            pOutScale[boneIndex]       = float3::lerp( pBaseScale[boneIndex], pLayerScale[boneIndex], boneWeight );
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
        const float32           inverseTotal    = 1.0f / totalWeight;
        const quaternion* const pHemisphere     = ppPose[firstPose]->_listRotation.data();
        float3* const           pOutTranslation = outPose._listTranslation.data();
        quaternion* const       pOutRotation    = outPose._listRotation.data();
        float3* const           pOutScale       = outPose._listScale.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            pOutTranslation[boneIndex] = float3{};
            pOutRotation[boneIndex]    = quaternion{ 0.0f, 0.0f, 0.0f, 0.0f };
            pOutScale[boneIndex]       = float3{};
        }
        // 포즈를 바깥 루프로 돈다(포즈마다 배열 포인터를 한 번 받는다). 본마다 더하는 차례는 포즈 차례 그대로다.
        for ( uint32 poseIndex = static_cast<uint32>( firstPose ); poseIndex < poseCount; ++poseIndex )
        {
            const float32 weight = pWeight[poseIndex] * inverseTotal;
            if ( weight <= 0.0f )
                continue;
            const Pose& pose = *ppPose[poseIndex];
            SW_ASSERT( &pose != &outPose ); // 출력에 바로 더하므로 입력과 겹칠 수 없다
            const float3* const     pTranslation = pose._listTranslation.data();
            const quaternion* const pRotation    = pose._listRotation.data();
            const float3* const     pScale       = pose._listScale.data();
            for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
            {
                pOutTranslation[boneIndex] += pTranslation[boneIndex] * weight;
                pOutScale[boneIndex] += pScale[boneIndex] * weight;
                // 같은 회전의 두 부호(q 와 -q)가 섞여 상쇄되지 않게 첫 포즈 쪽 반구로 맞춘다.
                const quaternion& sampleRotation = pRotation[boneIndex];
                pOutRotation[boneIndex] += ( pHemisphere[boneIndex].dot( sampleRotation ) < 0.0f ) ? sampleRotation * -weight : sampleRotation * weight;
            }
        }
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            pOutRotation[boneIndex] = pOutRotation[boneIndex].normalized();
        }
    }

    void Pose::makeAdditive( const Pose& pose, const Pose& referencePose, Pose& outAdditive )
    {
        const uint32 boneCount = MathUtil::min( pose.getBoneCount(), referencePose.getBoneCount() );
        outAdditive.resize( boneCount );
        const float3* const     pTranslation          = pose._listTranslation.data();
        const quaternion* const pRotation             = pose._listRotation.data();
        const float3* const     pScale                = pose._listScale.data();
        const float3* const     pReferenceTranslation = referencePose._listTranslation.data();
        const quaternion* const pReferenceRotation    = referencePose._listRotation.data();
        const float3* const     pReferenceScale       = referencePose._listScale.data();
        float3* const           pOutTranslation       = outAdditive._listTranslation.data();
        quaternion* const       pOutRotation          = outAdditive._listRotation.data();
        float3* const           pOutScale             = outAdditive._listScale.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            pOutTranslation[boneIndex] = pTranslation[boneIndex] - pReferenceTranslation[boneIndex];
            pOutRotation[boneIndex]    = ( pReferenceRotation[boneIndex].inverse() * pRotation[boneIndex] ).normalized();
            pOutScale[boneIndex]       = PoseInternal::computeScaleRatio( pScale[boneIndex], pReferenceScale[boneIndex] );
        }
    }

    void Pose::applyAdditive( const Pose& additive, float32 weight, const float32* pBoneWeight )
    {
        const uint32            boneCount            = MathUtil::min( getBoneCount(), additive.getBoneCount() );
        const float3* const     pAdditiveTranslation = additive._listTranslation.data();
        const quaternion* const pAdditiveRotation    = additive._listRotation.data();
        const float3* const     pAdditiveScale       = additive._listScale.data();
        float3* const           pTranslation         = _listTranslation.data();
        quaternion* const       pRotation            = _listRotation.data();
        float3* const           pScale               = _listScale.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const float32 boneWeight = ( pBoneWeight != nullptr ) ? weight * pBoneWeight[boneIndex] : weight;
            if ( boneWeight <= 0.0f )
                continue;
            pTranslation[boneIndex] = pTranslation[boneIndex] + pAdditiveTranslation[boneIndex] * boneWeight;
            pRotation[boneIndex]    = ( pRotation[boneIndex] * PoseInternal::scaleRotation( pAdditiveRotation[boneIndex], boneWeight ) ).normalized();
            const float3 scaleRatio = float3::lerp( float3{ 1.0f, 1.0f, 1.0f }, pAdditiveScale[boneIndex], boneWeight );
            pScale[boneIndex]       = float3::multiply( pScale[boneIndex], scaleRatio );
        }
    }

    void Pose::computeModelSpace( const vector<int32>& listParent, vector<float4x4>& outListModel ) const
    {
        const uint32 boneCount = MathUtil::min( getBoneCount(), static_cast<uint32>( listParent.size() ) );
        outListModel.resize( boneCount );
        const int32* const      pParent      = listParent.data();
        const float3* const     pTranslation = _listTranslation.data();
        const quaternion* const pRotation    = _listRotation.data();
        const float3* const     pScale       = _listScale.data();
        const float3* const     pSegment     = _listSegmentScale.empty() ? nullptr : _listSegmentScale.data();
        float4x4* const         pModel       = outListModel.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const int32    parentIndex = pParent[boneIndex];
            const bool     bHasParent  = 0 <= parentIndex && static_cast<uint32>( parentIndex ) < boneIndex;
            const float3   translation = ( pSegment != nullptr && bHasParent ) ? float3::multiply( pTranslation[boneIndex], pSegment[parentIndex] ) : pTranslation[boneIndex];
            const float4x4 local       = float4x4::makeTrs( translation, pRotation[boneIndex], pScale[boneIndex] );
            // 행벡터 규약: 자식의 로컬이 먼저, 부모의 모델 공간이 나중이다.
            if ( bHasParent )
                pModel[boneIndex] = local * pModel[static_cast<uint32>( parentIndex )];
            else
                pModel[boneIndex] = local;
        }
        if ( pSegment == nullptr )
            return;
        // 마디 비율은 자손까지 다 지은 뒤 본 자기 모델 행렬에만 건다 — 자손은 물려받지 않는다.
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            pModel[boneIndex] = float4x4::makeScale( pSegment[boneIndex] ) * pModel[boneIndex];
        }
    }

    float32 Pose::computeShapeLengthRatio( const float3& rootPosition, const float3& midPosition, const float3& endPosition, const float3& midTranslation, const float3& endTranslation )
    {
        constexpr float32 kRatioStep = 1.0e-4f;
        const float32     length     = ( midPosition - rootPosition ).getLength() + ( endPosition - midPosition ).getLength();
        const float32     restLength = midTranslation.getLength() + endTranslation.getLength();
        const float32     rawRatio   = restLength > MathUtil::kEpsilon ? length / restLength : 1.0f;
        return MathUtil::snapToStep( rawRatio, kRatioStep );
    }

    optional<float32> Pose::findLimbLengthRatio( const vector<int32>& listParent, const vector<float4x4>& listModel, uint32 endBone ) const
    {
        const bool bOutsideTables = endBone >= listModel.size() || endBone >= listParent.size();
        if ( bOutsideTables || endBone >= getBoneCount() )
            return nullopt;
        const int32 mid = listParent[endBone];
        if ( mid < 0 )
            return nullopt;
        const int32 root = listParent[static_cast<uint32>( mid )];
        if ( root < 0 )
            return nullopt;
        return computeShapeLengthRatio( listModel[static_cast<uint32>( root )].getTranslation(), listModel[static_cast<uint32>( mid )].getTranslation(), listModel[endBone].getTranslation(),
                                        _listTranslation[static_cast<uint32>( mid )], _listTranslation[endBone] );
    }

    float3 Pose::removeScale( const float3& value, const float3& scale )
    {
        const float32 x = MathUtil::abs( scale._x ) > MathUtil::kEpsilon ? value._x / scale._x : value._x;
        const float32 y = MathUtil::abs( scale._y ) > MathUtil::kEpsilon ? value._y / scale._y : value._y;
        const float32 z = MathUtil::abs( scale._z ) > MathUtil::kEpsilon ? value._z / scale._z : value._z;
        return float3{ x, y, z };
    }

    float4x4 Pose::computeChildFrame( uint32 boneIndex, const vector<float4x4>& listModel ) const
    {
        if ( _listSegmentScale.empty() )
            return listModel[boneIndex];
        return float4x4::makeScale( removeScale( float3{ 1.0f, 1.0f, 1.0f }, _listSegmentScale[boneIndex] ) ) * listModel[boneIndex];
    }

    BoneTransform Pose::computeLocalTransform( uint32 boneIndex, const vector<int32>& listParent, const vector<float4x4>& listModel ) const
    {
        const int32    parentIndex = listParent[boneIndex];
        const float4x4 local       = parentIndex < 0 ? listModel[boneIndex] : listModel[boneIndex] * computeChildFrame( static_cast<uint32>( parentIndex ), listModel ).inverse();
        if ( _listSegmentScale.empty() )
            return BoneTransform::makeFromMatrix( local );
        const float3   one{ 1.0f, 1.0f, 1.0f };
        const float3   parentScale = parentIndex < 0 ? one : _listSegmentScale[static_cast<uint32>( parentIndex )];
        const float4x4 stripped    = float4x4::makeScale( removeScale( one, _listSegmentScale[boneIndex] ) ) * local;
        BoneTransform  transform   = BoneTransform::makeFromMatrix( stripped );
        transform._translation     = removeScale( transform._translation, parentScale );
        return transform;
    }

    void Pose::computeSkinPalette( const vector<float4x4>& listInverseBind, const vector<float4x4>& listModel, vector<float4x4>& outListPalette )
    {
        const uint32 boneCount = MathUtil::min( static_cast<uint32>( listInverseBind.size() ), static_cast<uint32>( listModel.size() ) );
        outListPalette.resize( boneCount );
        const float4x4* const pInverseBind = listInverseBind.data();
        const float4x4* const pModel       = listModel.data();
        float4x4* const       pPalette     = outListPalette.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            pPalette[boneIndex] = pInverseBind[boneIndex] * pModel[boneIndex];
        }
    }
} // namespace sw
