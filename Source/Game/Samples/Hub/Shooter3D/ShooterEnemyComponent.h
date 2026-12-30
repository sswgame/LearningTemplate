/**
 * @file ShooterEnemyComponent.h
 * @brief 스켈레톤 적 하나(폰) — 땅에서 일어나 AI 조종자의 의도대로 걸어오고, 휘두르기 버튼이 눌리면 휘두르고, 맞으면 움찔하고, 쓰러집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/IHealthSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AnimationNotifyInfo;
    class GameObjectManager;
    enum class PawnAutoPossess : uint8;
    class ShooterGameModeComponent;
    struct ShooterPlayerView;
    class StateIO;

    /** @brief 적 하나의 행동 단계입니다. */
    ENUM()
    enum class ShooterEnemyPhase : uint8
    {
        Rising = 0, ///< 땅에서 일어나는 중(스폰 클립) — 움직이지 않는다
        Chasing,    ///< 플레이어 쪽으로 온다
        Attacking,  ///< 휘두르는 중 — 클립의 맞는 알림(`_attackHitEvent`)이 오면 손이 닿을 때 플레이어를 때린다. 연사가 있는 적(보스)은 같은 단계에서 서서 쏜다
        Staggered,  ///< 맞아 움찔 — 잠깐 멈춘다
        Dying,      ///< 쓰러지는 중 — 시체 시간이 지나면 디렉터가 걷는다
        Count,
    };

    /** @brief 시체를 누가 쥐고 있는지입니다. 쥔 시체는 걷지 않고, 한 번에 하나만 쥡니다. */
    ENUM()
    enum class ShooterCorpseGrip : uint8
    {
        Free = 0,
        Trapped, ///< 부비트랩을 걸었다
        Carried, ///< 플레이어가 옮기는 중이라 보이지 않는다
    };

    /**
     * @class ShooterEnemyComponent
     * @brief 적 프리팹(`prefabs/shooter_3d/quad_shell.prefab.xml` · `trilobite.prefab.xml` · `skeleton.prefab.xml` — 종류마다 하나)의 규칙 컴포넌트입니다. 디렉터가 틱 뒤에 스폰하고 `launch` 로 위치 · 체력 · 속도를 줍니다.
     * @details 몸(같은 오브젝트의 `SkeletalMeshComponent`) · 애니메이터 · 외형(`CharacterAppearanceComponent`, 디렉터가 프리셋 · 씨앗을 고른다) · 폰(`PawnComponent`:
     *          버튼 `Attack`, 자동 빙의 `AI` → `ShooterEnemyAIControllerComponent`) · 몸 이동(`ShooterBodyMovementComponent` — 플레이어와 같은 이동)과 같은 오브젝트입니다.
     *          판단(쫓기 · 멈추기 · 휘두를지)은 AI 조종자가 하고, 여기는 폰의 의도만 읽습니다: 쫓는 단계에서 몸 이동을 한 걸음 부르고, 몸 요를 조종 요 쪽으로 돌리고,
     *          `Attack` 이 눌려 있으면 휘두르기 간격마다 휘두릅니다. 기본 틱 그룹(`DuringPhysics`)에서 디렉터가 적은 플레이어 위치 · 막는 상자를 읽고 자기 오브젝트에만
     *          씁니다(위치 · 요 · 애니메이터 파라미터 · HP 바 — 체력 원천 알림 `notifyHealthChanged`). 내비메시 에이전트(`SteerOnly`)는 그 위치를 다음 갱신에서 받는다.
     *          애니메이터 그래프(`animation/skeleton_warrior/skeleton.animgraph.xml`)는 파라미터 `Move`(0 서기 · 1 걷기 · 2 달리기) ·
     *          `Attack` · `Hit`(트리거) · `Dead` 로 움직입니다. 플레이어를 때리는 것은 다른 오브젝트에 쓰는 일이라 틱 뒤로 미룹니다.
     *          휘두름이 맞는 시각은 클립 데이터다 — 클립 알림 `Impact` → 알림 표(`characters/skeleton_minion/skeleton_minion.notifies.xml`)의 `AbilityEvent` →
     *          알림 사건(`GameObjectEvents::_animationNotify`)이 이벤트 `_attackHitEvent` 를 주면 다음 틱에 손이 닿는지 보고 때린다. 휘두름이 끝날 때까지 이벤트가 없으면 데이터 오류로 알린다.
     *          맞음은 플레이어의 물리 질의 히트스캔이 틱 뒤에 `CharacterHitResult::deliverHit` 으로 보낸다(맞음 사건 `GameObjectEvents::_hitReceived`). 히트박스는 같은 오브젝트의
     *          `RagdollComponent`(물리 에셋 `skeleton_warrior.physics.xml` — 뼈마다 바디와 히트 존 배율)이고, 피해는 기본 피해 × 히트 존 배율이다.
     *          쓰러지면 치명 사건을 낸다(`CharacterHitResult::deliverFatalHit`). 래그돌이 맞은 바디에 충격량을 받으며 넘어가고, 절단이 있는 해골은 맞은 영역이 떨어진다. 쓰러지지 않은 맞음의 몸 흔들림은 래그돌 컴포넌트가 같은 맞음으로 스스로 한다.
     *          `_radius` · `_height` 는 몸 이동 · 내비 에이전트 · 자동 조준이 쓰는 몸 크기다(판정에는 쓰지 않는다).
     *          연사(`_burstRange` 가 0 보다 큰 적 — 보스의 전용 공격): 손이 닿지 않는 거리의 플레이어가 사거리 안에 보이면 `_burstInterval` 마다 서서 겨눈 뒤(`_burstWindup`) `_burstShotCount` 발을 쏜다.
     *          발마다 그때의 선을 다시 보아 막는 상자 뒤로 들어간 플레이어는 맞지 않는다(데스티니 · 디비전의 보스 사격처럼 예고 동안 엄폐로 피한다). 발 시각은 연사 속도 데이터다 — 총은 클립 알림이 아니라
     *          발사 간격이 정한다(플레이어 무기와 같다). 그래프는 `Burst` 트리거를 선언한다(`trilobite_boss.animgraph.xml`). 복제 모습은 같은 거리 규칙(`isBurstDistance`)으로 클립을 고른다.
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Enemy", Tooltip = "Skeleton enemy that rises, walks to the player, swings, staggers when hit and collapses" )
    class ShooterEnemyComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 적은 감독이 다시 세우는 파생 오브젝트라 상태 칸을 자기 코덱 바이트(`serializeState`)에 싣는다 — 상태 코덱이 감독 오브젝트의 바이트에 세운 몸마다 그 바이트를 싣는다. */
        static constexpr bool kStateBytesRoot = true;

        explicit ShooterEnemyComponent( GameObject& owner );
        ~ShooterEnemyComponent() override = default;

        /** @brief @p handle 오브젝트의 적 컴포넌트입니다. 오브젝트나 컴포넌트가 없으면 nullptr 입니다. */
        static ShooterEnemyComponent* findOn( const GameObjectManager& manager, GameObjectHandle handle );

        void onTick( TickContext& context ) override;
        /**
         * @brief 풀 반환: 아직 `launch` 하지 않은 적으로 돌립니다 — 체력 · 단계 · 휘두름 · 복제 표시 · 넷 번호를 비우고, 복제 모습이 끈 폰의 자동 빙의를 되돌립니다.
         * @details 자리 · 요 · 빠르기 · 디렉터는 다음 `launch` 가 정한다. 래그돌 · 애니메이터 · 외형 · 폰은 각자 되돌린다.
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /**
         * @brief 스폰합니다 — 디렉터 · 발 위치 · 요 · 체력 · 속도(게임 스레드).
         * @return 체력이 범위 밖(1 보다 작음)이라 거절되면 false 이다. 거절하면 아무것도 바꾸지 않으므로 부르는 쪽이 오브젝트를 정리한다(체력을 올려 대신 서지 않는다).
         */
        [[nodiscard]] bool launch( GameObjectHandle gameMode, const AbsolutePosition& position, float32 yaw, float32 health, float32 speed );
        /**
         * @brief 다음 틱 결과를 바꾸는 상태(체력 상한 · 상태 칸 · 같은 오브젝트의 몸 이동)의 코덱 본문입니다(`ComponentStateCodec`, 게임 인스턴스가 등록).
         * @details 애니메이터 · 래그돌 · 폰의 조종 상태는 그 컴포넌트의 코덱이 싣는다. 붙지 않은 적 · 복제 모습은 실을 것이 없다(빈 바이트).
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );
        /** @brief 코덱이 다시 세운 적에 준 바이트는 감독이 `launchRestored` 를 부를 때까지 `_restore` 가 든다(`launch` 가 아니라 받은 값으로 붙는다). */
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 읽은 값으로 게임 모드(`getGameMode`)에 붙습니다. */
        void onStateApplied( bool bRestored ) override;
        /**
         * @brief 코덱이 준 상태로 붙습니다(복원한 감독, 게임 스레드). `launch` 와 같이 붙지만 단계 · 쿨다운 · 몸 이동은 읽은 값에서 잇는다.
         * @details 적은 `onBeginPlay` 가 아니라 감독이 부르는 이 함수에서 첫 값을 받으므로 시작에서 가를 스폰 초기화가 없다.
         *          몸 상태는 감독이 몸을 꾸민 뒤 다음 시작 단계 앞에 온다(`GameObjectManager::restoreDerivedStates`). 아직 오지 않았으면 받는 때에 붙는다.
         * @return 와 있던 바이트를 읽지 못하면 false 이다. 부르는 쪽이 오브젝트를 걷는다(새 판의 값으로 대신 서지 않는다).
         */
        [[nodiscard]] bool launchRestored( GameObjectHandle gameMode );
        /**
         * @brief 네트 클라이언트의 복제 모습으로 세웁니다(게임 스레드). 규칙은 돌지 않는다 — 판단 · 맞음은 서버 몫이고, 자리 · 단계 · 체력을 서버가 보낸 값으로 받아(`setReplicatedPose` · `setReplicatedHealth`) 그리기와 히트박스만 맡는다.
         * @details 언리얼의 Simulated Proxy 자리다. 폰의 자동 빙의는 끈다(AI 조종자가 서지 않는다).
         */
        void launchReplica( GameObjectHandle gameMode, const AbsolutePosition& position, float32 yaw );
        /** @brief 복제 모습의 이번 프레임 자리 · 속도 · 요 · 단계입니다(감독이 화면 시각의 표본으로 부른다). 속도는 두 스냅샷에서 낸 것이다 — 화면 자리 차이로 재지 않는다. */
        void setReplicatedPose( const AbsolutePosition& position, const float3& velocity, float32 yaw, ShooterEnemyPhase phase );

        /** @brief 복제 모습의 체력을 서버 값으로 맞춥니다(게임 스레드). 달라졌으면 HP 바에 알립니다. */
        void setReplicatedHealth( float32 health, float32 maxHealth );

        bool isAlive() const { return _bLaunched == SW_TRUE && _healthStateMachine.isAlive(); }
        bool isDead() const { return _bLaunched == SW_TRUE && _healthStateMachine.isAlive() == false; }
        /** @brief 체력 원천의 읽기입니다 — 쓰러짐은 `isDead()`. */
        HealthReading getHealthReading() const;
        /**
         * @brief 무기 판정이 맞혔습니다(`IHittable` 포트의 몸통, 틱 밖 · 게임 스레드). 기본 피해 × 히트 존 배율을 깎고, 쓰러지면 치명 사건을 내 래그돌로 넘깁니다.
         */
        void receiveHit( const HitInfo& hit );
        /** @brief 탄이 스쳐 갔습니다(제압 사격). 쫓는 중이면 움찔해 멈춥니다. 게임 스레드, 틱 밖. */
        void suppress();
        /** @brief 쓰러진 뒤 시체 시간이 지나 걷어도 되면 true 입니다. */
        bool isRemovable() const { return isDead() && _corpseGrip == ShooterCorpseGrip::Free && _phaseTime >= _corpse.toSecondsFloat32(); }
        /** @brief 아직 아무도 쥐지 않은 시체면 true 입니다. */
        bool isLooseCorpse() const { return isDead() && _corpseGrip == ShooterCorpseGrip::Free && isRemovable() == false; }
        /** @brief 쓰러진 지 @p delay 가 지났고 아직 아무도 보지 못한 드러난 시체면 true 입니다. */
        bool canFindCorpse( const Duration& delay ) const { return isLooseCorpse() && _bCorpseFound == SW_FALSE && _phaseTime >= delay.toSecondsFloat32(); }
        void markCorpseDiscovered() { _bCorpseFound = SW_TRUE; }
        /** @brief 몸을 선 자리에 묶습니다(난입 저격수). 풀에 돌려줄 때 풉니다. 게임 스레드, 틱 밖. */
        void holdPosition();
        /** @brief 시체에 부비트랩을 겁니다. 게임 스레드, 틱 밖. */
        void trapCorpse() { _corpseGrip = ShooterCorpseGrip::Trapped; }
        /** @brief 걸었던 부비트랩이 없어졌습니다. 옮기는 중인 시체에는 아무것도 하지 않습니다. 게임 스레드, 틱 밖. */
        void releaseTrap();
        /** @brief 시체를 듭니다(메시를 감춥니다). 게임 스레드, 틱 밖. */
        void pickUpCorpse();
        /** @brief 든 시체를 @p position 에 내려놓습니다(시체 시간은 처음부터). 들고 있지 않으면 아무것도 하지 않습니다. 게임 스레드, 틱 밖. */
        void dropCorpse( const AbsolutePosition& position );
        FUNCTION( Watch = "Shooter.EnemyPhase", Tooltip = "What the shooter enemy on target is doing (Rising, Chasing, Attacking, Staggered, Dying)" )
        ShooterEnemyPhase getPhase() const { return _phase; }
        FUNCTION( Watch = "Shooter.EnemyHealth", Tooltip = "Health of the shooter enemy on target" )
        float32 getHealth() const { return _healthStateMachine.getHealth(); }
        float32 getYaw() const { return _yaw; }
        /** @brief 발 위치입니다(몸 이동의 위치 — 틱마다 옮겨 적는다). */
        AbsolutePosition getPosition() const { return AbsolutePosition{ _position }; }
        float32          getRadius() const { return _radius; }
        float32          getHeight() const { return _height; }
        /** @brief 발에서 겨눌 몸통까지의 높이(m)입니다. 다리로 선 큰 적은 몸통이 사람 키 위에 있어 종류마다 다르다. */
        float32 getChestHeight() const { return _height * _chestFraction; }
        /** @brief 휘두르기를 시작하고 맞히는 거리입니다(AI 조종자가 `Attack` 을 누르는 거리). */
        float32 getReach() const { return _reach; }
        /** @brief 공격(휘두르기 · 연사)을 시작하는 거리입니다 — 손 닿는 거리와 연사 사거리 중 큰 쪽. AI 조종자가 이 안에서 `Attack` 을 누르고 있고, 어느 공격인지는 폰의 규칙이 거리로 정합니다. */
        float32 getAttackRange() const { return _burstRange > _reach ? _burstRange : _reach; }
        /** @brief 손 닿는 거리의 이 비율 안이면 멈춰 섭니다(내비 에이전트 정지 거리와 AI 조종자가 같이 읽습니다). */
        float32 getStopFraction() const { return _stopFraction; }
        /** @brief 복제 객체 번호입니다(감독이 스폰할 때 매깁니다). 랙 보정 · 맞음 주장이 이 번호로 적을 가리킵니다. */
        uint32 getNetObjectID() const { return _netObjectID; }
        void   setNetObjectID( uint32 netObjectID ) { _netObjectID = netObjectID; }

    protected:
        /** @brief 맞음 · 애니메이션 알림 사건을 구독합니다. */
        void onRegister( GameObjectManager& manager ) override;

    private:
        /** @brief 휘두름 클립의 맞는 알림(`_attackHitEvent`, `GameObjectEvents::_animationNotify`)을 받습니다(게임 스레드, 애니메이션 평가 뒤). 휘두르는 중이면 다음 틱이 맞힘을 처리합니다. */
        void handleAnimationNotify( const AnimationNotifyInfo& notify );
        /** @brief 체력을 깎고 움찔하거나 쓰러진다(틱 밖 · 게임 스레드). 이번 피해로 쓰러졌으면 true 입니다(이미 쓰러졌으면 false). */
        [[nodiscard]] bool applyDamage( float32 amount );
        void               enterPhase( ShooterEnemyPhase phase );
        /** @brief 지금 칸(자리 · 요 · 빠르기 · 단계)으로 씬 자리 · HP 바 · 몸 이동 · 내비 에이전트를 맞추고 붙었다고 적습니다(`launch` · `launchRestored` 의 끝). 조종 회전은 `launch` 만 정한다. */
        void finishLaunch( GameObjectHandle gameMode );
        /** @brief 복제 모습의 한 틱입니다 — 받은 자리를 씬에 옮기고 애니메이터를 맞춥니다. */
        void updateReplica( float32 step );
        /** @brief 지금 자리 · 요를 씬 컴포넌트에 옮깁니다(자기 오브젝트). */
        void syncSceneTransform();
        /** @brief 같은 오브젝트의 애니메이터 파라미터를 씁니다. 수평 속력 @p horizontalSpeed 로 정지 · 걷기 · 달리기를 고릅니다(자기 오브젝트). */
        void updateAnimator( float32 horizontalSpeed );
        /** @brief 플레이어를 때리는 것을 틱 뒤로 미룹니다. */
        void requestPlayerDamage( GameObjectHandle player ) const;
        /** @brief 이 월드에서 가장 가까운 플레이어가 연사 띠 안이면 true 입니다(게임 스레드 · 틱 밖 — 복제 모습이 공격 클립을 고른다). */
        bool isNearestPlayerInBurstBand() const;
        /** @brief 연사의 총구(절대) — 몸통 높이입니다. */
        float3 computeBurstMuzzle() const { return _position + float3{ 0.0f, getChestHeight(), 0.0f }; }
        /** @brief 이번 틱까지 나갔어야 할 발을 냅니다. 발마다 @p gameMode 의 막는 상자로 선을 보고, 맞힘 · 궤적은 틱 뒤로 미룹니다. */
        void stepBurst( const ShooterGameModeComponent& gameMode, const ShooterPlayerView& target );
        /** @brief 연사 한 발입니다(틱 뒤 · 게임 스레드) — 궤적을 그리고, @p damage 가 0 보다 크면(선이 트였다) 플레이어를 깎습니다. */
        void fireBurstShot( GameObjectManager& manager, GameObjectHandle player, float32 damage );
        /**
         * @brief 쓰러질 때 외형의 소켓 부품 가운데 강체(`RigidBodyComponent`)가 있는 것(무기 · 방패 프리팹)을 물리로 뗍니다(틱 뒤 · 게임 스레드).
         * @details 어느 부품을 떨어뜨릴지는 데이터(부품 프리팹에 강체가 있는가)가 정한다. 뗀 부품은 시체와 함께 외형이 걷는다(`despawnParts`).
         */
        void requestDropSocketParts() const;
        /**
         * @brief 거리 @p distance 의 플레이어를 연사로 쏘는 띠 안이면 true 입니다 — 손 닿는 거리 @p reach 이상, 사거리 @p burstRange 이하. 사거리 0 은 연사가 없는 적입니다.
         * @details 서버의 시작 판단과 복제 모습의 클립 고르기가 같이 쓴다(공격 종류를 따로 복제하지 않는다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isBurstDistance( float32 distance, float32 reach, float32 burstRange ) { return burstRange > 0.0f && reach <= distance && distance <= burstRange; }
        /** @brief 연사를 시작한 지 @p elapsed 에 나갔어야 할 발 수입니다(0 .. @p shotCount). 예고 @p windup 이 지나면 첫 발, 그 뒤 @p shotInterval 마다 한 발입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static int32 countBurstShotsDue( GameSeconds elapsed, Duration windup, Duration shotInterval, int32 shotCount );

    private:
        Subscription _notifySubscription; ///< 애니메이션 알림 사건 구독(`handleAnimationNotify`)
        Subscription _bodySuspension;     ///< 쫓지 않는 동안의 몸 멈춤(`ShooterBodyMovementComponent::suspend`)
        Subscription _positionHold;       ///< `holdPosition` 의 몸 멈춤. 감독이 몸을 세울 때마다 종류를 보고 다시 건다
        PROPERTY( CustomSave )
        DeferredStateRestore _restore; ///< 코덱이 주고 `launchRestored` 가 아직 입히지 않은 상태. 열기는 `launchRestored`, 닫기는 풀 반환이다
        PROPERTY( Category = "Enemy", DisplayName = "Radius", Tooltip = "Capsule radius of the hit box and the body", Min = 0.0, Units = m )
        float32 _radius{ 0.45f };
        PROPERTY( Category = "Enemy", DisplayName = "Height", Tooltip = "Top of the hit capsule above the feet", Min = 0.0, Units = m )
        float32 _height{ 2.0f };
        PROPERTY( Category = "Enemy", DisplayName = "Chest Fraction", Tooltip = "Where the torso is, as a fraction of the height - auto play, aim assist and the aim cheat aim here", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _chestFraction{ 0.55f };
        PROPERTY( Category = "Enemy", DisplayName = "Reach", Tooltip = "Starts a swing inside this distance", Min = 0.0, Units = m )
        float32 _reach{ 1.7f };
        PROPERTY( Category = "Enemy", DisplayName = "Stop Fraction", Tooltip = "Fraction of the reach at which the enemy stops walking (navmesh stopping distance and AI stop)", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _stopFraction{ 0.85f };
        PROPERTY( Category = "Enemy", DisplayName = "Damage", Tooltip = "Damage per swing that lands", Min = 0.0 )
        float32 _damage{ 9.0f };
        PROPERTY( Category = "Enemy", DisplayName = "Attack Interval", Tooltip = "Seconds between swings", Min = 0.0, Units = s )
        Duration _attackInterval{ Duration::fromMilliseconds( 1500 ) };
        PROPERTY( Category = "Enemy", DisplayName = "Attack Hit Event", Tooltip = "Gameplay event (notify table) the swing clip sends when the blade lands" )
        hashed_string _attackHitEvent{};
        PROPERTY( Category = "Enemy", DisplayName = "Attack Length", Tooltip = "Seconds the swing locks movement", Min = 0.0, Units = s )
        Duration _attackLength{ Duration::fromSeconds( 1 ) };
        PROPERTY( Category = "Enemy", DisplayName = "Rise Time", Tooltip = "Seconds spent rising from the ground before chasing", Min = 0.0, Units = s )
        Duration _rise{ Duration::fromMilliseconds( 1600 ) };
        PROPERTY( Category = "Enemy", DisplayName = "Stagger Time", Tooltip = "Seconds a hit stops the enemy", Min = 0.0, Units = s )
        Duration _stagger{ Duration::fromMilliseconds( 400 ) };
        PROPERTY( Category = "Enemy", DisplayName = "Corpse Time", Tooltip = "Seconds the body stays after collapsing", Min = 0.0, Units = s )
        Duration _corpse{ Duration::fromSeconds( 3 ) };
        PROPERTY( Category = "Enemy", DisplayName = "Run Speed", Tooltip = "At or above this chase speed the run clip plays instead of the walk", Min = 0.0, Units = "m/s" )
        float32 _runSpeed{ 3.2f };
        PROPERTY( Category = "Enemy", DisplayName = "Turn Rate", Tooltip = "How fast the body turns to the control yaw", Min = 0.0, Units = "rad/s" )
        float32 _turnRate{ 6.0f };
        PROPERTY( Category = "Enemy", DisplayName = "Walk Clip Speed", Tooltip = "Below this speed the standing clip plays", Min = 0.0, Units = "m/s" )
        float32 _walkClipSpeed{ 0.3f };
        PROPERTY( Category = "Burst", DisplayName = "Burst Range", Tooltip = "Fires bursts at a player between the reach and this distance with a clear line (0: no burst; an enemy with a burst needs the Burst trigger in its animation graph)", Min = 0.0, Units = m )
        float32 _burstRange{ 0.0f };
        PROPERTY( Category = "Burst", DisplayName = "Burst Damage", Tooltip = "Damage of each shot of a burst that has a clear line to the player", Min = 0.0 )
        float32 _burstDamage{ 2.0f };
        PROPERTY( Category = "Burst", DisplayName = "Burst Shots", Tooltip = "Shots in one burst", Min = 1, Max = 32 )
        int32 _burstShotCount{ 5 };
        PROPERTY( Category = "Burst", DisplayName = "Burst Shot Interval", Tooltip = "Seconds between the shots of a burst", Min = 0.01, Units = s )
        Duration _burstShotInterval{ Duration::fromMilliseconds( 120 ) };
        PROPERTY( Category = "Burst", DisplayName = "Burst Windup", Tooltip = "Seconds the enemy stands aiming before the first shot (the tell - time to reach cover)", Min = 0.0, Units = s )
        Duration _burstWindup{ Duration::fromMilliseconds( 700 ) };
        PROPERTY( Category = "Burst", DisplayName = "Burst Interval", Tooltip = "Seconds between bursts", Min = 0.0, Units = s )
        Duration _burstInterval{ Duration::fromSeconds( 5 ) };
        PROPERTY( Category = "Burst", DisplayName = "Burst Target Height", Tooltip = "Height above the player's feet the shots aim at", Min = 0.0, Units = m )
        float32 _burstTargetHeight{ 1.1f };
        PROPERTY( Category = "Burst", DisplayName = "Burst Tracer Color", Tooltip = "Linear HDR color of the shot lines" )
        float4 _burstTracerColor{ 3.0f, 0.7f, 0.3f, 1.0f };

        // 다음 틱 결과를 바꾸는 칸은 상태 칸이다. 코덱(`serializeState`)이 싣고 감독이 다시 세운 몸에 입힌다(`launchRestored`).
        // 싣지 않는 칸은 붙을 때 다시 정하는 것(넷 번호 · 붙음)과 복제 모습의 값이다.
        PROPERTY( RuntimeState )
        float3 _position{ 0.0f, 0.0f, 0.0f }; ///< 발(절대)
        PROPERTY( RuntimeState )
        float32 _yaw{ 0.0f };
        PROPERTY( NoSave )
        float3 _replicaVelocity; ///< 복제 모습 — 두 스냅샷에서 낸 속도(걷기 클립을 고르는 빠르기)
        PROPERTY( RuntimeState )
        HealthStateMachine _healthStateMachine{}; ///< 체력(플레이어와 같은 Base 체력 — 실드 · 회복 · 기절은 쓰지 않는다)
        PROPERTY( RuntimeState )
        float32 _speed{ 3.0f };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _phaseTime{ 0.0f };
        PROPERTY( RuntimeState )
        Countdown _attackCooldown{}; ///< 휘두르기 간격(늦음을 잇는다)
        PROPERTY( RuntimeState )
        Countdown _burstCooldown{}; ///< 연사 간격(늦음을 잇는다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _burstShotsFired{ 0 }; ///< 이번 연사에서 나간 발 수
        PROPERTY( NoSave )
        uint32 _netObjectID; ///< 복제 객체 번호(0 은 아직 없음)
        PROPERTY( RuntimeState )
        ShooterEnemyPhase _phase{ ShooterEnemyPhase::Rising };
        PROPERTY( NoSave )
        PawnAutoPossess _autoPossessBeforeReplica; ///< 복제 모습이 끄기 전의 폰 자동 빙의(`launchReplica` — 풀 반환이 되돌린다)
        PROPERTY( NoSave )
        SceneTransformSlotRef _transform; ///< 자기 루트
        PROPERTY( NoSave )
        uint8 _bLaunched : 1; ///< 판에 나섰다(`launch` · `launchReplica`). 런타임은 `isAlive` · `isDead` 로 읽고 테스트는 반사 칸으로 읽는다
        PROPERTY( RuntimeState )
        uint8 _bHitPending : 1; ///< 다음 틱에 애니메이터에 Hit 트리거를 건다
        PROPERTY( RuntimeState )
        uint8 _bAttackLanded : 1; ///< 이번 휘두름이 이미 맞았다
        PROPERTY( RuntimeState )
        uint8 _bAttackStarting : 1; ///< 다음 틱에 애니메이터에 Attack 트리거를 건다
        PROPERTY( RuntimeState )
        uint8 _bAttackHitReceived : 1; ///< 이번 휘두름의 맞는 알림을 받았다(다음 틱이 맞힘을 처리한다)
        PROPERTY( RuntimeState )
        uint8 _bHitEventMissingReported : 1; ///< 맞는 알림 없이 끝난 휘두름을 이미 오류로 알렸다(한 번만)
        PROPERTY( NoSave )
        uint8 _bReplica : 1; ///< 네트 클라이언트의 복제 모습이다(규칙이 돌지 않는다). 런타임만 읽어 getter 가 없고 테스트는 반사 칸으로 읽는다
        PROPERTY( RuntimeState )
        uint8 _bBurst : 1; ///< 이번 공격(`Attacking`)이 휘두르기가 아니라 연사다
        PROPERTY( RuntimeState )
        ShooterCorpseGrip _corpseGrip{ ShooterCorpseGrip::Free };
        PROPERTY( RuntimeState )
        uint8 _bCorpseFound{ SW_FALSE };

    private:
        PROPERTY( Interface = IHealthSource )
        HealthSourcePort<ShooterEnemyComponent> _healthSourcePort{ *this };
        PROPERTY( Interface = IHittable )
        HitReceiverPort<ShooterEnemyComponent> _hitReceiverPort{ *this };
    };
} // namespace sw
