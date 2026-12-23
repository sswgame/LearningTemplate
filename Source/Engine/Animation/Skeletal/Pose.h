/**
 * @file Pose.h
 * @brief 본 로컬 변환(이동, 회전, 스케일)을 SoA 로 보관하는 포즈와, 포즈 섞기, 가산, 마스크, 모델 공간, 스킨 팔레트 계산입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Animation/Skeletal/AnimationBoneArena.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Skeleton;

    /**
     * @struct BoneTransform
     * @brief 본 하나의 로컬 변환(부모 기준)입니다. 행벡터 규약의 S * R * T 순서로 합성합니다(`toMatrix`).
     * @details 스켈레톤 파일(`Skeleton`)이 리플렉션으로 읽고 쓰며, 세 칸 모두 파일에 반드시 적는다(`PROPERTY( Required )`).
     */
    REFLECT()
    struct SW_API BoneTransform
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Translation from the parent bone" )
        float3 _translation{};
        PROPERTY( Required, Tooltip = "Rotation (x, y, z, w)" )
        quaternion _rotation{};
        PROPERTY( Required, Tooltip = "Scale" )
        float3 _scale{ 1.0f, 1.0f, 1.0f };

        /** @brief 행렬로 합성합니다(`float4x4::makeTrs`). */
        float4x4 toMatrix() const { return float4x4::makeTrs( _translation, _rotation, _scale ); }
        /** @brief 행렬을 분해합니다. 스케일이 0 인 축이 있으면 회전은 단위입니다. */
        static BoneTransform makeFromMatrix( const float4x4& matrix );
        /** @brief 두 변환을 섞습니다. 이동과 스케일은 선형이고, 회전은 짧은 쪽 nlerp 입니다. */
        static BoneTransform blend( const BoneTransform& from, const BoneTransform& to, float32 weight );
    };
} // namespace sw

namespace sw
{
    /**
     * @class Pose
     * @brief 본마다 로컬 변환을 이동, 회전, 스케일 배열 셋(SoA)으로 보관합니다. 본 순서는 스켈레톤(또는 클립 트랙) 순서입니다.
     * @details 섞기와 가산은 배열을 차례로 훑는 일이라 SoA 가 캐시에 맞다(언리얼의 `FCompactPose`, ozz 의 `SoaTransform` 에 해당한다).
     *          가산 포즈의 규약은 다음과 같다. 이동은 차이(t - tRef), 회전은 `inverse( rRef ) * r`(로컬 공간에서 먼저 적용), 스케일은 비율(s / sRef)이다.
     *          배열 셋은 블록 하나에 잇달아 놓인다. 블록은 힙이거나 `setArena` 로 건 아레나에서 받는다. 복사 생성은 늘 힙에 뜨고, 대입은
     *          받는 쪽의 저장소(아레나)를 지킨다. 본 수가 용량 안이면 `resize` 는 주소를 바꾸지 않는다.
     */
    class SW_API Pose
    {
    public:
        Pose() = default;
        Pose( const Pose& other ) { copyFrom( other ); }
        Pose( Pose&& other ) noexcept { swap( other ); }
        Pose& operator=( const Pose& other )
        {
            if ( this != &other )
                copyFrom( other );
            return *this;
        }
        /** @brief 같은 아레나(또는 둘 다 힙)면 블록을 넘겨받고, 다르면 내 저장소에 복사합니다. */
        Pose& operator=( Pose&& other ) noexcept
        {
            if ( _block.getArena() == other._block.getArena() )
                swap( other );
            else
                copyFrom( other );
            return *this;
        }
        ~Pose() = default;

        /** @brief 저장소를 @p pArena 로 옮깁니다(nullptr 이면 힙). 값은 남습니다. */
        void setArena( const shared_ptr<AnimationBoneArena>& pArena );

        /** @brief 본 수를 맞춥니다. 늘어난 본은 단위 변환입니다. */
        void resize( uint32 boneCount );
        /** @brief 본 수입니다. */
        uint32 getBoneCount() const { return _boneCount; }
        /** @brief 모든 본을 단위 변환으로 둡니다(가산 포즈의 "변화 없음"). */
        void setToIdentity();
        /** @brief 스켈레톤의 레퍼런스 포즈로 둡니다(본 수도 맞춥니다). */
        void setToReference( const Skeleton& skeleton );

        /** @brief 본 하나의 변환입니다. */
        BoneTransform getBoneTransform( uint32 boneIndex ) const;
        /** @brief 본 하나의 변환을 바꿉니다. 범위 밖이면 무시합니다. */
        void setBoneTransform( uint32 boneIndex, const BoneTransform& transform );

        span<const float3>     getTranslations() const { return span<const float3>( _pTranslation, _boneCount ); }
        span<const quaternion> getRotations() const { return span<const quaternion>( _pRotation, _boneCount ); }
        span<const float3>     getScales() const { return span<const float3>( _pScale, _boneCount ); }
        float3*                getTranslationData() { return _pTranslation; }
        quaternion*            getRotationData() { return _pRotation; }
        float3*                getScaleData() { return _pScale; }

