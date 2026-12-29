/**
 * @file ShooterViewComponent.h
 * @brief 플레이어의 보이는 몸 — 플레이어 컴포넌트의 상태를 읽어 자기 자리 · 요 · 애니메이터 파라미터 · 상체 레이어를 맞춥니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Movement/LocomotionMath.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AnimationClip;
    class GameObject;
    class SkeletalAnimatorComponent;

    /**
     * @brief 몸이 이번 프레임에 따르는 것입니다 — 몸이 제 틱에서 플레이어의 상태(자기 몸)나 화면 시각의 복제 표본(남의 몸, `ShooterNetPawnComponent::tryComputeRemotePose`)에서 읽는다.
     */
    struct ShooterAvatarPose
    {
        AbsolutePosition _feet{};
        float3           _velocity{ 0.0f, 0.0f, 0.0f }; ///< 수평 속도(월드, m/s)
        float32          _yaw{ 0.0f };                  ///< 보는 요(라디안)
        float32          _timeSinceShot{ MathUtil::kMaxFloat };
        uint32           _hitReactionCount{ 0 };
        float32          _gunKick{ 0.0f }; ///< 총이 반동으로 밀린 정도(0 ~ 1, `ShooterPlayerComponent::computeWeaponKick` — 자기 몸 · 남의 몸이 같은 식이다)
        uint8            _bAlive{ SW_TRUE };
        uint8            _bOnGround{ SW_TRUE };
        uint8            _bTwoHanded{ SW_FALSE };
    };

    /**
     * @class ShooterViewComponent
     * @brief 몸 프리팹(`prefabs/player_body.prefab.xml` — 스킨드 메시 · 애니메이터 · 외형과 같은 오브젝트)의 컴포넌트입니다. 플레이어가 세우고 `setPlayer` 로 잇습니다.
     * @details `TickGroup::DuringPhysics` 의 Main 모드(그 그룹의 병렬 틱이 끝난 뒤 — 플레이어가 움직인 뒤)에서 플레이어의 발 · 보는 요 · 수평 속도 · 땅 위 · 사격 · 맞음 · 쓰러짐을 읽기만 하고
     *          자기 오브젝트에만 씁니다. 애니메이션 단계 앞이라 몸 자리 · 파라미터 · 리그 슬롯이 같은 프레임의 포즈에 든다 — 리그가 월드에 고정한 대상(1인칭 시점 총의 소켓)을
     *          몸의 이번 프레임 자리로 푼다. 사격의 손 반동은 리그 슬롯 `_gunKickSlot`(총을 쥔 손을 총열 뒤로 미는 IK 노드)에 플레이어의 반동 정도를 가중치로 넣는다 —
     *          총은 그 손의 소켓에 붙어 따라가고 받치는 손은 총의 소켓을 따라간다(언리얼의 손 IK 대상에 거는 절차 반동). 그래프(`animation/ubc/adventurer.animgraph.xml`) 파라미터는 `Move`(0 서기 · 1 걷기 · 2 달리기 · 3 뒷걸음 · 4 왼쪽 ·
     *          5 오른쪽 옆걸음 · 6 공중) · `Hit`(트리거) · `Dead` · `AimWeight` · `ShootWeight` 입니다. 상체는 그래프 데이터의 레이어 둘(`Aim` · `Shoot`,
     *          마스크 `animation/masks/upper_body.bonemask.xml`)이 덮고, 이 컴포넌트는 두 가중치 파라미터만 씁니다 — 겨눈 자세는 늘, 쏘는 동작은 막 쏜 동안.
     *          맞음 · 쓰러짐 동안은 가중치를 내려 온몸 클립이 보이게 합니다. 이동 방향은 히스테리시스 +
     *          최소 유지 시간(`LocomotionDirectionFilter`)으로 골라 대각선에서 상태가 오가지 않습니다.
     *          발 미끄러짐은 재생 속도 매칭으로 줄입니다. 지금 이동 클립의 발 속도(`LocomotionSpeedUtil::computeFootSpeed`, 클립마다 한 번 측정)로 실제 수평 속도를 나눠
     *          [`_minPlayRate`, `_maxPlayRate`] 로 자른 값을 애니메이터 재생 속도로 씁니다. 범위를 넘는 몫은 같은 오브젝트의 `PoseModifierComponent` 리그
     *          (`rigs/ubc/player_body.rig.xml`)의 보폭 워핑 노드(`_strideNode`)에 `stride_scale` · 모델 공간 이동 방향으로 넣습니다. 노드가 없으면 오류입니다.
     *          왼손을 총에 붙이는 손 IK · 맞은 부위 · 래그돌은 PoseModifier · 물리 쪽이 들어오면 그 자리(무기 소켓 `MainHand.SupportHand`)를 씁니다.
     *          Main 모드(게임 스레드에서 차례로)로 돈다. 플레이어(남의 오브젝트)의 상태를 그 프레임 값 그대로 많이 읽는데, 플레이어 오브젝트도 이 그룹에
     *          틱 항목이 있어 병렬 틱의 남 읽기 검사(`GameObject::assertParallelTickRead`)에 걸린다. Main 모드는 그룹의 병렬 일이 모두 끝난 뒤라 같은 순간
     *          쓰는 워커가 없다 — 사본으로 바꾸면 몸이 한 프레임 늦게 따라간다. 플레이어마다 하나라 게임 스레드 비용은 작다(언리얼 게임 스레드 틱과 같은 자리).
     */
    REFLECT( TickMode = Main, Category = "Shooter", DisplayName = "Shooter Avatar", Tooltip = "Visible player body: follows the player and drives the animator from its movement and firing" )
    class ShooterViewComponent : public Component
    {
    public:
        REFLECT_BODY();

        /// 애니메이션 단계 앞 그룹이다. 물리 뒤 그룹에서 몸을 옮기면 그 프레임의 포즈는 지난 자리의 몸으로 풀려 있어, 시점 총을 잡은 손이 몸이 한 프레임에 간 만큼 총에서 벗어난다(`SceneFrameStep`).
        static constexpr TickGroup kTickGroup = TickGroup::DuringPhysics;

        explicit ShooterViewComponent( GameObject& owner );
        ~ShooterViewComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /**
         * @brief 따라갈 플레이어(`ShooterPlayerComponent` 를 가진 오브젝트)입니다. 몸 리그의 시선 원천(`_lookSourceObject` — 리그 대상의 `object`)에도 그 오브젝트를 겁니다.
         * @details 플레이어의 주 장면 컴포넌트가 1인칭 카메라라 리그 대상의 오프셋(카메라 앞)이 보는 곳이다. 리그가 없으면 걸지 않는다(시선 없이 몸만 따른다).
         */
        void setPlayer( GameObject* pPlayer );
        /**
         * @brief 남의 몸으로 세웁니다(네트 클라이언트) — 플레이어의 상태 대신 @p netPawnObject 의 `ShooterNetPawnComponent` 가 화면 시각으로 보간한 복제 객체 @p netObjectID 의 자세를 따릅니다.
         *        3인칭으로 세우고 몸 리그의 시선 원천을 몸 자신에게 겁니다.
         * @details 자세는 자기 몸과 같은 틱(`kTickGroup`)에서 그 프레임의 표본을 읽는다. 틱 뒤에 받은 사본을 다음 프레임에 쓰면 몸이 한 프레임 늦는다.
         */
        void setRemoteSource( const GameObject& netPawnObject, uint32 netObjectID );
        /**
         * @brief 1인칭이면 몸은 보이고 머리만 숨깁니다 — 같은 오브젝트의 리그(`PoseModifierComponent`)의 슬롯 `_firstPersonHeadSlot`(머리 `ScaleBone`)을 켜고,
         *        몸에 1인칭 시점을 알립니다(`MeshComponent::setFirstPersonViewOnObject` — 외형의 `_listFirstPersonHiddenSlot` 부품이 주 화면에서만 빠지고 그림자는 남는다). 3인칭이면 둘 다 되돌립니다.
         *        손 IK 도 바꿉니다: 1인칭은 슬롯 `_firstPersonHandsSlot`(보이는 시점 총을 잡는 노드), 3인칭은 슬롯 `_thirdPersonHandsSlot`(몸의 무기를 잡는 노드)입니다.
         * @details 몸 무기는 1인칭에서 숨기고 시점 무기(플레이어의 `ViewWeapon`)가 보인다 — 조준선과 총구가 카메라 기준이어야 하기 때문이다.
         *          리그나 슬롯이 없으면 오류로 알린다(머리를 숨기지 못하면 눈이 머리 안에 있다).
         */
        void setFirstPerson( bool bFirstPerson );
        /**
         * @brief 몸을 발 자리 @p feet 에 다시 둡니다(틱 밖 · 게임 스레드). 네트 걸음(`ShooterPlayerComponent::stepNetCommand`)은 이 몸의 틱 뒤에 발을 옮기므로 플레이어가 부릅니다.
         * @details 애니메이션 단계 앞에 몸이 이번 프레임 자리에 있어야 한다(`kTickGroup`).
         */
        void placeAtFeet( const AbsolutePosition& feet );

        /** @brief 보폭 워핑 노드에 마지막으로 넣은 배율입니다(1 = 클립 그대로). 리그가 묶이기 전에는 없다. */
        FUNCTION( Watch = "Shooter.StrideScale", Tooltip = "Stride scale the first shooter body last gave its StrideWarping node (1 = clip as is); absent until the rig is bound" )
        optional<float32> findStrideScale() const { return _strideAppliedCount != 0 ? optional<float32>( _lastStrideScale ) : nullopt; }

        /**
         * @brief 몸의 팔에 체형이 준 길이 비입니다(1 = 기본 체형) — 두 손(`_leftHandBone` · `_rightHandBone`)의 위팔 · 아래팔을 지금 포즈에서 잰 값(`Pose::findLimbLengthRatio`) 가운데 작은 쪽이다.
         * @details 시점과 무관하게 재므로 3인칭에서 체형을 바꾸고 돌아와도 새 값이다. 외형을 아직 조립하지 않았거나 체형이 포즈에 실리기 전, 손 뼈가 없으면 값이 없다.
         */
        FUNCTION( Watch = "Shooter.ArmLengthRatio", Tooltip = "Arm length ratio the body shape gives the first shooter body (1 = default); absent until the appearance is assembled and posed" )
        optional<float32> findArmLengthRatio() const;

        /** @brief 몸이 무기를 드는 외형 슬롯(`_weaponSlot`)에 아이템 @p itemID 를 끼웁니다. 외형이 없는 몸이면 아무것도 하지 않습니다. */
        void setWeaponItem( const hashed_string& itemID );
        /** @brief 몸이 든 무기 부품 오브젝트입니다. 아직 조립하지 않았거나 든 것이 없으면 nullptr 입니다. */
        const GameObject* findWeaponObject() const;
        /** @brief 몸이 무기를 드는 외형 슬롯입니다. 소켓 이름은 `ResolvedSocketTable::makeFullName` 으로 잇습니다. */
        const hashed_string& getWeaponSlot() const { return _weaponSlot; }

    private:
        /** @brief 이번 프레임에 따를 자세를 원천 @p source(`_player`)에서 읽습니다 — 남의 몸이면 복제 표본, 아니면 플레이어의 상태입니다. 읽을 것이 없으면(컴포넌트 없음 · 표본 없음) false 입니다. */
        [[nodiscard]] bool tryReadPose( const GameObject& source, ShooterAvatarPose& outPose ) const;
        /** @brief 몸 리그의 시선 원천(`_lookSourceObject` — 리그 대상의 `object`)에 @p pObject 를 겁니다. 리그가 없으면 걸지 않는다(시선 없이 몸만 따른다). */
        void linkLookSource( GameObject* pObject );
        /** @brief 지금 상태 클립의 발 속도(m/s)입니다. 서 있거나 공중이거나 이동 클립이 아니면 0 입니다(재생 속도 · 보폭을 바꾸지 않는다). */
        float32 getOrCreateLocomotionFootSpeed( const SkeletalAnimatorComponent& animator, LocomotionDirection direction );
        /** @brief 보폭 워핑 노드에 배율과 모델 공간 이동 방향(+Z 앞, +X 오른쪽)을 넣습니다. */
        void applyStrideWarping( float32 strideScale, const float2& localVelocity );
        /** @brief 지난 프레임에 그려진 몸 무기 위치(몸 공간)입니다. 몸 자리를 이번 프레임 값으로 옮기기 전에 불러야 둘이 같은 프레임이다. 든 무기가 없거나 아직 조립 전이면 없다. */
        optional<float3> findGunInBody() const;
        /** @brief 몸 무기 위치 @p gun(`findGunInBody`)로 2 차 차분을 쌓습니다. */
        void sampleGunJerk( const optional<float3>& gun, bool bMoving );
        /** @brief 몸 무기 위치 @p gun 이 반동 전 자리에서 간 거리(`_gunKickTravel`)를 잽니다. 지난 프레임에 넣은 반동이 0 이면 그 자리가 기준이 된다. */
        void sampleGunKickTravel( const optional<float3>& gun );

    private:
        PROPERTY( Category = "Avatar", DisplayName = "Player", Tooltip = "Object with the ShooterPlayerComponent this body follows" )
        GameObjectHandle _player{};
        PROPERTY( Category = "Avatar", DisplayName = "Walk Threshold", Tooltip = "Below this speed the body stands", Min = 0.0, Units = "m/s" )
        float32 _walkThreshold{ 0.4f };
        PROPERTY( Category = "Avatar", DisplayName = "Run Threshold", Tooltip = "At or above this forward speed the run clip plays", Min = 0.0, Units = "m/s" )
        float32 _runThreshold{ 3.0f };
        PROPERTY( Category = "Avatar", DisplayName = "Hit Pause", Tooltip = "Seconds the upper-body layers step aside for the hit reaction", Min = 0.0, Units = s )
        Duration _hitPause;
        PROPERTY( Category = "Avatar", DisplayName = "Turn Rate", Tooltip = "Fastest the body turns to the view direction", Min = 0.0, Units = "rad/s" )
        float32 _turnRate{ 10.0f };
        PROPERTY( Category = "Avatar", DisplayName = "Layer Blend Rate", Tooltip = "How fast the aim and shoot layer weights follow their target", Min = 0.0 )
        float32 _layerBlendRate{ 10.0f };
        PROPERTY( Required, Category = "Avatar", DisplayName = "Left Foot Bone", Tooltip = "Bone used to measure the foot speed of locomotion clips" )
        hashed_string _leftFootBone{};
        PROPERTY( Required, Category = "Avatar", DisplayName = "Right Foot Bone", Tooltip = "Bone used to measure the foot speed of locomotion clips" )
        hashed_string _rightFootBone{};
        PROPERTY( Required, Category = "Avatar", DisplayName = "Left Hand Bone", Tooltip = "End bone of the left arm; its body shape length ratio pulls the view weapon in first person" )
        hashed_string _leftHandBone{};
        PROPERTY( Required, Category = "Avatar", DisplayName = "Right Hand Bone", Tooltip = "End bone of the right arm; its body shape length ratio pulls the view weapon in first person" )
        hashed_string _rightHandBone{};
        PROPERTY( Category = "Avatar", DisplayName = "Min Play Rate", Tooltip = "Slowest play rate speed matching may choose", Min = 0.0 )
        float32 _minPlayRate{ 0.6f };
        PROPERTY( Category = "Avatar", DisplayName = "Max Play Rate", Tooltip = "Fastest play rate speed matching may choose", Min = 0.0 )
        float32 _maxPlayRate{ 1.8f };
        PROPERTY( Category = "Avatar", DisplayName = "Min Locomotion Foot Speed", Tooltip = "A clip whose feet move slower than this is not a locomotion clip and keeps its play rate", Min = 0.0, Units = "m/s" )
        float32 _minLocomotionFootSpeed{ 0.3f };
        PROPERTY( Category = "First Person", DisplayName = "Head Rig Slot", Tooltip = "Rig weight slot of the ScaleBone node that hides the head in first person" )
        hashed_string _firstPersonHeadSlot{};
        PROPERTY( Category = "First Person", DisplayName = "First Person Hands Slot", Tooltip = "Rig weight slot of the IK nodes that hold the view weapon; on only in first person" )
        hashed_string _firstPersonHandsSlot{};
        PROPERTY( Category = "First Person", DisplayName = "Third Person Hands Slot", Tooltip = "Rig weight slot of the IK nodes that hold the body's weapon; on only in third person" )
        hashed_string _thirdPersonHandsSlot{};
        PROPERTY( Required, Category = "Avatar", DisplayName = "Two Hand Hold Slot", Tooltip = "Rig weight slot of the IK node that puts the right hand at the shouldered two-handed hold; on while aiming a two-handed weapon" )
        hashed_string _twoHandHoldSlot{};
        PROPERTY( Required, Category = "Avatar", DisplayName = "Gun Kick Slot", Tooltip = "Rig weight slot of the IK node that pushes the gun hand back along the barrel; its weight is the recoil kick of the last shot" )
        hashed_string _gunKickSlot{};
        PROPERTY( Required, Category = "Avatar", DisplayName = "Stride Node", Tooltip = "StrideWarping node of this body's pose modifier rig that takes the rest of the speed matching" )
        hashed_string _strideNode{};
        PROPERTY( Required, Category = "Avatar", DisplayName = "Look Source Object", Tooltip = "Object name of the rig target the player object is bound to (its camera drives the look-at)" )
        hashed_string _lookSourceObject{};
        PROPERTY( DefaultName, Category = "Avatar", DisplayName = "Weapon Slot", Tooltip = "Appearance slot of the weapon this body holds" )
        hashed_string _weaponSlot{ "MainHand" };

        PROPERTY( Transient )
        LocomotionDirectionFilter _locomotion;
        PROPERTY( Transient )
        unordered_map<const AnimationClip*, float32> _mapClipFootSpeed; ///< 클립마다 한 번 측정한 본 비율 없는 몸의 발 속도(m/s) — 쓸 때 다리 길이 비를 곱한다

        PROPERTY( Transient )
        float32 _aimWeight;
        PROPERTY( Transient )
        float32 _shootWeight;
        PROPERTY( Transient )
        Countdown _hitTimer;
        PROPERTY( Transient )
        float32 _bodyYaw; ///< 몸이 보는 요 — 시점을 각속도 상한으로 따라간다
        PROPERTY( Transient )
        float32 _lastStrideScale;
        // 리그가 준비돼 보폭 워핑 값을 실제로 넣은 프레임 수다. 0 이면 리그가 메시에 아직 묶이지 않았다(`isRigReady` 전 프레임은 넣지 않는다).
        PROPERTY( Transient, ReadOnly, Watch = "Shooter.StrideAppliedCount", Tooltip = "Frames the first shooter body gave its StrideWarping node a value (0 while the rig is not bound to the mesh)" )
        uint32 _strideAppliedCount{ 0 };
        PROPERTY( Transient )
        uint32 _lastHitReaction;
        PROPERTY( Transient )
        float3 _gunPrevious; ///< 지난 표본의 몸 무기 위치(몸 공간)
        PROPERTY( Transient )
        float3 _gunBeforePrevious; ///< 그 앞 표본
        PROPERTY( Transient )
        uint32 _gunSampleCount; ///< 이번 걸음의 표본 수(2 차 차분은 셋째부터)
        // 이번 걸음 동안(서면 비운다) 몸 무기(외형 `_weaponSlot` 부품)의 몸 공간 위치 2 차 차분 |p(t) - 2p(t-1) + p(t-2)| 의 최댓값(m)이다. 감시 값만 읽어 getter 없이 올린다.
        // 걷기 클립 · 리그가 주는 매끄러운 흔들림은 프레임당 수 mm 아래이고, 프레임마다 오가는 떨림은 진폭의 4 배로 드러난다. 몸 공간이라 몸이 걷는 속도는 들지 않는다.
        PROPERTY( Transient, ReadOnly, Watch = "Shooter.GunJerkMax", Units = m,
                  Tooltip = "Largest frame-to-frame second difference of the first shooter body's weapon position in body space during the current walk (m; 0 while standing)" )
        float32 _gunJerkMax{ 0.0f };
        PROPERTY( Transient )
        float3 _gunRest; ///< 반동이 없던 마지막 프레임의 몸 무기 위치(몸 공간)
        PROPERTY( Transient )
        float32 _appliedGunKick; ///< 지난 틱에 리그 슬롯에 넣은 반동 — 지금 읽는 몸 무기 위치는 그 값으로 푼 포즈의 것이다
        // 몸 무기는 총을 쥔 손의 소켓에 붙어 있어 이 거리가 곧 반동으로 손이 간 거리다(1인칭은 손이 시점 총을 따라가므로 시점 총이 밀린 거리). 감시 값만 읽어 getter 없이 올린다.
        PROPERTY( Transient, ReadOnly, Watch = "Shooter.GunKickTravel", Units = m,
                  Tooltip = "How far recoil has moved the first shooter body's weapon (the hand holding it) from where it rested before the shot, in body space (m; 0 without a kick)" )
        float32 _gunKickTravel{ 0.0f };
        PROPERTY( Transient )
        optional<uint32> _remoteNetObjectID; ///< 남의 몸이면 따르는 복제 객체(`setRemoteSource`). 없으면 자기 몸이라 플레이어의 상태를 읽는다
        PROPERTY( Transient )
        uint8 _bYawReady : 1;
        PROPERTY( Transient )
        uint8 _bStrideErrorShown : 1; ///< 노드가 없다는 오류를 한 번만 남긴다
        PROPERTY( Transient )
        uint8                  _bFirstPerson : 1; ///< 마지막 `setFirstPerson` 값(틱 뒤로 미룬 알림이 읽는다)
        [[maybe_unused]] uint8 _reserved     : 5;
    };
} // namespace sw
