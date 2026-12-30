/**
 * @file SkeletalMeshComponent.h
 * @brief 애니메이션 유닛입니다. 스켈레톤, 포즈 버퍼, 스킨 팔레트, 스킨드 메시를 가지며, 평가는 자기 onTick 이 아니라 `AnimationSubsystem` 이 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/Scene/AnimationCrowd.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Scene/AnimationPhaseTask.h"
#include "Engine/Animation/Scene/AnimationSkinAllocation.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/SkeletonMirrorTable.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AnimationSubsystem;
    class Mesh;
    class SkeletalMeshComponent;
    class Skeleton;
    class SkeletonBoneLOD;
    class SkeletonBoneLODMaskCache;
    struct SkeletonBoneLODMaskSet;

    /**
     * @class BoneLODMasks
     * @brief 유닛 하나의 본 LOD 입니다 — 본 LOD 표, 사용처가 알린 핵심 본, 둘로 지은 단계별 마스크. 언리얼 `USkinnedMeshComponent` 의 필수 본 목록 자리입니다.
     * @details 마스크는 표 · 스켈레톤 · 스킨 원본 메시 · 핵심 본이 바뀐 때만 `refresh` 가 다시 짓는다. 유닛은 모른다 — 짓는 재료와 지금 단계는 부르는 쪽이 넘긴다.
     *          마스크 찾기가 본 샘플마다 불려 포인터 없이 유닛 안에 값으로 둔다. 핵심 본 구독이 이 객체를 가리키므로 옮기지 않는다.
     */
    REFLECT( DevReflect )
    class SW_API BoneLODMasks
    {
    public:
        REFLECT_BODY( DevReflect );

        BoneLODMasks();

        /** @brief 본 LOD 표입니다(없으면 nullptr). */
        const SkeletonBoneLOD* findTable() const { return _table.get(); }
        /** @brief 본 LOD 표를 바꿉니다(nullptr 이면 표 없음). 마스크는 다음 `refresh` 가 짓습니다. */
        void setTable( shared_ptr<const SkeletonBoneLOD> table );
        /** @brief 스켈레톤이 바뀌었습니다. 내용 토큰이 같아도 다음 `refresh` 가 다시 짓습니다. */
        void invalidateSkeleton() { _skeletonID.reset(); }
        /**
         * @brief 재료가 바뀌었으면 단계별 마스크를 다시 짓습니다(워커 — 자기 칸과 잠그는 캐시만 쓴다).
         * @param bDataSkeleton 거짓(암묵 스켈레톤 — 본이 하나라 뺄 것이 없다)이면 마스크를 비웁니다.
         * @param pMesh 스킨 원본 메시입니다(없으면 nullptr).
         * @param pCache 재료가 같은 유닛과 마스크를 나누는 캐시입니다. nullptr(매니저에 붙기 전)이면 혼자 짓습니다.
         */
        void refresh( const Skeleton& skeleton, bool bDataSkeleton, const Mesh* pMesh, SkeletonBoneLODMaskCache* pCache, string_view sourceLabel );
        /** @brief 핵심 본을 알리고 구독을 돌려줍니다(`SkeletalMeshComponent::requireBones`). */
        [[nodiscard]] Subscription requireBones( vector<hashed_string> listBone );

        /** @brief 마스크 단계 수입니다(0 이면 본 LOD 없음). */
        uint32 getMaskCount() const;
        /**
         * @brief 단계 @p level 의 본 마스크(본 수 @p boneCount 크기)입니다. 모든 본을 평가하면 nullptr 입니다.
         * @param bHasDependents 이 포즈를 읽는 유닛이 있으면 true 입니다. 자동 마스크는 이 메시만 보고 지어 그때는 쓰지 않습니다.
         */
        const uint8* findMask( uint32 level, uint32 boneCount, bool bHasDependents ) const;
        /** @brief 같은 인자의 `findMask` 가 남기는 본 수입니다(마스크가 없으면 @p boneCount). */
        uint32 getEvaluatedBoneCount( uint32 level, uint32 boneCount, bool bHasDependents ) const;

    private:
        /** @brief 사용처 하나가 알린 핵심 본입니다. */
        struct Requirement
        {
            uint64                _id{ 0 };
            vector<hashed_string> _listBone{};
        };

        /** @brief 핵심 본 구독 @p id 가 풀렸습니다. */
        void releaseRequirement( uint64 id );

    private:
        SharedAssetRef<SkeletonBoneLOD> _table;
        PROPERTY( NoSave )
        shared_ptr<const SkeletonBoneLODMaskSet> _maskSet;         ///< 마스크 한 벌(재료가 같은 유닛이 함께 쓴다)
        IdentityToken                            _tableRevision;   ///< 마스크를 만든 표의 내용 토큰이다
        IdentityToken                            _skeletonID;      ///< 마스크를 만든 스켈레톤의 내용 토큰이다(비면 다시 만든다)
        IdentityToken                            _meshContentID;   ///< 마스크를 만든 스킨 원본 메시의 내용 토큰이다
        vector<Requirement>                      _listRequirement; ///< 사용처가 알린 핵심 본(구독 순서)
        vector<hashed_string>                    _listUserBone;    ///< 마스크를 만든 사용처 본(구독 순서로 이은 것) — 구독이 바뀌어도 이 목록이 같으면 다시 짓지 않는다
        Subscription::Target<uint64>             _requirementSubscriptionTarget;
        IDAllocator<uint64>                      _requirementIDAllocator;
        uint8                                    _bRequirementDirty : 1; ///< 핵심 본 구독이나 표가 바뀌었다 — 다음 `refresh` 가 본을 다시 모아 견준다
        [[maybe_unused]] uint8                   _reserved          : 7;
    };

    /**
     * @class SkeletalMeshComponent
     * @brief 장비 부품 하나가 유닛 하나입니다(캐릭터 몸, 투구, 무기). 스켈레톤이 없는 부품은 본 하나짜리 암묵 스켈레톤을 받습니다.
     * @details - 포즈: 로컬 포즈(SoA) → 모델 공간 → 스킨 팔레트 순서입니다. 기본 포즈 단계에서 레퍼런스 포즈로 시작하고, 등록된 작업(애니메이터)이 덮어씁니다.
     *          - 리더 포즈(Leader Pose): 리더를 정하면 기본 포즈 단계에서 리더의 로컬 포즈를 본 이름 기준으로 옮깁니다(모듈식 파츠가 몸을 따릅니다).
     *            리더는 의존이 되어 먼저 평가됩니다. `_bFollowParentPose` 가 true 이면 부모 오브젝트의 유닛이 리더입니다.
     *          - 메시: `_meshID` 의 `.mesh` 가 스킨을 가지면 컴포넌트마다 메시 객체를 따로 둡니다. GPU 스키닝 결과(모프 풀 구간)가 메시마다
     *            하나라서, 포즈가 다른 캐릭터가 같은 메시 객체를 나누면 한 포즈로 그려집니다. 정점 데이터는 그 복사본입니다.
     *          - LOD: `AnimationSubsystem` 이 프레임마다 뷰(카메라 절두체)로 판정해 넣습니다(`applyAnimationLOD`). 화면 밖이거나 숨겼으면(`setVisible( false )`) 포즈를 건너뛰고
     *            (`_visibilityBasedTickOption` 이 `AlwaysTickPoseAndRefreshBones` 가 아닐 때. 숨긴 리더가 보이는 따르는 유닛을 몰면 리더에 고른다), 화면 크기 단계와 예산이 정한 주기마다 포즈를 만듭니다(시간과 알림은 매 프레임 처리합니다). 건너뛴 프레임은
     *            직전 두 포즈 사이를 보간합니다(한 주기만큼 늦으며, 언리얼의 URO 보간과 같습니다). 본 LOD(`<스켈레톤>.bonelod.xml`)는 작은 화면에서 끝 본을
     *            평가하지 않습니다. `_updateRateDivisor`(PROPERTY)는 하한이고 LOD 가 더 늘릴 수 있습니다. 같은 주기의 유닛은 위상(핸들 해시)이 달라 같은
     *            프레임에 몰리지 않습니다. 쉬는 유닛(재생 없음, 포즈 깨끗함)은 비용이 없습니다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Skeletal Mesh Component", Tooltip = "Skinned mesh driven by a skeleton pose (animation skeletalMesh)", Meta = "Icon=Skeleton" )
    class SW_API SkeletalMeshComponent : public MeshComponent
    {
    public:
        REFLECT_BODY();

        explicit SkeletalMeshComponent( GameObject& owner );
        ~SkeletalMeshComponent() override;

        void onBeginPlay() override;
        void onPropertyChanged( PropertyName propertyName ) override;
        /** @brief 메시와 머티리얼을 해석하고, 스킨드 메시이면 컴포넌트 전용 메시를 만들고, 스켈레톤을 읽습니다. */
        void resolveRenderAssets() override;

        /** @brief 스켈레톤 에셋 경로를 바꾸고 읽습니다. 빈 경로이면 본 하나짜리 암묵 스켈레톤입니다. */
        void          setSkeletonPath( string_view path );
        const string& getSkeletonPath() const { return _skeletonPath.path(); }
        /** @brief 스켈레톤을 런타임에 정합니다. 저장되지 않으며 테스트, 절차 생성, 파괴 조각에 씁니다. 경로가 빈 동안 렌더 에셋을 다시 해석해도 유지됩니다. */
        void setSkeleton( shared_ptr<const Skeleton> skeleton );
        /** @brief 스켈레톤을 반환합니다. 항상 있습니다(없으면 암묵 스켈레톤). */
        const Skeleton& getSkeleton() const;
        /** @brief 데이터 스켈레톤(경로 또는 런타임 지정)을 받았는지입니다. 아니면 본 하나짜리 암묵 스켈레톤이다(외형을 아직 입지 않았거나 전용 서버). */
        bool hasDataSkeleton() const;
        /**
         * @brief 스킨 원본을 런타임에 지은 메시(외형 조립이 체형 · 피팅을 베이크한 사본)로 바꿉니다. 저장하는 메시 id 는 그대로이고, id 가 바뀌면 그 id 의 메시로 돌아갑니다.
         * @details 메시를 바꾸는 길은 모두 `onMeshAssigned` 에서 원본을 다시 정한다. 이미 그리는 메시를 같은 내용 토큰으로 다시 넘기면 아무것도 하지 않는다.
         *          그 밖에는 원본을 먼저 비워 같은 내용 토큰의 다른 메시도 새 원본으로 삼고, 군중에서 나와 포즈를 다시 만들게 한다(다음 평가가 다시 묶는다).
         *          원본 메시로 돌아갈 때도 같은 함수에 그 메시를 넘긴다.
         */
        void setSkinSourceMesh( shared_ptr<Mesh> source );
        /** @brief 스킨 원본 메시입니다(없으면 nullptr). 잔상(`PoseAfterimageComponent`)이 같은 원본 · 고정 포즈로 사본을 그린다. */
        const shared_ptr<Mesh>& findSkinSourceMesh() const { return _skinSourceMesh; }
        /** @brief 스켈레톤의 공유 포인터입니다(잔상 사본이 같은 스켈레톤을 쥔다). 데이터 스켈레톤이 없으면 암묵 스켈레톤이다. */
        const SharedAssetRef<Skeleton>& getSharedSkeleton() const { return _skeleton; }

        /**
         * @brief 로컬 포즈입니다. 기본 포즈 단계의 작업이 여기에 씁니다. 군중 묶음과 나누는 중이면 묶음의 포즈이며, 그때는 포즈 단계가 돌지 않아 아무도 쓰지 않습니다.
         *        단계 작업은 쓰는 단계마다 다시 부르고 참조를 단계 넘어 들고 있지 않는다. 쓰기용 접근이 표시를 남겨 `PostProcess` 가 모델 공간을 다시 구한다.
         */
        Pose& getLocalPose()
        {
            _bModelSpaceStale = SW_TRUE;
            return _pCrowdBucket != nullptr ? const_cast<Pose&>( _pCrowdBucket->getLocalPose() ) : _localPose;
        }
        const Pose& getLocalPose() const { return _pCrowdBucket != nullptr ? _pCrowdBucket->getLocalPose() : _localPose; }
        /** @brief 모델 공간 본 행렬입니다(단계가 끝날 때마다 다시 구합니다). 묶음과 나누는 중이면 묶음의 것입니다. */
        const vector<float4x4>& getModelSpaceTransforms() const { return _pCrowdBucket != nullptr ? _pCrowdBucket->getModelSpaceTransforms() : _listModelSpace; }
        /**
         * @brief 모델 공간 본 행렬(`getModelSpaceTransforms`)을 다시 구할 때마다 달라지는 번호입니다. 묶음과 나누는 중이면 묶음이 포즈를 만든 횟수를 아래 절반에 싣습니다.
         * @details 본에서 파생 값을 두는 쪽(외형의 소켓 부품 자리)이 지난번에 본 번호와 같으면 다시 구하지 않는다 — 갱신 주기가 아닌 프레임 · 화면 밖 · 쉬는 묶음의 유닛은 본이 그대로다.
         *          묶음에 들고 날 때도 올라 자기 번호와 묶음 번호가 우연히 같아 보이지 않는다.
         */
        uint64 getModelSpaceRevision() const { return ( static_cast<uint64>( _modelSpaceRevision ) << 32 ) | ( _pCrowdBucket != nullptr ? _pCrowdBucket->getPoseRevision() : 0u ); }
        /** @brief 스킨 팔레트(메시의 역 바인드 × 모델 공간)입니다. 렌더러가 스냅샷으로 옮깁니다. 묶음과 나누는 중이면 묶음의 것입니다. */
        const vector<float4x4>& getSkinPalette() const { return _pCrowdBucket != nullptr ? _pCrowdBucket->getSkinPalette() : _listSkinPalette; }
        /** @brief 스키닝 방식(PROPERTY)입니다. 군중 묶음도 같은 방식의 유닛끼리만 나눈다(묶음 열쇠의 일부 — `AnimationCrowdBucketKey`). */
        SkinningMethod getSkinningMethod() const { return _skinningMethod; }
        /** @brief 이름이 일치하는 본의 모델 공간 행렬을 반환합니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetBoneModelTransform( const hashed_string& boneName, float4x4& outTransform ) const;
        /** @brief 스켈레톤이 정한 소켓(변형이 더한 자리)의 모델 공간 행렬을 반환합니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetSkeletonSocketTransform( const hashed_string& socketName, float4x4& outTransform ) const;
        /** @brief 포즈를 다시 만들게 합니다(쉬던 유닛도 다음 프레임에 한 번 처리합니다). */
        void markPoseDirty() { _bPoseDirty = SW_TRUE; }
        /**
         * @brief 기록된 포즈를 그대로 적용합니다(되감기 중 평가가 멈춘 동안, 게임 스레드). 모델 공간과 팔레트까지 다시 구합니다.
         * @return 군중 묶음과 나누는 유닛(포즈가 묶음의 것)이거나 본 수가 다르면 false 입니다.
         */
        [[nodiscard]] bool applyRewindPose( const Pose& pose );
        /** @brief 등록된 작업들의 진단 상태(그래프 상태, 알림, 커브, 루트 모션)를 모읍니다(게임 스레드, 평가 뒤). */
        void collectDebugState( AnimationDebugState& inoutState ) const;
        /**
         * @brief 애니메이션 평가 밖에서 로컬 포즈를 고친 쪽이 모델 공간과 스킨 팔레트를 바로 다시 구합니다(게임 스레드, 그 프레임의 평가 뒤).
         * @details 물리가 구동하는 유닛(파괴 조각 등 물리 단계가 평가보다 늦은 경우)이 쓴다. 포즈를 깨끗하게 두므로 할 일이 없는 유닛은 다음 평가에서 쉬고
         *          레퍼런스 포즈로 덮이지 않는다. 렌더 스냅샷은 틱 뒤에 팔레트를 옮기므로 같은 프레임에 그려진다.
         */
        void applyExternalPose();

        /** @brief 리더를 정합니다(nullptr 이면 해제합니다). 리더는 의존이 됩니다. */
        void setLeaderPose( SkeletalMeshComponent* pLeader );

        /** @brief 이 유닛이 @p pUpstream 다음에 평가되게 합니다(교차 유닛 참조, 부착). 고리가 생기면 평가가 오류를 알립니다. */
        void addAnimationDependency( SkeletalMeshComponent* pUpstream );
        /** @brief 의존을 해제합니다. */
        void removeAnimationDependency( SkeletalMeshComponent* pUpstream );
        /** @brief 의존 목록(핸들)입니다. 리더를 포함합니다. */
        const vector<TComponentHandle<SkeletalMeshComponent>>& getAnimationDependencies() const { return _listDependency; }

        /**
         * @brief 단계에 끼어드는 작업(주인 @p owner + 그 형식의 표 @p table)을 등록하고 그 구독을 돌려줍니다(주인을 소유하지 않습니다). 구독을 놓으면 빠지고 표의 해제 훅을 부릅니다.
         * @details 표는 주인 형식마다 `static constexpr` 한 벌이다(`AnimationPhaseTaskTable::make`). 구독 하나가 등록 하나이고, 같은 주인이 표 여럿을 올릴 수 있다.
         *          유닛이 먼저 사라지면 구독은 무효가 됩니다(해제 훅은 소멸자가 부른다).
         */
        template <typename TOwner>
        [[nodiscard]] Subscription registerAnimationPhaseTask( const AnimationPhaseTaskTable& table, TOwner& owner )
        {
            static_assert( std::is_class_v<TOwner> && std::is_const_v<TOwner> == false, "the owner of an animation phase task is a mutable object" );
            return addAnimationPhaseTask( table, static_cast<void*>( &owner ) );
        }
        /**
         * @brief 등록한 작업의 에셋이 아직 읽히는 중이라고 알립니다(애니메이터가 클립을 요청한 직후). 유닛은 모든 작업이 준비될 때까지 그리지 않고, 준비되면 디더로 나타납니다.
         * @details 캐릭터 스폰의 "애니메이션이 준비된 뒤 나타난다" 규칙이다 — 애니메이션 없이 기본 자세로 서 있는 프레임이 화면에 나오지 않는다.
         */
        void markAnimationAssetsPending() { holdFadeUntilReady(); }

        /** @brief 화면에 보이지 않을 때 무엇을 계속 도는지 정합니다(`VisibilityBasedAnimationTickOption`). 시간 · 알림 · 루트 모션은 어느 값이든 돈다. */
        void                               setVisibilityBasedTickOption( VisibilityBasedAnimationTickOption option ) { _visibilityBasedTickOption = option; }
        VisibilityBasedAnimationTickOption getVisibilityBasedTickOption() const { return _visibilityBasedTickOption; }
        /** @brief 이번 프레임에 포즈를 만들면 true 입니다(`beginAnimationFrame` 뒤에 의미가 있습니다). */
        bool isPoseNeededThisFrame() const { return _frameContext._bPoseNeeded == SW_TRUE; }

        // --- LOD ---
        /** @brief LOD 판정을 받습니다(게임 스레드, `AnimationSubsystem` 이 평가 앞에 부릅니다). 가시성 훅, 주기, 보간, 본 LOD 단계를 정합니다. */
        void applyAnimationLOD( const AnimationLODState& state );
        /** @brief 마지막 LOD 판정을 반환합니다. */
        const AnimationLODState& getAnimationLODState() const { return _lodState; }
        /** @brief 주기 위상입니다. 등록한 순서로 받으며, 같은 주기의 유닛이 같은 프레임에 몰리지 않게 합니다. */
        uint32 getUpdatePhase() const { return _updatePhase; }
        /** @brief 주기 위상을 리플레이 키의 값으로 되돌립니다(`AnimationSubsystem::restoreSimulationState`). 복원 뒤 다시 등록한 차례가 기록과 달라도 포즈를 만드는 프레임이 같다. */
        void restoreUpdatePhase( uint32 phase ) { _updatePhase = phase; }
        /** @brief 본 LOD 테이블을 반환합니다(없으면 nullptr). */
        const SkeletonBoneLOD* findBoneLOD() const { return _boneLODMasks.findTable(); }
        /**
         * @brief 현재 본 LOD 단계의 본 마스크입니다(본 수 크기, 1 이면 그 본을 평가). 모든 본을 평가하면 nullptr 입니다. 애니메이터가 샘플할 때 읽습니다(워커).
         * @details 마스크는 손 파일(`<levels>`)이 있으면 그 표, 없으면 스킨 원본 메시의 LOD 단계마다 가중치가 쓰는 본이다(`SkeletonBoneLOD::computeMeshMasks`). 어느 쪽이든 핵심 본은 남는다.
         *          자동 마스크는 이 유닛의 포즈를 다른 유닛이 읽으면(리더 · 리그 대상, `hasAnimationDependents`) 쓰지 않는다. 따르는 쪽이 어느 본을 쓰는지 이 메시로 알 수 없다.
         */
        const uint8* findBoneLODMask() const;
        /** @brief 본 LOD 마스크 단계 수입니다(0 이면 본 LOD 없음). 단계 n 은 메시 LOD n 에 맞춰 고릅니다(`AnimationSubsystem::LODBudget::update`). */
        uint32 getBoneLODMaskCount() const { return _boneLODMasks.getMaskCount(); }
        /** @brief 이번 단계에서 풀어 내는 본 수입니다(마스크가 없으면 전부). 감시 값 `Animation.EvaluatedBones` 가 더한다. */
        uint32 getEvaluatedBoneCount() const;
        /**
         * @brief 본 LOD 가 빼면 안 되는 본(핵심 본)을 이름으로 알립니다. 구독을 쥔 동안 이 본과 부모 사슬이 모든 단계에 남고, 손 파일이 빼면 오류입니다.
         * @details 사용처(소켓 · 리그 · 래그돌 · 알림 · 시선 · 방향 보정)가 자기 데이터를 묶을 때 부른다 — 사람이 맞추는 목록이 아니라 그 데이터에서 나온다. 다시 묶으면 새 구독으로 바꾼다.
         *          스켈레톤에 없는 이름은 건너뛴다(사용처가 자기 오류를 낸다). 마스크는 다음 평가 앞에 다시 짓는다.
         */
        [[nodiscard]] Subscription requireBones( vector<hashed_string> listBone ) { return _boneLODMasks.requireBones( std::move( listBone ) ); }
        /**
         * @brief 소켓 · 본을 읽어 판정하는 사용처(래그돌 히트 존 · `HitWindow` 칼날 알림)가 묶을 때 부릅니다. 이 유닛이 화면 밖에서 본을 갱신하지 않으면
         *        (`AlwaysTickPose`) 데이터 오류를 남기고 false 입니다 — 화면 밖 판정이 마지막으로 보이던 포즈의 소켓으로 맞히지 않게.
         * @param userName 오류에 쓸 사용처 이름(컴포넌트 · 처리기)입니다.
         */
        bool validateBonesWhenNotRendered( string_view userName ) const;
        /**
         * @brief 이 스켈레톤의 본마다 짝 본 번호입니다(포즈 노드 `Mirror` 가 받는다 — `AnimationPoseParams::_pListMirroredBone`). 표가 없거나 스켈레톤과 맞지 않으면 nullptr 입니다.
         * @details 표가 다시 읽히거나 스켈레톤이 바뀌면 그 자리에서 다시 만든다(애니메이터가 샘플할 때 부른다 — 워커, 이 유닛만의 칸이다).
         */
        const vector<uint32>* getOrCreateMirroredBones() { return _mirrorBoneMap.getOrCreateBoneMap( *_skeleton, _skeletonPath.path() ); }

        // --- 모프 타깃(블렌드 셰이프) 가중치 ---
        /**
         * @brief 그리는 메시의 모프 타깃 가중치입니다(타깃 순서). 기본 포즈 단계 시작에 0 으로 비우고, 작업들(애니메이터의 같은 이름 커브, 얼굴)이 더합니다.
         * @details 렌더 빌더가 팔레트와 함께 스냅샷으로 옮기고, 스키닝 컴퓨트가 레스트와의 차이에 가중치를 곱해 더한 뒤 스키닝한다. 군중 묶음은 가중치를
         *          나누지 않으므로 가중치가 0 이 아닌 유닛은 혼자 평가한다.
         */
        const vector<float32>& getMorphWeights() const { return _listMorphWeight; }
        /** @brief 그리는 메시의 모프 타깃 수를 반환합니다. */
        uint32 getMorphTargetCount() const;
        /** @brief 이름이 일치하는 모프 타깃 번호를 반환합니다(그리는 메시 기준). 메시나 타깃이 없으면 없음입니다. */
        optional<uint32> findMorphTargetIndex( const hashed_string& targetName ) const;
        /** @brief 가중치를 더합니다(여러 작업이 한 타깃을 움직일 때 쓰며, 그릴 때 [0, 1] 로 제한합니다). */
        void addMorphWeight( uint32 targetIndex, float32 weight );

        // --- 군중 공유 (AnimationCrowd.h) ---
        /**
         * @brief 군중 공유를 켭니다. 켜면 같은 상태와 같은 위상의 캐릭터와 포즈 하나와 결과 구간 하나를 나눕니다.
         * @details 나눌 수 없는 프레임(블렌드 중, 레이어, 반복하지 않는 클립, 후처리 작업)은 자기 스킨 칸으로 혼자 평가하고, LOD 가 VAT 거리로 판정하면
         *          VAT 메시로 넘어간다(따르는 유닛이 없을 때만). 리더를 따르는 유닛은 리더가 묶음을 나눌 때 리더와 같은 클립 · 위상의 자기 묶음을 나눈다
         *          (따르는 유닛도 공유를 켜야 한다).
         */
        void setShareCrowdPose( bool bShare );
        bool shouldShareCrowdPose() const { return _bShareCrowdPose == SW_TRUE; }
        /** @brief 지금 군중 공유 상태를 반환합니다. */
        AnimationCrowdMode getCrowdMode() const { return _crowdMode; }
        /**
         * @brief 이 유닛이 그리는 스킨 결과의 칸입니다 — 묶음을 나누면 묶음의 칸, VAT 이거나 스킨 메시가 없으면 무효, 아니면 자기 칸입니다.
         * @details 팔레트를 싣는 쪽(`GPUSkinPaletteCollector`)이 같은 규칙으로 칸을 고른다 — 나누는 유닛과 VAT 유닛은 자기 팔레트가 없다.
         */
        uint32 getSkinSlot() const override;
        /** @brief 이 유닛 자신의 스킨 칸입니다(묶음 · VAT 와 무관하게 만들 때 받은 번호). 팔레트를 싣는 쪽이 씁니다. */
        uint32 getOwnSkinSlot() const { return _skinSlot.get(); }
        /** @brief 자기 칸의 정체성(번호 + 세대)입니다. 팔레트가 싣는다 — 같은 프레임에 놓고 다시 받은 번호를 스킨 결과의 지난 벌이 옛 주인과 가른다. */
        AnimationSkinAllocationKey getOwnSkinSlotKey() const { return _skinSlot.getKey(); }
        /** @brief 묶음, 혼자 평가, VAT 를 정합니다(게임 스레드, `AnimationSubsystem` 이 시간 단계 뒤에 부릅니다). */
        void updateCrowdMembership( AnimationCrowd& crowd );
        /** @brief 이 유닛의 포즈를 읽는 유닛(리더, 부착 의존)이 있는지 정합니다(`AnimationSubsystem` 이 성분을 만들 때 부릅니다). */
        void setHasAnimationDependents( bool bHasDependents ) { _bHasDependents = bHasDependents ? SW_TRUE : SW_FALSE; }
        bool hasAnimationDependents() const { return _bHasDependents == SW_TRUE; }

        // --- AnimationSubsystem 이 부르는 함수 ---
        /**
         * @brief 이번 프레임의 할 일과 LOD(포즈를 만드는지)를 정합니다. 쉬면 false 입니다. 일하는 유닛은 이어서 `prepareAnimationTasks` 를 부릅니다.
         * @details 유닛끼리 워커에서 함께 돈다(`AnimationSubsystem::collectActiveMeshes`). 자기 칸만 쓰고, 스켈레톤 · 메시 · 본 LOD 표는 읽기만 하며, 함께 쓰는 것은 잠그는 마스크 캐시뿐이다.
         *          갱신 주기의 위상은 @p updateFrame(시간이 흐른 프레임만 센 번호)으로 센다 — 멈춘 프레임에는 차례가 돌지 않는다.
         *          작업의 `isAnimationActive` 도 워커에서 부르므로 주인의 상태를 읽기만 해야 한다.
         */
        [[nodiscard]] bool beginAnimationFrame( float32 deltaSeconds, uint64 frameIndex, uint64 updateFrame );
        /** @brief 작업들의 `prepareAnimationFrame` 을 등록 순서로 부릅니다(게임 스레드 — 다른 오브젝트를 읽는 스냅샷 자리). */
        void prepareAnimationTasks();
        /** @brief 동기 그룹에 든 플레이어(`AnimationPhaseTaskTable::_syncPlayer`)를 내는 작업이 있으면 true 입니다(시간 단계를 돌린 워커가 이어서 묻는다 — 주인은 읽기만). */
        bool hasSyncPlayer() const;
        /** @brief 단계 하나를 처리합니다(워커). */
        void runAnimationPhase( AnimationPhase phase );
        /** @brief 네 포즈 단계 뒤에 작업들의 캡처 훅(`AnimationPhaseTaskTable::_capture`)을 부릅니다(워커). */
        void captureAnimationResult() const;
        /**
         * @brief 이번 프레임에 마무리(`finishAnimationFrame`)가 할 일이 있는 작업이 하나라도 있으면 true 입니다(캡처 뒤 워커가 묻는다 — `AnimationPhaseTaskTable::_finishNeeded`).
         * @details 거짓이면 `AnimationSubsystem` 의 직렬 마무리 순회가 이 유닛을 건드리지 않는다 — 작업이 없는 부품, 알림도 루트 모션도 없는 애니메이터가 그렇다.
         */
        bool isFinishNeeded() const;
        /** @brief 모든 단계 뒤에 게임 스레드에서 처리하는 작업입니다. */
        void finishAnimationFrame();
        /** @brief 동기 그룹 후보를 모읍니다(게임 스레드). */
        void collectSyncPlayers( vector<AnimationPlayer*>& inoutListPlayer, vector<float32>& inoutListWeight, vector<hashed_string>& inoutListGroup );

    protected:
        /** @brief 등록한 작업(애니메이터)이 모두 에셋을 다 읽었으면 true 입니다(`AnimationPhaseTaskTable::_assetsReady`). */
        bool pollReadyToAppear() override;
        /**
         * @brief 메시가 바뀔 때마다 스킨 원본을 다시 정합니다(`resolveSkinInstanceMesh`). 군중 판정이 읽는 원본이 메시 지정 순서에 기대지 않게 합니다.
         * @details 원본이 바뀌면 `GameObjectEvents::_skinnedMeshResolved` 를 냅니다. 메시를 바꾸는 길(`setMesh` · 메시 id · 로드 도착)이 모두 여기를 지나므로 알림을 내는 곳도 여기 하나다.
         */
        void onMeshAssigned() override;
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /**
         * @class LODClient
         * @brief 유닛이 LOD 판정(`AnimationSubsystem::LODBudget::update`)에 노출하는 인터페이스 구현입니다. 컴포넌트가 하나 보관하고 시스템에 등록합니다.
         */
        class SW_API LODClient final : public IAnimationLODClient
        {
        public:
            explicit LODClient( SkeletalMeshComponent& owner );

            [[nodiscard]] bool     tryGetAnimationLODBounds( float3& outCenter, float32& outRadius ) const override;
            bool                   isRendered() const override;
            const SkeletonBoneLOD* findBoneLOD() const override;
            optional<uint32>       findMeshLODIndex() const override;
            uint32                 getBoneLODMaskCount() const override;
            uint32                 getSignificanceFramePeriod() const override;
            bool                   isShadowCaster() const override;
            void                   applyAnimationLOD( const AnimationLODState& state ) override;

        private:
            SkeletalMeshComponent& _owner;
        };

        /** @brief 스켈레톤을 경로에서 다시 읽습니다. 경로가 비어 있고 코드가 정한 스켈레톤이 있으면 그대로 둡니다. */
        void resolveSkeleton();
        /** @brief 스켈레톤을 바꾸고 포즈 버퍼를 맞춥니다(nullptr 이면 암묵 스켈레톤). */
        void assignSkeleton( shared_ptr<const Skeleton> skeleton );
        /**
         * @brief 지금 메시로 스킨 원본(`_skinSourceMesh`)을 정합니다. 스킨 메시면 원본으로 삼고, 스킨 없는 모프 메시는 본 하나의 스킨 원본으로 바꿉니다.
         * @details 메시가 없거나 고정 메시면 원본을 놓습니다. 옛 원본이 남으면 군중 묶음 · 혼자 그리기가 그것을 다시 걸어 읽던 로드를 지운다. VAT 메시는 원본에서 구운 것이라 원본을 둔다.
         */
        void resolveSkinInstanceMesh();
        /**
         * @brief 스킨 원본과 스켈레톤으로 컬링 경계 반지름을 다시 정합니다(원본이 없으면 그대로).
         * @details 정점 경계만으로는 모자란다 — 메시 공간 정점이 작고 본 배율로 키우는 모델(FBX 아마추어 배율)은 그려지는 크기가 수십 배다. 레퍼런스 포즈의 본 자리까지 덮는다(언리얼도 스켈레탈 경계를 본 자리에서 구한다).
         */
        void refreshSkinnedBounds();
        /** @brief 군중을 놓고 스킨 원본을 자기 칸으로 그립니다(VAT 메시였으면 원본으로 되돌린다). 공유 깃발은 건드리지 않습니다. */
        void returnToOwnSkinSlot();
        /** @brief 스켈레톤이 바뀌었으면 포즈, 행렬, 리더 테이블을 맞춥니다. */
        void resetPoseBuffers();
        /** @brief 그리는 메시의 역 바인드로 팔레트를 구합니다. 스킨 없는 메시는 그릴 팔레트가 없어 그대로 둡니다. */
        void refreshSkinPalette();
        /** @brief 그리는 스킨 메시나 스켈레톤이 바뀌었으면(비동기 로드 · 핫 리로드 · 교체) 둘이 맞는지 보고 포즈를 다시 만들게 합니다 — 팔레트가 메시의 역 바인드를 쓰기 때문입니다. */
        void refreshSkinBinding();
        /** @brief 리더의 로컬 포즈를 본 이름 기준으로 옮깁니다. */
        void copyLeaderPose( const SkeletalMeshComponent& leader );
        /**
         * @brief 리더가 같은 스켈레톤(내용 토큰이 같다)이면 리더의 로컬 포즈를 통째로 받고 true 입니다. 아니면 아무것도 바꾸지 않습니다.
         * @details 모듈 캐릭터의 부품은 몸과 같은 스켈레톤을 쓴다 — 레퍼런스로 채우고 본 이름 표로 옮기는 두 번의 순회가 배열 복사 한 번이 되고,
         *          그 뒤 이 유닛의 작업이 포즈를 쓰지 않으면 모델 공간도 리더가 구한 것이 답이다(`runAnimationPhase` 의 `BasePose`).
         */
        [[nodiscard]] bool copyWholeLeaderPose( const SkeletalMeshComponent& leader );
        /** @brief 단계 하나에 등록된 작업을 모두 부릅니다. */
        void runTasks( AnimationPhase phase );
        /** @brief 매니저의 시스템이 순서를 다시 만들게 합니다. */
        void notifyOrderChanged();
        /**
         * @brief 스켈레톤 옆 파일의 경로입니다. @p pfnMakePath 가 스켈레톤 경로에서 곁 경로를 만들고, 그 파일이 없으면 변형의 부모(`Skeleton::getBasePaths`) 곁을 차례로 봅니다.
         *        어디에도 없으면 빈 문자열입니다(곁 파일은 선택이다). 본 LOD · 미러 표가 같은 규칙을 쓴다.
         */
        string findSidePath( string ( *pfnMakePath )( string_view ) ) const;
        /** @brief 스켈레톤 옆의 본 LOD 파일을 읽습니다(없으면 본 LOD 없음). */
        void resolveBoneLOD();
        /** @brief 스켈레톤 옆의 미러 표를 읽습니다(없으면 표 없음 — 포즈 노드 `Mirror` 가 쓸 때 오류다). */
        void resolveMirrorTable();
        /** @brief 본 LOD 테이블 · 스켈레톤 · 스킨 원본 메시 · 핵심 본이 바뀌었으면 단계별 마스크를 다시 만듭니다. */
        void refreshBoneLODMasks();
        /** @brief 보간 프레임의 포즈를 만듭니다(직전 표시 포즈에서 마지막 평가 포즈로). 스킨 팔레트 단계에서 부릅니다. */
        void applySkippedFrameInterpolation( bool bEvaluatedThisFrame );
        /**
         * @brief 이번 프레임 포즈를 묶음과 나눌 수 있으면 요청을 채웁니다. 조건은 포즈를 쓰는 작업이 하나뿐이고(읽기 작업은 세지 않는다) 리더가 없으며
         *        그 작업이 나눌 수 있다고 답하는 것입니다.
         */
        bool describeSharedPose( AnimationSharedPoseRequest& outRequest ) const;
        /** @brief 포즈를 쓰는 작업(`AnimationPoseAccess::Writes`)이 꼭 하나면 그 작업을, 없거나 둘 이상이면 nullptr 을 반환합니다. */
        const AnimationPhaseTask* findSolePoseWriter() const;
        /** @brief 포즈를 쓰는 작업이 하나라도 있으면 true 입니다. */
        bool hasPoseWriter() const;
        /** @brief 리더가 묶음을 나누면 리더 묶음과 같은 클립 · 위상의 묶음에 듭니다(`AnimationCrowd::joinFollowerBucket`). 들었으면 true 입니다. */
        bool joinLeaderCrowdBucket( AnimationCrowd& crowd, bool bVisible );
        /** @brief 묶음에 들어 묶음의 메시를 그리고 이번 프레임 포즈 단계를 건너뜁니다. */
        void enterCrowdBucket( AnimationCrowdBucket& bucket, bool bVisible );
        /** @brief 묶음 참조를 놓고 혼자 도는 상태로 돌아갑니다. */
        void leaveCrowd();
        /**
         * @brief 그리는 칸(`getSkinSlot`)이 지난번과 다르면 이 컴포넌트와 같은 오브젝트의 구간 컴포넌트를 렌더 더티로 표시합니다.
         * @details 묶음 · 혼자 · 자기 사이를 오가도 메시는 원본 그대로라(사본이 없다) 메시 교체가 더티를 내지 않는다 — 칸만 바뀐다.
         */
        void refreshDrawnSkinSlot();
        /** @brief 군중 상태(묶음 · 혼자 · VAT)를 정합니다. `updateCrowdMembership` 이 부르고 칸 변화를 알린다. */
        void updateCrowdState( AnimationCrowd& crowd );
        /** @brief 작업 하나를 등록 순서의 끝에 넣고 구독을 냅니다(`registerAnimationPhaseTask`). */
        [[nodiscard]] Subscription addAnimationPhaseTask( const AnimationPhaseTaskTable& table, void* pOwner );
        /** @brief 등록 번호 @p registrationID 의 작업을 뗍니다. 그 작업의 해제 훅을 부릅니다(작업 구독이 풀릴 때). */
        void unregisterAnimationPhaseTask( uint64 registrationID );
        /** @brief 리더입니다. 없거나 사라졌으면 nullptr 입니다. */
        SkeletalMeshComponent* findLeaderPose() const;
        /** @brief 포즈를 만드는 주기(프레임 수)입니다. 1 이면 매 프레임입니다. */
        void setUpdateRateDivisor( uint32 divisor );
        /** @brief 화면에 보이는지 알려 주는 훅입니다(가시성 판정 쪽이 부르며, 기본은 보임입니다). */
        void setVisibleHint( bool bVisible ) { _bVisibleHint = bVisible ? SW_TRUE : SW_FALSE; }
        /** @brief 화면 밖에서도 본을 갱신하는지입니다(`AlwaysTickPoseAndRefreshBones`). */
        bool shouldUpdateBonesWhenNotRendered() const { return _visibilityBasedTickOption == VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones; }
        /** @brief 0 이 아닌 가중치가 있으면 true 입니다. */
        bool hasActiveMorphWeights() const;

    private:
        PROPERTY( Category = "Animation", DisplayName = "Skeleton", Tooltip = "Skeleton asset; empty uses a one-bone implicit skeleton" )
        AssetRef<Skeleton> _skeletonPath;
        PROPERTY( Category = "Animation", DisplayName = "Update Rate Divisor", Tooltip = "Build the pose every N frames (animation LOD)", Min = 1.0, Max = 16.0 )
        uint32 _updateRateDivisor{ 1 };
        PROPERTY( Category = "Animation", DisplayName = "Skinning Method", Tooltip = "Linear blends bone matrices; Dual Quaternion keeps volume at twisted joints" )
        SkinningMethod _skinningMethod{ SkinningMethod::Linear };
        PROPERTY( Category = "Animation", DisplayName = "Visibility Based Tick Option",
                  Tooltip = "What keeps running while not visible: time, notifies and root motion always; AlwaysTickPoseAndRefreshBones also refreshes bones (required by hit zones and socket hit windows)" )
        VisibilityBasedAnimationTickOption _visibilityBasedTickOption{ VisibilityBasedAnimationTickOption::AlwaysTickPose };
        SharedAssetRef<Skeleton>           _skeleton;
        /// @brief 스킨드 메시의 공유 원본입니다. 동일성 확인과 핫 리로드 대조에 씁니다. 이 컴포넌트의 메시는 그 복사본입니다.
        PROPERTY( NoSave )
        shared_ptr<Mesh> _skinSourceMesh;
        IdentityToken    _skinSourceContentID; ///< 스킨 원본 메시의 내용 토큰(들고 있어 지운 원본의 주소가 새 메시와 같아 보이지 않는다)
        PROPERTY( NoSave )
        Pose _localPose;
        PROPERTY( NoSave )
        vector<float4x4> _listModelSpace;
        PROPERTY( NoSave )
        vector<float4x4> _listSkinPalette;
        PROPERTY( NoSave )
        vector<TComponentHandle<SkeletalMeshComponent>> _listDependency;
        PROPERTY( NoSave )
        vector<AnimationPhaseTask> _listTask;
        PROPERTY( NoSave )
        IDAllocator<uint64>          _phaseTaskIDAllocator;        ///< 단계 작업 등록 번호(구독 열쇠)
        Subscription::Target<uint64> _phaseTaskSubscriptionTarget; ///< `_listTask` 의 등록 구독을 내준다(풀리면 `unregisterAnimationPhaseTask`). 리플렉션 클래스라 기반을 더하지 않고 멤버로 둔다
        PROPERTY( NoSave )
        vector<optional<uint32>> _listLeaderBone; ///< 내 본에서 리더 본으로 가는 인덱스다(리더에 없으면 없음 — 지을 때 알린다)
        PROPERTY( NoSave )
        TComponentHandle<SkeletalMeshComponent> _leader;
        IdentityToken                           _leaderMapSkeletonID;   ///< `_listLeaderBone` 을 만든 리더 스켈레톤의 내용 토큰(`Skeleton::getContentID`)
        IdentityToken                           _skinBindingContentID;  ///< `refreshSkinBinding` 이 마지막으로 본 스킨 메시의 내용 토큰
        IdentityToken                           _skinBindingSkeletonID; ///< `refreshSkinBinding` 이 마지막으로 본 스켈레톤의 내용 토큰
        AnimationSubsystem*                     _pAnimationSystem;
        PROPERTY( NoSave )
        AnimationFrameContext _frameContext;
        PROPERTY( NoSave )
        LODClient    _lodClient;
        Subscription _lodRegistration; ///< LOD 클라이언트 등록 구독(`onRegister` 가 받고 `onUnregister` 가 놓는다)
        PROPERTY( NoSave )
        AnimationLODState _lodState;
        PROPERTY( NoSave )
        BoneLODMasks _boneLODMasks; ///< 본 LOD 표 · 핵심 본 · 단계별 마스크
        PROPERTY( NoSave )
        SkeletonMirrorBoneMap _mirrorBoneMap; ///< 스켈레톤 옆 미러 표와 그 짝 번호 표(`getOrCreateMirroredBones`)
        PROPERTY( NoSave )
        Pose _interpolationFrom; ///< 마지막 평가 때 표시하던 포즈
        PROPERTY( NoSave )
        Pose _interpolationTarget; ///< 마지막으로 평가한 포즈
        PROPERTY( NoSave )
        vector<float4x4> _listInterpolationTargetModel; ///< `_interpolationTarget` 의 모델 공간 — 보간이 목표에 닿는 프레임이 다시 짓지 않고 옮긴다
        PROPERTY( NoSave )
        uint32 _updatePhase;
        PROPERTY( NoSave )
        uint32 _framesSinceEvaluation; ///< 마지막 평가 뒤 지난 프레임 수
        PROPERTY( NoSave )
        uint32 _effectiveDivisor; ///< 이번 프레임의 주기(하한 PROPERTY 와 LOD 중 큰 쪽)
        PROPERTY( NoSave )
        uint32 _modelSpaceRevision; ///< `_listModelSpace` 를 다시 구하거나 묶음에 들고 날 때마다 오른다(`getModelSpaceRevision`)
        PROPERTY( NoSave )
        vector<float32>       _listMorphWeight;      ///< 그리는 메시의 모프 타깃 가중치(타깃 순서)
        AnimationCrowdBucket* _pCrowdBucket;         ///< 나누는 묶음이다. 군중이 소유하며 참조 수로 보호된다
        const AnimationClip*  _pVertexAnimationClip; ///< VAT 로 그리는 클립이다. 바뀌면 시간 오프셋을 다시 기록한다
        PROPERTY( NoSave )
        AnimationCrowdMode _crowdMode;
        PROPERTY( NoSave )
        AnimationSkinAllocation _skinSlot; ///< 이 유닛의 스킨 결과 칸(`getSkinSlot`)
        PROPERTY( NoSave )
        uint32 _drawnSkinSlot; ///< 지난번 알린 그리는 칸 — 바뀌면 인스턴스를 다시 싣게 한다(`refreshDrawnSkinSlot`)
        PROPERTY( Category = "Animation", DisplayName = "Follow Parent Pose", Tooltip = "Use the parent object's skeletal mesh as the leader pose" )
        uint8 _bFollowParentPose : 1;
        PROPERTY( NoSave )
        uint8 _bVisibleHint : 1;
        PROPERTY( NoSave )
        uint8 _bPoseDirty : 1;
        PROPERTY( NoSave )
        uint8 _bInterpolateFrame : 1; ///< 이번 프레임은 평가 없이 보간만 한다
        PROPERTY( NoSave )
        uint8 _bInterpolationReady : 1; ///< 보간할 두 포즈가 있다
        PROPERTY( Category = "Animation", DisplayName = "Share Crowd Pose",
                  Tooltip = "Share one evaluated pose and skinned vertex range with skeletalMeshes in the same state (crowds); far skeletalMeshes switch to vertex animation" )
        uint8 _bShareCrowdPose : 1;
        PROPERTY( NoSave )
        uint8 _bHasDependents : 1; ///< 다른 유닛이 이 유닛의 포즈를 읽는다(VAT 로 넘기지 않는다)
        PROPERTY( NoSave )
        uint8 _bRuntimeSkeleton : 1; ///< 스켈레톤을 코드가 정했다(`setSkeleton`) — 빈 경로로 다시 풀 때 지키지 않는다
        PROPERTY( NoSave )
        uint8                  _bModelSpaceStale : 1; ///< `BasePose` 뒤에 로컬 포즈를 쓰기로 꺼냈다 — `PostProcess` 가 모델 공간을 다시 구한다
        [[maybe_unused]] uint8 _reserved         : 7;
    };
} // namespace sw
