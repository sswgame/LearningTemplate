/**
 * @file Pose.h
 * @brief 본 로컬 변환(이동, 회전, 스케일)을 SoA 로 보관하는 포즈와, 포즈 섞기, 가산, 마스크, 모델 공간, 스킨 팔레트 계산입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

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
     */
    class SW_API Pose
    {
    public:
        Pose() = default;

        /** @brief 본 수를 맞춥니다. 늘어난 본은 단위 변환입니다. */
        void resize( uint32 boneCount );
        /** @brief 본 수입니다. */
        uint32 getBoneCount() const { return static_cast<uint32>( _listTranslation.size() ); }
        /** @brief 모든 본을 단위 변환으로 둡니다(가산 포즈의 "변화 없음"). */
        void setToIdentity();
        /** @brief 스켈레톤의 레퍼런스 포즈로 둡니다(본 수도 맞춥니다). */
        void setToReference( const Skeleton& skeleton );

        /** @brief 본 하나의 변환입니다. */
        BoneTransform getBoneTransform( uint32 boneIndex ) const;
        /** @brief 본 하나의 변환을 바꿉니다. 범위 밖이면 무시합니다. */
        void setBoneTransform( uint32 boneIndex, const BoneTransform& transform );

        const vector<float3>&     getTranslations() const { return _listTranslation; }
        const vector<quaternion>& getRotations() const { return _listRotation; }
        const vector<float3>&     getScales() const { return _listScale; }
        float3*                   getTranslationData() { return _listTranslation.data(); }
        quaternion*               getRotationData() { return _listRotation.data(); }
        float3*                   getScaleData() { return _listScale.data(); }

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
         *          두 포즈일 때는 `blend` 와 같은 결과다(회전 nlerp). @p outPose 는 입력 포즈와 달라야 한다.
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
        void computeModelSpace( const vector<int32>& listParent, vector<float4x4>& outListModel ) const;
        /**
         * @brief 스킨 팔레트를 구합니다. 스킨 팔레트 = 역 바인드 * 모델 공간(행 벡터 규약이므로 정점에 역 바인드가 먼저 적용됩니다)입니다.
         * @param listInverseBind 메시의 역 바인드입니다(`MeshSkinBinding`). 메시가 스켈레톤보다 본을 적게 쓰면 앞쪽 본만 팔레트에 듭니다.
         */
        static void computeSkinPalette( const vector<float4x4>& listInverseBind, const vector<float4x4>& listModel, vector<float4x4>& outListPalette );

    private:
        vector<float3>     _listTranslation;
        vector<quaternion> _listRotation;
        vector<float3>     _listScale;
    };
} // namespace sw
