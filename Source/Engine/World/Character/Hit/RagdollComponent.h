/**
 * @file RagdollComponent.h
 * @brief 래그돌과 히트박스입니다. 캐릭터의 물리 에셋(`*.physics.xml`)으로 뼈마다 바디를 만들고, 평소에는 애니메이션 포즈를 따르는 키네마틱 히트박스로 둡니다.
 *        죽으면 동적 래그돌이 되고, 맞으면 그 뼈 아래만 잠깐 물리(맞음 반응)와 가산 움찔을 적용합니다. 상체만 래그돌로 만들 수도 있고(부분), 가라앉으면 기상 클립으로 섞어 돌아옵니다.
 * @details 언리얼의 Physics Asset, Physical Animation(바디마다 물리 섞임 가중치), 히트 존과 유니티의 래그돌, 애니메이터 블렌드에 해당한다.
 *
 *          바디마다 물리 가중치 하나(0 = 애니메이션, 1 = 물리)로 모든 경우를 처리한다. 가중치가 0 이면 키네마틱(포즈로 끌려감)이고, 0 보다 크면
 *          동적이다. 포즈는 후처리 단계(PostProcess)에서 애니메이션 포즈와 지난 물리 프레임의 바디 자세를 뼈 가중치(바디 없는 뼈는 가장 가까운 조상
 *          바디의 가중치)로 섞어서 만든다. 그래서 물리 자세는 한 프레임 늦다.
 *
 *          한 프레임은 다음 순서로 진행한다. 틱(게임이 맞음이나 죽음을 호출한다), 애니메이션 평가(후처리에서 섞고, 마무리에서 가중치와 타이머를 갱신한다),
 *          물리 프레임이다. 물리 프레임의 시작에서는 바디 종류와 충격량을 적용하고, 스텝마다 키네마틱 바디를 이번 포즈까지 나눠 움직이며,
 *          끝에서는 바디 자세를 모델 공간으로 읽어 두고 가라앉음을 판정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Animation/Scene/AnimationPhaseTask.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Physics/Asset/PhysicsRagdoll.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct HitInfo;
    struct PhysicsAsset;
    struct PhysicsHitZoneDef;

    class RagdollComponent;
    class Skeleton;

    /** @brief 래그돌의 상태입니다. */
    ENUM()
    enum class RagdollState : uint8
    {
        Animated = 0, ///< 키네마틱 히트박스다(맞음 반응일 때만 잠깐 동적이 된다).
        Ragdoll,      ///< 모든 바디가 동적이다(죽음).
        Partial,      ///< 부분 래그돌이다. 물리 에셋의 `_partialRootBone` 아래만 동적이다.
        BlendingBack, ///< 래그돌 자세에서 애니메이션(기상 클립)으로 섞으며 돌아가는 중이다. 바디는 키네마틱이다.
        Count,
    };

    /** @class RagdollComponent @brief 파일 머리말 참고. 같은 오브젝트의 `SkeletalMeshComponent`(유닛)와 그 스켈레톤을 씁니다. */
    REFLECT( Category = "Physics", DisplayName = "Ragdoll", Tooltip = "Physics asset hitboxes driven by animation; ragdoll on death, hit reactions, partial ragdoll and get-up blend" )
    class SW_API RagdollComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        explicit RagdollComponent( GameObject& owner );
        ~RagdollComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onPropertyChanged( PropertyName propertyName ) override;
        /**
         * @brief 풀 반환: 애니메이션 히트박스(`Animated`)로 돌립니다 — 가중치 · 반응 · 움찔 · 기상 · 쌓인 충격을 비우고, 래그돌이 끈 컨트롤러를 다시 켭니다.
         * @details 바디가 있으면 물리 에셋을 다시 읽어 다음 물리 프레임이 바디째 다시 세운다 — 절단이 뗀 바디 · 지운 관절(`detachBoneBodies`)이 돌아온다. 바디를 세우기 전(갓 스폰)이면 바꿀 것이 없다.
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /**
         * @brief 다음 틱의 바디 가중치 · 동적 여부와 움찔 가중치를 바꾸는 상태(`serializeSimulationState`)를 싣습니다. 서 있고 맞은 적도 없는 몸은 쓰는 것이 없다.
         * @details 누운 자세는 싣지 않는다. 바디 자세는 리플레이 키의 물리 상태가, 섞기 전 애니메이션 포즈는 애니메이터 상태가 되돌린다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

        /** @brief 물리 에셋 경로를 바꿉니다(바디를 다시 만듭니다). */
        void setPhysicsAssetPath( string_view path );
        /** @brief 물리 에셋입니다(없으면 nullptr). */
        const PhysicsAsset* findPhysicsAsset() const { return _asset.get(); }
        /** @brief 만든 바디들을 반환합니다(시작 전이거나 에셋이 없으면 비어 있습니다). */
        const PhysicsRagdoll& getRagdoll() const { return _ragdoll; }
        /** @brief 지금 상태입니다. */
        FUNCTION( Watch = "Ragdoll.State", Tooltip = "Ragdoll state of the object on target (Animated, Ragdoll, Partial, BlendingBack)" )
        RagdollState getState() const { return _state; }
        /** @brief 기상 클립(누움, 엎드림)과 끝난 뒤 상태를 정합니다(코드와 테스트용이며, 보통은 PROPERTY 데이터입니다). */
        void setGetUpClips( const hashed_string& faceUpClip, const hashed_string& faceDownClip, const hashed_string& exitState );
        /** @brief 가산 움찔 클립을 정합니다. */
        void setFlinchClip( const hashed_string& clip ) { _flinchClip = clip; }
        /** @brief 바디 하나의 물리 섞임 가중치(0 = 애니메이션, 1 = 물리)입니다. */
        float32 getBodyWeight( uint32 bodyIndex ) const;
        /** @brief 바디가 지금 동적인지입니다. */
        bool isBodyDynamic( uint32 bodyIndex ) const;

        /** @brief 죽음입니다. 모든 바디를 동적으로 넘깁니다(속도는 애니메이션이 끌던 값을 이어받습니다). @p bodyIndex 의 바디에 @p impulse 를 줍니다(비어 있으면 주지 않습니다). */
        void startRagdoll( const float3& impulse, optional<uint32> bodyIndex );
        /** @brief 부분 래그돌입니다. 물리 에셋의 `_partialRootBone` 아래 바디를 @p weight 만큼 섞는 동적 바디로 바꿉니다(상체가 축 늘어집니다). */
        void startPartialRagdoll( float32 weight );
        /** @brief 부분 래그돌을 끝내고 `_blendBack` 동안 애니메이션으로 섞어 돌아갑니다. */
        void stopPartialRagdoll();
        /** @brief 바디가 가라앉았는지입니다(래그돌 상태에서 모든 바디가 `_sleepSpeed` 보다 느리게 `_sleep` 동안). */
        bool isSleeping() const { return _bAsleep; }
        /** @brief 치명 사건(`GameObjectEvents::_fatalHitReceived`)에서 래그돌로 넘어가는지입니다. 쓰러짐을 치명 사건으로 넘기는 쪽(체력 원천)이 데이터를 확인할 때 씁니다. */
        bool isRagdollOnFatalHitEnabled() const { return _bRagdollOnFatalHit; }
        /**
         * @brief 기상입니다. 오브젝트를 골반 아래로 옮겨 기상 클립(엎드림이나 누움에 따라)의 첫 자세에 맞추고, 래그돌 자세에서 그 클립으로 섞어 돌아갑니다.
         * @return 래그돌이 아니거나 기상 클립이 없으면 false 를 반환합니다.
         */
        bool startGetUp();
        /**
         * @brief 맞음 반응입니다. @p bodyIndex 바디 아래를 `_hitReaction` 동안 동적으로 바꾸고(가중치는 줄어듭니다), 충격량은 그 바디의 @p point 에 줍니다.
         * @details 쓰러진 몸(`Ragdoll`)에는 충격만 준다. 맞음 사건 없이 치명 사건만 내는 쪽(개발 명령 · 벤치)은 치명 사건 뒤에 이것으로 충격을 준다.
         */
        void applyHitReaction( uint32 bodyIndex, const float3& impulse, const float3& point );
        /**
         * @brief 이 뼈들의 바디를 래그돌에서 분리합니다. 시뮬레이션에서 빼고, 그 바디에 걸린 관절(부모와 자식 쪽)을 지웁니다.
         *        잘려 나간 영역에서 보이지 않는 바디가 부딪히거나, 빠진 바디를 잇는 관절이 남지 않게 하려는 것입니다. 되돌리기는 풀 반환(`resetToSpawnState`)이 물리 에셋을 다시 읽어 바디째 다시 세운다.
         */
        void detachBoneBodies( const vector<hashed_string>& listBone );
        /** @brief 맞은 에셋 바디 번호입니다 — 히트가 실어 온 번호(`HitInfo::_bodyIndex`)가 먼저, 없으면 바디 핸들로 찾습니다. 이 래그돌의 바디가 아니면 없음입니다. */
        optional<uint32> findHitBodyIndex( const HitInfo& hit ) const;
        /** @brief 바디 핸들의 에셋 바디 번호입니다. 이 래그돌의 바디가 아니면 없음입니다. */
        optional<uint32> findBodyIndex( PhysicsBodyHandle body ) const { return _ragdoll.findBodyIndex( body ); }
        /** @brief 에셋 바디의 히트 존입니다. 번호가 에셋 밖이거나 히트 존 이름이 비면 nullptr 입니다. */
        const PhysicsHitZoneDef* findHitZone( uint32 bodyIndex ) const;
        /** @brief 충격 하나(물리 프레임 시작에 준다)입니다. 테스트가 대기 목록을 `readReference` 로 읽으려고 이름을 쓴다. */
        struct PendingImpulse
        {
            float3 _impulse{};
            float3 _point{};
            uint32 _bodyIndex{ 0 };
        };

    protected:
        void onPhysicsFrameBegin( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;
        /** @brief 맞음 사건(`GameObjectEvents::_hitReceived`)과 치명 사건(`_fatalHitReceived`)을 구독합니다. */
        void onRegister( GameObjectManager& manager ) override;

    private:
        /** @brief 스텝 앞의 고정 스텝 훅입니다(`FixedStepBatchFunction`) — 첫 스텝의 목표 자세는 래그돌마다 나눠 구하고, 키네마틱 바디는 게임 스레드가 등록 차례로 움직입니다(바디를 깨우는 차례가 직렬과 같다). */
        static void runPreStepBatch( const FixedStepContext& context, Component* const* ppComponent, uint32 count );
        /** @brief 프레임 끝의 고정 스텝 훅입니다(`FixedStepBatchFunction`) — 바디 자세 읽기와 가라앉음 판정은 래그돌마다 나눠 돌리고, 저절로 일어서기는 게임 스레드가 등록 차례로 합니다(오브젝트를 옮긴다). */
        static void runFrameEndBatch( const FixedStepContext& context, Component* const* ppComponent, uint32 count );
        /**
         * @brief 묶음의 래그돌마다 @p TMethod 를 한 번 부릅니다. 유닛의 월드 행렬이 깨끗한 래그돌은 워커가, 나머지는 게임 스레드가 부른다(더티 행렬을 읽으면 조상 사슬을 합성해 형제와 겹친다).
         * @details @p TMethod 는 그 래그돌의 멤버만 쓰고 물리 씬은 읽기만 한다.
         */
        template <auto TMethod>
        static void runOnWorkers( const IPhysicsScene3D& scene, Component* const* ppComponent, uint32 count );
        /** @brief 이번 프레임의 포즈로 키네마틱 바디의 목표를, 지금 바디 자리로 시작을 정합니다(워커). */
        void gatherKinematicTargets( const IPhysicsScene3D& scene );
        /** @brief 키네마틱 바디를 이번 스텝의 몫만큼 목표로 움직입니다. */
        void moveKinematicBodies( const FixedStepContext& context, IPhysicsScene3D& scene );
        /** @brief 동적 바디의 자세를 모델 공간으로 읽고 가라앉음을 판정합니다(워커). */
        void readPhysicsPose( const IPhysicsScene3D& scene );
        /** @brief 맞음 사건을 받습니다. 맞은 바디에 충격을 주고(쓰러진 몸에도), 그 아래에 반응과 가산 움찔을 적용합니다. 한 맞음의 충격은 이 자리에서만 준다. */
        void handleHit( const HitInfo& hit );
        /** @brief 치명 사건을 받습니다. `_bRagdollOnFatalHit` 이면 래그돌로 바꿉니다. 충격은 주지 않는다 — 죽인 맞음은 맞음 사건으로도 온다. */
        void handleFatalHit( const HitInfo& hit );

        // 유닛 단계 작업의 훅(`AnimationPhaseTaskTable`, `linkToUnit` 이 표를 짓는다).
        /** @brief 바디 · 뼈 가중치를 이 유닛의 단계가 끝난 워커에서 다시 정합니다. 애니메이터를 바꾸는 일만 마무리(`finishAnimationFrame`)에 남는다. */
        void captureAnimationResult( const SkeletalMeshComponent& unit );
        bool isAnimationActive() const;
        /// @brief 래그돌이 깨어 있을 때(죽음 · 부분 · 일어서기 · 맞음 반응 · 움찔)만 포즈를 쓴다. 평소의 키네마틱 히트박스는 포즈를 읽기만 하므로 군중 묶음을 나눌 수 있다.
        AnimationPoseAccess getPoseAccess() const { return isAnimationActive() ? AnimationPoseAccess::Writes : AnimationPoseAccess::ReadsOnly; }
        void                runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& unit, const AnimationFrameContext& context );
        void                finishAnimationFrame( SkeletalMeshComponent& unit );
        /**
         * @brief 마무리(`updateWeights`)가 할 일이 있으면 true 입니다(워커 — `AnimationPhaseTaskTable::_finishNeeded`). 서 있는 히트박스는 직렬 마무리 순회에서 빠집니다.
         * @details 깨어 있거나 기상 중이면 타이머가 흐른다. 상태만 되돌아가(상태 읽기) 가중치가 남았으면 한 번 더 돌아 0 으로 내린다.
         */
        FUNCTION( TestCallable )
        bool isFinishNeeded( const SkeletalMeshComponent& unit ) const;
        void onAnimationMeshDetached( SkeletalMeshComponent& unit );
        void linkToUnit();
        void unlinkFromUnit();
        /** @brief 물리 에셋의 바디 본(과 부분 래그돌 뿌리)을 유닛 본 LOD 의 핵심 본으로 알립니다 — 빠지면 히트박스가 레퍼런스 포즈로 굳는다. */
        void requirePhysicsBones();
        /** @brief 에셋을 (다시) 받습니다. 바뀌면 바디를 다시 세웁니다. */
        void loadAsset();
        /** @brief 유닛 스켈레톤의 뼈 이름 배열을 맞춥니다. 스켈레톤 내용이 바뀌었으면 true 입니다(바디가 든 뼈 번호가 낡았다). */
        bool refreshBoneNames( const Skeleton& skeleton );
        /** @brief 유닛의 현재 포즈 뷰입니다(이름, 부모, 모델 공간). */
        PhysicsSkeletonView makeSkeletonView( const SkeletalMeshComponent& unit ) const;
        /** @brief 유닛의 뼈 이름 · 부모와 모델 공간 @p listModel(애니메이션 목표 등)의 뷰입니다. */
        PhysicsSkeletonView makeSkeletonView( const SkeletalMeshComponent& unit, const vector<float4x4>& listModel ) const;
        /** @brief 바디 @p bodyIndex 와 그 아래 바디들에 @p value 를 표시합니다(@p inoutListMask). */
        void markSubtree( uint32 bodyIndex, vector<uint8>& inoutListMask ) const;
        /** @brief 상태가 바뀌었음을 표시합니다. 다음 캡처나 물리 프레임 시작 가운데 먼저 오는 쪽이 가중치를 다시 정하고, 유닛은 포즈를 다시 만듭니다. */
        void markWeightsDirty();
        /** @brief 타이머를 흘리고, 바디 가중치, 동적 여부, 뼈 가중치를 다시 정합니다. 자기 멤버와 스켈레톤만 만진다(캡처의 워커 · 물리 프레임 시작의 게임 스레드). */
        void updateWeights( const SkeletalMeshComponent& unit, float32 deltaSeconds );
        /** @brief 후처리 단계에서 애니메이션 포즈와 물리 자세를 뼈 가중치로 섞습니다(워커). */
        void blendPhysicsPose( SkeletalMeshComponent& unit );
        /** @brief 이 오브젝트의 캐릭터 컨트롤러를 시뮬레이션에서 뺍니다(래그돌 동안 캡슐이 막지 않게). 놓기는 `_controllerSuspension` 을 비우는 것이다 — 남이 세운 것은 그대로다. */
        void suspendController();
        /** @brief 떼어 낸 뼈(`_listDetachedBone`)의 바디와 관절을 시뮬레이션에서 뺍니다. 바디를 지을 때마다 부릅니다. */
        void applyDetachedBones( IPhysicsScene3D& scene );
        /** @brief 래그돌 동안 관절 모터를 섞기 전 애니메이션 포즈로 끌고(`_poweredMaxTorque` > 0), 벗어나면 끕니다. */
        void drivePoweredMotors( IPhysicsScene3D& scene );
        /**
         * @brief 머리말 없이 상태 칸만 싣습니다(상태 · 움찔 레이어 번호와 경과 · 바디별 남은 반응 시간 · 가라앉음 · 기상 · 부분 래그돌 · 돌아가기). 읽으면 바로 적용한다.
         * @details 상태 바이트로 몸을 싣는 감독(사격장 적 — 씬 스냅숏에 없는 파생 오브젝트)도 이것을 부른다. 움찔 레이어 번호는 애니메이터가 코드 레이어를 같은 차례로
         *          다시 달아 그대로 맞는다(`SkeletalAnimatorComponent::restorePlayback`). 언리얼 리플레이가 래그돌을 바디 상태와 Physical Animation 프로필 가중치로 복제하는 자리다.
         */
        void serializeSimulationState( StateIO& io );
        /**
         * @brief 히트 존 바디를 쥘 상태인지입니다. 깨어 있거나(래그돌 · 부분 · 돌아가기 · 맞음 반응 · 움찔 · 기상 · 줄 충격이 남음) 오브젝트가 중요도의 간이 단계가 아니면 true 입니다.
         * @details 거짓이면 다음 물리 프레임이 바디를 놓고, 참으로 돌아오면 그 프레임의 포즈에서 다시 세운다 — 쉬는 먼 군중이 바디 상한(`PhysicsSettings::_maxBodyCount`)과
         *          스텝마다의 키네마틱 이동을 쓰지 않는다. 그 동안의 맞음은 바디 번호 없이 오고(캡슐에 맞는다), 부분 래그돌은 바디가 없어 걸리지 않는다(`startPartialRagdoll` 의 경고).
         *          단계는 게임 입력만으로 정해져(`SignificanceSubsystem`) 서버 · 클라이언트 · 리플레이가 같은 프레임에 놓고 세운다. `SignificanceComponent` 가 없는 오브젝트는 늘 쥔다.
         *          언리얼 Mass 가 먼 개체를 액터 대신 충돌 없는 인스턴스 표현으로 내리는 자리다.
         */
        FUNCTION( TestCallable )
        bool isHitZoneActive() const;

    private:
        PROPERTY( Category = "Ragdoll", DisplayName = "Physics Asset", Tooltip = "Bodies, joints and hit zones (*.physics.xml)" )
        AssetRef<PhysicsAsset> _physicsAssetPath;
        PROPERTY( Category = "Ragdoll", DisplayName = "Get Up Clip (Face Up)", Tooltip = "Clip played when getting up lying on the back" )
        hashed_string _getUpClipFaceUp{};
        PROPERTY( Category = "Ragdoll", DisplayName = "Get Up Clip (Face Down)", Tooltip = "Clip played when getting up lying on the front (empty: the face-up clip)" )
        hashed_string _getUpClipFaceDown{};
        PROPERTY( Category = "Ragdoll", DisplayName = "Get Up Exit State", Tooltip = "State played when the get-up clip ends (empty: stay)" )
        hashed_string _getUpExitState{};
        PROPERTY( Category = "Hit Reaction", DisplayName = "Flinch Clip", Tooltip = "Additive clip played once on a non-fatal hit (empty: none)" )
        hashed_string _flinchClip{};
        PROPERTY( Category = "Ragdoll", DisplayName = "Blend Back Seconds", Min = 0.0, Max = 3.0, Units = s )
        Duration _blendBack{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Category = "Ragdoll", DisplayName = "Settle Seconds", Min = 0.0, Units = s )
        Duration _sleep{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Category = "Ragdoll", DisplayName = "Settle Speed", Min = 0.0, Tooltip = "Bodies slower than this count as resting", Units = "m/s" )
        float32 _sleepSpeed{ 0.15f };
        PROPERTY( Category = "Hit Reaction", DisplayName = "Reaction Weight", Min = 0.0, Max = 1.0, Tooltip = "Physics blend weight right after a hit" )
        float32 _hitReactionWeight{ 0.6f };
        PROPERTY( Category = "Hit Reaction", DisplayName = "Reaction Seconds", Min = 0.0, Max = 3.0, Units = s )
        Duration _hitReaction{ Duration::fromMilliseconds( 350 ) };
        PROPERTY( Category = "Hit Reaction", DisplayName = "Flinch Seconds", Min = 0.0, Max = 3.0, Units = s )
        Duration _flinch{ Duration::fromMilliseconds( 400 ) };
        PROPERTY( Category = "Ragdoll", DisplayName = "Powered Max Torque", Min = 0.0, Units = "N*m",
                  Tooltip = "Joint motors pull the ragdoll toward the animation pose with at most this torque (0: limp ragdoll)" )
        float32 _poweredMaxTorque{ 0.0f };
        PROPERTY( Category = "Ragdoll", DisplayName = "State", ReadOnly, NoSave )
        RagdollState _state{ RagdollState::Animated };

        Subscription                 _boneRequirement;      ///< 바디 본을 유닛 본 LOD 의 핵심 본으로 지키는 구독(`requirePhysicsBones`)
        Subscription                 _controllerSuspension; ///< 래그돌 동안 쥐는 캐릭터 컨트롤러 멈춤
        Subscription                 _hitSubscription;      ///< 맞음 사건 구독(`handleHit`)
        Subscription                 _fatalHitSubscription; ///< 치명 사건 구독(`handleFatalHit`)
        SharedAssetRef<PhysicsAsset> _asset;
        PROPERTY( NoSave )
        PhysicsRagdoll _ragdoll;
        PROPERTY( NoSave )
        vector<hashed_string> _listBoneName;
        PROPERTY( NoSave )
        vector<float32> _listBodyWeight; ///< 바디마다 물리 섞임 가중치다.
        PROPERTY( CustomSave )
        vector<Countdown> _listReactionTime; ///< 바디마다 남은 맞음 반응 시간이다.
        PROPERTY( NoSave )
        vector<uint8> _listBodyDynamic; ///< 바디마다 동적이어야 하는지 나타낸다(가중치 > 0).
        PROPERTY( NoSave )
        vector<uint8> _listAppliedDynamic; ///< 바디에 실제로 적용된 종류다.
        PROPERTY( CustomSave )
        vector<uint8> _listPartialMask; ///< 부분 래그돌에 속한 바디다.
        PROPERTY( CustomSave )
        vector<float32> _listBlendStartWeight; ///< 돌아가기를 시작할 때의 바디 가중치다.
        PROPERTY( NoSave )
        vector<float32> _listBoneWeight; ///< 뼈마다 섞임 가중치다(후처리가 읽는다).
        PROPERTY( NoSave )
        vector<float4x4> _listPhysicsModel; ///< 지난 물리 프레임의 뼈 모델 공간 행렬이다(오브젝트 기준).
        PROPERTY( NoSave )
        vector<float4x4> _listAnimationModel; ///< 물리를 섞기 전 애니메이션 포즈의 뼈 모델 공간 행렬이다(파워드 래그돌 모터의 목표).
        PROPERTY( NoSave )
        vector<float3> _listKinematicStartPosition;
        PROPERTY( NoSave )
        vector<float3> _listKinematicTargetPosition;
        PROPERTY( NoSave )
        vector<quaternion> _listKinematicStartRotation;
        PROPERTY( NoSave )
        vector<quaternion> _listKinematicTargetRotation;
        PROPERTY( NoSave )
        vector<PendingImpulse> _listPendingImpulse;
        PROPERTY( NoSave )
        vector<hashed_string> _listDetachedBone; ///< 떼어 낸 뼈(절단) — 바디를 다시 지어도 떼어 둔다
        PROPERTY( NoSave )
        Pose                   _physicsPose;        ///< 후처리용 스크래치 버퍼다.
        IdentityToken          _boneNameSkeletonID; ///< `_listBoneName` 을 지은 스켈레톤의 내용 토큰(`Skeleton::getContentID`)
        AnimationPhaseTaskLink _phaseTaskLink;      ///< 같은 오브젝트의 유닛에 건 단계 작업
        PROPERTY( NoSave )
        AssetReloadWatch<PhysicsAsset> _assetReload;
        PROPERTY( CustomSave )
        optional<uint32> _flinchLayer; ///< 움찔 레이어 — 첫 맞음에 더한다
        PROPERTY( CustomSave )
        float32 _partialWeight;
        PROPERTY( CustomSave )
        float32 _sleepElapsed;
        PROPERTY( CustomSave )
        float32 _blendBackElapsed;
        PROPERTY( CustomSave )
        float32 _flinchElapsed;
        PROPERTY( NoSave )
        float32 _lastDeltaSeconds;
        PROPERTY( NoSave )
        uint8 _bHasPhysicsPose : 1;
        PROPERTY( CustomSave )
        uint8 _bAsleep : 1;
        PROPERTY( NoSave )
        uint8 _bRebuild : 1;
        PROPERTY( CustomSave )
        uint8 _bGettingUp : 1; ///< 기상 클립을 재생 중이다. 끝나면 `_getUpExitState` 로 간다.
        PROPERTY( Category = "Ragdoll", DisplayName = "Ragdoll On Fatal Hit", Tooltip = "Go ragdoll when a hit is marked fatal" )
        uint8 _bRagdollOnFatalHit : 1;
        PROPERTY( Category = "Ragdoll", DisplayName = "Auto Get Up", Tooltip = "Get up by itself once the ragdoll settles" )
        uint8 _bAutoGetUp : 1;
        PROPERTY( NoSave )
        uint8 _bMotorsDriven : 1; ///< 파워드 래그돌 모터를 켜 두었다. 래그돌을 벗어날 때 한 번 끈다.
        PROPERTY( NoSave )
        uint8 _bWeightsDirty : 1; ///< 상태가 바뀌었는데 가중치를 아직 다시 정하지 않았다(`markWeightsDirty`).
    };
} // namespace sw