        /** @brief @p from 과 @p to 를 @p weight(0 = from, 1 = to)로 섞어 @p outPose 에 씁니다. 세 포즈의 본 수가 같아야 합니다(@p outPose 는 맞춥니다). */
        static void blend( const Pose& from, const Pose& to, float32 weight, Pose& outPose );
        /**
         * @brief 본마다 가중치를 곱해 섞습니다(본 마스크 레이어). 본 b 의 실제 가중치는 `weight * arrBoneWeight[b]` 입니다.
         * @param pBoneWeight 본 수만큼의 마스크(0..1)입니다. nullptr 이면 모든 본이 1 입니다.
         */
        static void blendMasked( const Pose& base, const Pose& layer, float32 weight, const float32* pBoneWeight, Pose& outPose );
        /**
         * @brief 포즈 여럿을 가중치로 섞습니다(블렌드 스페이스). 이동과 스케일은 가중 평균, 회전은 첫 포즈 쪽 반구로 맞춘 가중 합을 정규화합니다.
         * @details 가중치는 합으로 나눠 쓰므로 합이 1 이 아니어도 된다. 가중치가 0 인 포즈는 건너뛴다. 본 수는 가장 적은 포즈에 맞춘다.
         *          두 포즈일 때는 `blend` 와 같은 결과다(회전 nlerp).
         */
        static void blendWeighted( const Pose* const* ppPose, const float32* pWeight, uint32 poseCount, Pose& outPose );
        /** @brief @p pose 를 @p referencePose 기준의 가산 포즈로 바꿔 @p outAdditive 에 씁니다(클래스 설명의 규약). */
        static void makeAdditive( const Pose& pose, const Pose& referencePose, Pose& outAdditive );
        /** @brief 가산 포즈를 @p weight(본마다 @p pBoneWeight 를 곱함)만큼 적용합니다. */
        void applyAdditive( const Pose& additive, float32 weight, const float32* pBoneWeight );

        /**
         * @brief 로컬 포즈에서 모델 공간 행렬을 구합니다. 부모가 자식보다 앞에 오므로 한 번 훑으면 됩니다.
         * @param listParent 본마다 부모 인덱스입니다(루트는 -1). 길이는 본 수입니다.
         */
        template <typename ModelList>
        void computeModelSpace( const vector<int32>& listParent, ModelList& outListModel ) const
        {
            const uint32 boneCount = MathUtil::min( _boneCount, static_cast<uint32>( listParent.size() ) );
            outListModel.resize( boneCount );
            for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
            {
                const float4x4 local       = float4x4::makeTrs( _pTranslation[boneIndex], _pRotation[boneIndex], _pScale[boneIndex] );
                const int32    parentIndex = listParent[boneIndex];
                // 행벡터 규약: 자식의 로컬이 먼저, 부모의 모델 공간이 나중이다.
                if ( 0 <= parentIndex && static_cast<uint32>( parentIndex ) < boneIndex )
                    outListModel[boneIndex] = local * outListModel[static_cast<uint32>( parentIndex )];
                else
                    outListModel[boneIndex] = local;
            }
        }
        /**
         * @brief 스킨 팔레트를 구합니다. 스킨 팔레트 = 역 바인드 * 모델 공간(행 벡터 규약이므로 정점에 역 바인드가 먼저 적용됩니다)입니다.
         * @param listInverseBind 메시의 역 바인드입니다(`MeshSkinBinding`). 메시가 스켈레톤보다 본을 적게 쓰면 앞쪽 본만 팔레트에 듭니다.
         */
        template <typename ModelList, typename PaletteList>
        static void computeSkinPalette( const vector<float4x4>& listInverseBind, const ModelList& listModel, PaletteList& outListPalette )
        {
            const uint32 boneCount = MathUtil::min( static_cast<uint32>( listInverseBind.size() ), static_cast<uint32>( listModel.size() ) );
            outListPalette.resize( boneCount );
            for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
            {
                outListPalette[boneIndex] = listInverseBind[boneIndex] * listModel[boneIndex];
            }
        }

    private:
        /** @brief 내 저장소에 @p other 의 본 수와 값을 옮겨 적습니다. */
        void copyFrom( const Pose& other );
        /** @brief 저장소와 값을 통째로 맞바꿉니다. */
        void swap( Pose& other ) noexcept;
        /** @brief @p capacity 본을 담는 블록을 @p pArena 에서 새로 잡고 지금 값을 옮깁니다. */
        void reallocate( const shared_ptr<AnimationBoneArena>& pArena, uint32 capacity );

    private:
        AnimationBoneBlock _block{};
        float3*            _pTranslation{ nullptr };
        quaternion*        _pRotation{ nullptr };
        float3*            _pScale{ nullptr };
        uint32             _boneCount{ 0 };
        uint32             _boneCapacity{ 0 };
    };
} // namespace sw
