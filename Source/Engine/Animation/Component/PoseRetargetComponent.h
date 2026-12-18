/**
 * @file PoseRetargetComponent.h
 * @brief 런타임 리타깃 — 다른 유닛(원본 스켈레톤)의 기본 포즈를 프로필로 이 유닛의 스켈레톤에 옮깁니다(기본 포즈 단계).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/Retarget/PoseRetargeter.h"
#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Asset/AssetRef.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Object/Component/Component.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RetargetProfile;
    class SkeletalMeshComponent;
    class Skeleton;
} // namespace sw

namespace sw
{
    /**
     * @class PoseRetargetComponent
     * @brief 원본 유닛을 의존으로 걸고, 기본 포즈 단계에서 그 유닛의 기본 포즈(그 유닛의 후처리 리그 앞)를 이 유닛 스켈레톤으로 옮깁니다.
     * @details 비율이 다른 스켈레톤(다리 길이 · `BoneProportion` 을 건 레퍼런스)도 골반 높이 비와 다리 IK 목표로 보폭을 맞춥니다(`PoseRetargeter`).
     *          이 유닛의 후처리 리그(`PoseModifierComponent` — 발 디딤 등)는 그 뒤에 돕니다. 같은 클립을 여러 캐릭터가 쓸 때 미리 베이크해 두려면
     *          `PoseRetargeter::bakeClip` 입니다.
     */
    REFLECT( Category = "Animation 3D", DisplayName = "Pose Retarget Component", Tooltip = "Copies another skeletalMesh's pose onto this skeleton through a retarget profile" )
    class SW_API PoseRetargetComponent : public Component
    {
    public:
        REFLECT_BODY();

        PoseRetargetComponent();
        ~PoseRetargetComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onPropertyChanged( hashed_string propertyName ) override;

        /** @brief 프로필 경로(`*.retarget.xml`)를 바꾸고 읽습니다. */
        void setProfilePath( string_view path );
        /** @brief 프로필을 런타임에 정합니다(저장되지 않습니다). nullptr 이면 옮기지 않습니다. */
        void setProfile( shared_ptr<const RetargetProfile> pProfile );
        /** @brief 원본 유닛을 정합니다(의존이 됩니다). nullptr 이면 뗍니다. */
        void setSource( SkeletalMeshComponent* pSource );
        /** @brief 대상 레퍼런스 덮어쓰기(본 비율을 건 포즈)입니다. 본 수가 이 유닛 스켈레톤과 같아야 쓰입니다. */
        void setTargetReferencePose( const Pose& referencePose );
        /** @brief 지금 묶인 리타기터입니다(테스트 · 진단). */
        const PoseRetargeter& getRetargeter() const { return _retargeter; }
        /** @brief 이번 기본 포즈 단계가 원본을 옮겨 쓸지 반환합니다(프로필이 준비되고 원본을 찾을 수 있다). 포즈 접근 선언과 `populateBasePose` 가 같은 판정을 쓴다. 감시 값도 읽는다. */
        FUNCTION( Watch = "PoseRetarget.Retargeting", Tooltip = "1 while the first pose retarget component copies its source's pose through its profile" )
        bool isRetargeting() const;

        // 유닛 단계 작업의 훅(`AnimationPhaseTaskTable`, `linkToUnit` 이 표를 짓는다). 단계 훅은 테스트가 직접 부르므로 공개한다.
        void runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context );
        /** @brief 워커 단계가 남긴 묶기 실패를 게임 스레드에서 프로필 꺼짐으로 옮깁니다. */
        void finishAnimationFrame( SkeletalMeshComponent& skeletalMesh );

    private:
        bool isAnimationActive() const;
        /** @brief 원본을 옮겨 쓸 때(프로필이 준비되고 원본이 있다)만 포즈를 쓴다. 원본이 없거나 프로필이 없으면 이 유닛은 읽기만 하는 작업만 남는다. */
        AnimationPoseAccess getPoseAccess() const;
        void                onAnimationMeshDetached( SkeletalMeshComponent& skeletalMesh );
        /** @brief 같은 오브젝트의 유닛에 붙고, 원본 의존을 맞춥니다. */
        void linkToUnit();
        /** @brief 원본 유닛입니다(없으면 nullptr). */
        SkeletalMeshComponent* findSource() const;
        /** @brief 기본 포즈 단계입니다(워커). */
        void populateBasePose( SkeletalMeshComponent& skeletalMesh );

    private:
        PROPERTY( Category = "Retarget", DisplayName = "Profile", Tooltip = "Retarget profile (*.retarget.xml)" )
        AssetRef<RetargetProfile> _profilePath;

        Subscription                    _phaseTaskRegistration; ///< 유닛 단계 작업 등록 구독(놓으면 유닛에서 빠진다)
        SharedAssetRef<RetargetProfile> _pProfile;              ///< 쥔 프로필(경로로 받았으면 공유 캐시의 한 벌)
        PROPERTY( Transient )
        PoseRetargeter _retargeter;
        PROPERTY( Transient )
        Pose _targetReference;
        PROPERTY( Transient )
        TComponentHandle<SkeletalMeshComponent> _source;
        SkeletalMeshComponent*                  _pSkeletalMesh;
        IdentityToken                           _boundSourceSkeletonID; ///< 리타기터를 묶은 원본 스켈레톤의 내용 토큰(`Skeleton::getContentID`)
        IdentityToken                           _boundTargetSkeletonID; ///< 리타기터를 묶은 대상 스켈레톤의 내용 토큰
        PROPERTY( Transient )
        uint8 _bBindFailed; ///< 워커가 쓰고 게임 스레드 마무리가 읽는다. 게임 스레드가 읽는 비트 칸과 같은 바이트에 두면 경쟁이라 따로 둔다
        PROPERTY( Category = "Retarget", DisplayName = "Source From Parent", Tooltip = "Use the parent object's skeletal mesh as the source" )
        uint8 _bSourceFromParent : 1;
        PROPERTY( Transient )
        uint8 _bProfileReady : 1;
        PROPERTY( Transient )
        uint8                  _bReferenceOverride : 1;
        [[maybe_unused]] uint8 _reserved           : 5;
    };
} // namespace sw
