#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Character/Socket/SocketAttachmentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Combat/CombatAnimationParameter.h"
#include "Game/Framework/Runtime/Character/Combat/FlashReactionComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

namespace sw
{
    namespace
    {
        struct ShooterEnemyComponentInternal
        {
            static constexpr float32 kMaxStepTime      = 0.1f; ///< 긴 프레임을 자른다
            static constexpr float32 kAttackReachSlack = 1.25f;

            static constexpr StateFormatDesc kStateFormat{ "SENM" };             ///< 적 상태 코덱(`serializeState`)
            static constexpr float32         kReplicatedHealthTolerance = 0.05f; ///< 복제 체력 간격(0.1)의 절반 — 이보다 작은 차이는 부동 소수 오차다
            static constexpr float32         kBurstTracerWidth          = 0.04f; ///< 연사 궤적의 굵기(m)
            static constexpr int64           kBurstTracerMillis         = 80;    ///< 연사 궤적이 남는 시간
            static constexpr float32         kBurstAimBelowEye          = 0.3f;  ///< 궤적이 닿는 자리 — 플레이어 눈 아래(m). 눈을 겨누면 1인칭 화면을 선이 가린다

            /** @brief 폰 스키마의 휘두르기 버튼(AI 조종자가 누른다)입니다. 적마다 프레임마다 쓰므로 한 번만 intern 한다. */
            static const hashed_string& getAttackButtonName()
            {
                static const hashed_string s_name{ "Attack" };
                return s_name;
            }

            /** @brief 최대 체력만 정한 체력 설정을 만듭니다. 실드 · 회복 · 기절은 기본값(꺼짐)입니다. */
            static HealthRules makeHealthRules( float32 maxHealth )
            {
                HealthRules settings;
                settings._maxHealth = maxHealth;
                return settings;
            }
        };

        /** @brief 적의 규칙 상태입니다. 적은 감독이 세운 몸이라 감독의 몸 상태(`GameModeComponent`)가 이 코덱의 바이트를 싣는다. */
        const StatefulComponentAutoRegister<ShooterEnemyComponent> s_shooterEnemyComponentStateRegistration{ "ShooterEnemyComponent" };
    } // namespace

    ShooterEnemyComponent::ShooterEnemyComponent( GameObject& owner )
        : GameComponent{ owner }
        , _notifySubscription{}
        , _bodySuspension{}
        , _positionHold{}
        , _restore{}
        , _replicaVelocity{ 0.0f, 0.0f, 0.0f }
        , _autoPossessBeforeReplica{ PawnAutoPossess::None }
        , _transform{}
        , _bLaunched{ SW_FALSE }
        , _bHitPending{ SW_FALSE }
        , _bAttackLanded{ SW_FALSE }
        , _bAttackStarting{ SW_FALSE }
        , _bAttackHitReceived{ SW_FALSE }
        , _bHitEventMissingReported{ SW_FALSE }
        , _bReplica{ SW_FALSE }
        , _bBurst{ SW_FALSE }
        , _netObjectID{ 0 }
    {
    }

    ShooterEnemyComponent* ShooterEnemyComponent::findOn( const GameObjectManager& manager, GameObjectHandle handle )
    {
        const GameObject* const pObject = manager.resolveGameObject( handle );
        return pObject != nullptr ? pObject->getComponent<ShooterEnemyComponent>() : nullptr;
    }

    bool ShooterEnemyComponent::launch( GameObjectHandle gameMode, const AbsolutePosition& position, float32 yaw, float32 health, float32 speed )
    {
        if ( _healthStateMachine.initialize( ShooterEnemyComponentInternal::makeHealthRules( health ) ) == false )
            return false;
        _position = position._value;
        _yaw      = yaw;
        _speed    = speed;
        _attackCooldown.start( _attackInterval / 2 );
        _burstCooldown.start( _burstInterval / 2 ); // 일어나자마자 쏘지 않는다(연사가 없는 적은 읽지 않는다)
        enterPhase( ShooterEnemyPhase::Rising );
        ShooterBodyMovementComponent* pMovement = getOwner().getComponent<ShooterBodyMovementComponent>();
        if ( pMovement != nullptr )
            pMovement->teleport( position );
        finishLaunch( gameMode );
        // 조종 회전도 지금 바라보는 쪽에서 시작한다(AI 조종자가 이어 받는다). 되살린 적은 상태 바이트의 조종 회전을 쓴다.
        PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn != nullptr )
            pPawn->requestControlRotation( _yaw, 0.0f );
        return true;
    }

    bool ShooterEnemyComponent::launchRestored( GameObjectHandle gameMode )
    {
        linkGameMode( gameMode );
        const bool                bHeld  = _restore.hasHeldBytes();
        const GameStateInitResult opened = _restore.open( *this );
        return bHeld == false || opened == GameStateInitResult::Restored; // 바이트가 아직 오지 않았으면 받을 때 붙는다
    }

    void ShooterEnemyComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored == false )
            return;
        finishLaunch( getGameMode() );
    }

    void ShooterEnemyComponent::serializeState( StateIO& io )
    {
        const bool bNoState = _bLaunched == SW_FALSE || _bReplica == SW_TRUE;
        if ( io.isWriting() && bNoState )
            return; // 붙지 않은 적(풀) · 서버의 적을 비춘 복제 모습은 실을 상태가 없다
        io.header( ShooterEnemyComponentInternal::kStateFormat );
        // 체력 설정은 상태 칸이 아니라 스폰 때 받은 값이다. 상한을 앞에 두고, 읽을 때는 그 설정으로 연 뒤 칸을 읽는다.
        float32 maxHealth = _healthStateMachine.getSettings()._maxHealth;
        io.value( maxHealth );
        if ( io.isReading() && io.validate( _healthStateMachine.initialize( ShooterEnemyComponentInternal::makeHealthRules( maxHealth ) ) ) == false )
            return;
        io.reflected( *this );
        ShooterBodyMovementComponent* pMovement = getOwner().getComponent<ShooterBodyMovementComponent>();
        if ( pMovement != nullptr )
            io.reflected( *pMovement );
        io.end(); // 판을 올려 읽었으면 올린 바이트의 남은 몫을 본다
        // 애니메이터 재생 상태(히트박스가 기록과 같은 자세를 따르고 휘두름 알림도 같은 틱에 온다), 래그돌(쓰러진 시체 · 맞음 반응), 폰의 조종 회전 · 자동 빙의가 세운
        // AI 조종자 상태는 그 컴포넌트의 코덱이 같은 몸 바이트에 싣는다(`ComponentStateCodec::captureObject` 의 몸 상태).
    }

    void ShooterEnemyComponent::finishLaunch( GameObjectHandle gameMode )
    {
        linkGameMode( gameMode );
        _bLaunched        = SW_TRUE;
        GameObject& owner = getOwner();
        syncSceneTransform();
        if ( _corpseGrip == ShooterCorpseGrip::Carried )
            MeshComponent::setVisibleOnObject( getOwner(), false ); // 메시의 보임은 상태에 싣지 않는다 — 든 시체를 되살리면 다시 감춘다
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), true );
        // 걷기는 몸 이동(플레이어와 같은 코드)이 의도로 한다 — 빠르기는 웨이브마다 달라 걷기 빠르기로 넣는다. 내비메시 에이전트(SteerOnly)는 속도만 낸다:
        // 최고 속도가 걷기 빠르기와 같아야 AI 조종자가 낸 이동 축(속도 / 최고 속도)이 그 빠르기로 걷는다.
        ShooterBodyMovementComponent* pMovement = getOwner().getComponent<ShooterBodyMovementComponent>();
        if ( pMovement != nullptr )
        {
            pMovement->setWalkSpeed( _speed );
            if ( _phase != ShooterEnemyPhase::Chasing )
                _bodySuspension = pMovement->suspend();
        }
        NavMeshAgentComponent* pAgent = getOwner().getComponent<NavMeshAgentComponent>();
        if ( pAgent != nullptr )
        {
            pAgent->setMaxSpeed( _speed );
            pAgent->setStoppingDistance( _reach * _stopFraction );
            pAgent->setRadius( _radius );
            pAgent->warp( owner.getManager()->getWorldOrigin().toLocal( AbsolutePosition{ _position } ) ); // 내비 에이전트는 씬 자리로 돈다
        }
    }

    void ShooterEnemyComponent::launchReplica( GameObjectHandle gameMode, const AbsolutePosition& position, float32 yaw )
    {
        (void)_healthStateMachine.initialize( ShooterEnemyComponentInternal::makeHealthRules( 1.0f ) ); // 1 은 범위 안이다 — 서버의 체력은 `setReplicatedHealth` 가 준다
        linkGameMode( gameMode );
        _position        = position._value;
        _replicaVelocity = float3{ 0.0f, 0.0f, 0.0f };
        _yaw             = yaw;
        _bLaunched       = SW_TRUE;
        _bReplica        = SW_TRUE;
        enterPhase( ShooterEnemyPhase::Rising );
        GameObject& owner = getOwner();
        owner.setTransient( true ); // 서버의 적을 비춘 모습이다 — 받은 복제에서 다시 세운다
        syncSceneTransform();
        PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn != nullptr )
        {
            _autoPossessBeforeReplica = pPawn->getAutoPossess();
            pPawn->setAutoPossess( PawnAutoPossess::None );
        }
    }

    SpawnStateReset ShooterEnemyComponent::resetToSpawnState()
    {
        if ( _bReplica == SW_TRUE )
        {
            GameObject&    owner = getOwner();
            PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
            if ( pPawn != nullptr )
                pPawn->setAutoPossess( _autoPossessBeforeReplica );
            owner.setTransient( false );
        }
        (void)_healthStateMachine.initialize( HealthRules{} ); // 기본 설정은 범위 안이다 — 생성자의 가득 찬 상태와 같다
        _healthStateMachine.discardEvents();
        _phaseTime       = 0.0f;
        _attackCooldown  = Countdown{};
        _burstCooldown   = Countdown{};
        _burstShotsFired = 0;
        _bBurst          = SW_FALSE;
        _netObjectID     = 0;
        _restore.reset();
        _phase     = ShooterEnemyPhase::Rising;
        _bLaunched = SW_FALSE;
        if ( _corpseGrip == ShooterCorpseGrip::Carried )
            MeshComponent::setVisibleOnObject( getOwner(), true ); // 풀에 돌아가는 몸은 감춘 메시를 되돌린다
        _corpseGrip               = ShooterCorpseGrip::Free;
        _bCorpseFound             = SW_FALSE;
        _bHitPending              = SW_FALSE;
        _bAttackLanded            = SW_FALSE;
        _bAttackStarting          = SW_FALSE;
        _bAttackHitReceived       = SW_FALSE;
        _bHitEventMissingReported = SW_FALSE;
        _bReplica                 = SW_FALSE;
        _bodySuspension.reset();
        _positionHold.reset();
        return SpawnStateReset::Reset;
    }

    void ShooterEnemyComponent::holdPosition()
    {
        ShooterBodyMovementComponent* pMovement = getOwner().getComponent<ShooterBodyMovementComponent>();
        if ( pMovement != nullptr )
            _positionHold = pMovement->suspend();
    }

    void ShooterEnemyComponent::releaseTrap()
    {
        if ( _corpseGrip == ShooterCorpseGrip::Trapped )
            _corpseGrip = ShooterCorpseGrip::Free;
    }

    void ShooterEnemyComponent::pickUpCorpse()
    {
        _corpseGrip = ShooterCorpseGrip::Carried;
        MeshComponent::setVisibleOnObject( getOwner(), false );
    }

    void ShooterEnemyComponent::dropCorpse( const AbsolutePosition& position )
    {
        if ( _corpseGrip != ShooterCorpseGrip::Carried )
            return;
        _corpseGrip                             = ShooterCorpseGrip::Free;
        _phaseTime                              = 0.0f;
        _position                               = position._value;
        ShooterBodyMovementComponent* pMovement = getOwner().getComponent<ShooterBodyMovementComponent>();
        if ( pMovement != nullptr )
            pMovement->teleport( position );
        syncSceneTransform();
        MeshComponent::setVisibleOnObject( getOwner(), true );
        // 래그돌의 바디는 쓰러진 자리에 남아 있다 — 되돌리면 새 자리의 포즈로 다시 서고, 그대로 다시 넘어뜨린다.
        RagdollComponent* pRagdoll = getOwner().getComponent<RagdollComponent>();
        if ( pRagdoll != nullptr )
        {
            (void)pRagdoll->resetToSpawnState();
            pRagdoll->startRagdoll( float3{}, nullopt );
        }
    }

    void ShooterEnemyComponent::setReplicatedPose( const AbsolutePosition& position, const float3& velocity, float32 yaw, ShooterEnemyPhase phase )
    {
        _position        = position._value;
        _replicaVelocity = velocity;
        _yaw             = yaw;
        if ( phase == _phase )
            return;
        _bHitPending = phase == ShooterEnemyPhase::Staggered ? SW_TRUE : SW_FALSE;
        enterPhase( phase );
        // 공격 종류는 복제하지 않는다 — 서버와 같은 거리 규칙으로 연사 클립인지 고른다.
        if ( phase == ShooterEnemyPhase::Attacking && isNearestPlayerInBurstBand() )
            _bBurst = SW_TRUE;
    }

    bool ShooterEnemyComponent::isNearestPlayerInBurstBand() const
    {
        const GameObjectManager* const        pManager  = _burstRange > 0.0f ? findManager() : nullptr;
        const ShooterGameModeComponent* const pGameMode = pManager != nullptr ? GameModeComponent::resolve<ShooterGameModeComponent>( *pManager, getGameMode() ) : nullptr;
        const ShooterPlayerView* const        pTarget   = pGameMode != nullptr ? pGameMode->findNearestPlayer( AbsolutePosition{ _position } ) : nullptr;
        return pTarget != nullptr && isBurstDistance( float3::getHorizontalDistance( pTarget->_feet._value, _position ), _reach, _burstRange );
    }

    int32 ShooterEnemyComponent::countBurstShotsDue( GameSeconds elapsed, Duration windup, Duration shotInterval, int32 shotCount )
    {
        const float32 sinceFirstShot = elapsed.count() - windup.toSecondsFloat32();
        if ( sinceFirstShot < 0.0f || shotCount <= 0 )
            return 0;
        const float32 interval = shotInterval.toSecondsFloat32();
        if ( interval <= 0.0f )
            return shotCount;
        return MathUtil::min( shotCount, static_cast<int32>( sinceFirstShot / interval ) + 1 );
    }

    void ShooterEnemyComponent::stepBurst( const ShooterGameModeComponent& gameMode, const ShooterPlayerView& target )
    {
        const GameObjectManager* const pManager = findManager();
        const int32                    dueCount = countBurstShotsDue( GameSeconds{ _phaseTime }, _burstWindup, _burstShotInterval, _burstShotCount );
        if ( pManager == nullptr || _burstShotsFired >= dueCount )
            return;
        // 발마다 그때의 선을 본다 — 예고 동안 막는 상자 뒤로 들어간 플레이어는 맞지 않는다. 막힌 발도 궤적은 그린다(피해 0).
        const bool             bClear = target._bAlive == SW_TRUE && gameMode.hasClearLine( computeBurstMuzzle(), target._feet._value + float3{ 0.0f, _burstTargetHeight, 0.0f } );
        const float32          damage = bClear ? _burstDamage : 0.0f;
        const GameObjectHandle self   = getOwner().getHandle();
        const GameObjectHandle player = target._object;
        for ( ; _burstShotsFired < dueCount; ++_burstShotsFired )
        {
            // 플레이어 · 감독의 궤적 풀은 다른 워커가 쓰고 있을 수 있다 — 틱 뒤(게임 스레드)에 쏜다.
            pManager->executeOrDeferPostTickOnScene( [self, player, damage]( GameObjectManager& sceneManager )
            {
                ShooterEnemyComponent* const pEnemy = ShooterEnemyComponent::findOn( sceneManager, self );
                if ( pEnemy != nullptr )
                    pEnemy->fireBurstShot( sceneManager, player, damage );
            } );
        }
    }

    void ShooterEnemyComponent::fireBurstShot( GameObjectManager& manager, GameObjectHandle player, float32 damage )
    {
        using Internal                             = ShooterEnemyComponentInternal;
        GameObject* const               pPlayer    = manager.resolveGameObject( player );
        ShooterPlayerComponent* const   pComponent = pPlayer != nullptr ? pPlayer->getComponent<ShooterPlayerComponent>() : nullptr;
        ShooterGameModeComponent* const pGameMode  = findMutableGameMode<ShooterGameModeComponent>( manager );
        if ( pComponent == nullptr || pGameMode == nullptr )
            return;
        const float3 from = manager.getWorldOrigin().toLocal( AbsolutePosition{ computeBurstMuzzle() } );
        const float3 to   = pComponent->getEyePosition() - float3{ 0.0f, Internal::kBurstAimBelowEye, 0.0f };
        pGameMode->spawnTracer( from, to, Internal::kBurstTracerWidth, _burstTracerColor, Duration::fromMilliseconds( Internal::kBurstTracerMillis ) );
        if ( damage > 0.0f )
            pComponent->takeDamage( damage );
    }

    void ShooterEnemyComponent::setReplicatedHealth( float32 health, float32 maxHealth )
    {
        const bool bNewMax = _healthStateMachine.getSettings()._maxHealth != maxHealth;
        if ( bNewMax )
            (void)_healthStateMachine.initialize( ShooterEnemyComponentInternal::makeHealthRules( maxHealth ) ); // 범위는 복제 칸(`ShooterEnemyNetState::_maxHealth`)이 읽을 때 막았다
        const float32 change = health - _healthStateMachine.getHealth();
        if ( bNewMax == false && MathUtil::abs( change ) < ShooterEnemyComponentInternal::kReplicatedHealthTolerance )
            return;
        if ( change < 0.0f )
            (void)_healthStateMachine.applyDamage( -change );
        else
            (void)_healthStateMachine.heal( change );
        _healthStateMachine.discardEvents();
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), false );
    }

    void ShooterEnemyComponent::updateReplica( float32 step )
    {
        _phaseTime += step;
        syncSceneTransform();
        updateAnimator( _replicaVelocity.getHorizontal().getLength() );
    }

    bool ShooterEnemyComponent::applyDamage( float32 amount )
    {
        if ( isAlive() == false )
            return false;
        (void)_healthStateMachine.applyDamage( amount ); // 결과는 아래 isAlive 로 읽는다
        _healthStateMachine.discardEvents();             // 피해 알림은 notifyHealthChanged 가 맡는다
        // 체력 신호 — HP 바가 보이기 · 숨기기를 스스로 정한다(프리팹의 `_bShowWhenHurt` · `_bHideWhenDead`). 쓰러짐은 읽기(`isDead`)가 정한다.
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), false );
        if ( _healthStateMachine.isAlive() == false )
        {
            enterPhase( ShooterEnemyPhase::Dying );
            requestDropSocketParts();
            return true;
        }
        // 일어나는 중 · 휘두르는 중에는 클립을 끊지 않는다(맞은 표시는 HP 바).
        if ( _phase == ShooterEnemyPhase::Chasing || _phase == ShooterEnemyPhase::Staggered )
        {
            _bHitPending = SW_TRUE;
            enterPhase( ShooterEnemyPhase::Staggered );
        }
        return false;
    }

    void ShooterEnemyComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _notifySubscription = GameObjectEvents::listen<&ShooterEnemyComponent::handleAnimationNotify>( *this, &GameObjectEvents::_animationNotify );
    }

    void ShooterEnemyComponent::receiveHit( const HitInfo& hit )
    {
        if ( applyDamage( hit._damage * hit._damageMultiplier ) == false )
            return;
        ShooterPlayerComponent* const pKiller = hit._pInstigator != nullptr ? hit._pInstigator->getComponent<ShooterPlayerComponent>() : nullptr;
        if ( pKiller != nullptr )
            pKiller->recordKill();
        // 쓰러졌다 — 같은 오브젝트에 치명 사건을 낸다. 래그돌(`_bRagdollOnFatalHit`)이 넘어가고(충격은 뒤이은 맞음 사건이 준다),
        // 절단이 있는 적(해골)은 맞은 영역을 잘라 낸다. 래그돌이 없는 프리팹은 데이터 오류다(쓰러짐 클립만 돈다).
        const GameObject&       owner    = getOwner();
        const RagdollComponent* pRagdoll = owner.getComponent<RagdollComponent>();
        if ( pRagdoll == nullptr || pRagdoll->isRagdollOnFatalHitEnabled() == false )
        {
            SW_LOG_ERROR_ID( "ShooterEnemyComponent.EnemyNoRagdollComponentCannot", "Enemy '%#' has no RagdollComponent with _bRagdollOnFatalHit - it cannot collapse into a ragdoll",
                             owner.getName().c_str() );
        }
        CharacterHitResult::deliverFatalHit( owner, hit );
    }

    void ShooterEnemyComponent::suppress()
    {
        const bool bCannot = _bReplica == SW_TRUE || isAlive() == false;
        if ( bCannot || _phase != ShooterEnemyPhase::Chasing )
            return;
        enterPhase( ShooterEnemyPhase::Staggered );
    }

    HealthReading ShooterEnemyComponent::getHealthReading() const
    {
        HealthReading reading;
        reading._health    = _healthStateMachine.getHealth();
        reading._maxHealth = _healthStateMachine.getSettings()._maxHealth;
        reading._bDead     = isDead() ? SW_TRUE : SW_FALSE;
        return reading;
    }

    void ShooterEnemyComponent::enterPhase( ShooterEnemyPhase phase )
    {
        _phase     = phase;
        _phaseTime = 0.0f;
        _bBurst    = SW_FALSE; // 연사는 시작하는 쪽이 이 뒤에 켠다
        if ( phase == ShooterEnemyPhase::Attacking )
        {
            _bAttackLanded      = SW_FALSE;
            _bAttackStarting    = SW_TRUE;
            _bAttackHitReceived = SW_FALSE;
        }
    }

    void ShooterEnemyComponent::handleAnimationNotify( const AnimationNotifyInfo& notify )
    {
        const bool bSwingLands = _phase == ShooterEnemyPhase::Attacking && _attackHitEvent.empty() == false && notify._event == _attackHitEvent;
        if ( bSwingLands )
            _bAttackHitReceived = SW_TRUE;
    }

    void ShooterEnemyComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bLaunched == SW_FALSE || context.getDeltaTime().count() <= 0.0f )
            return;
        if ( _bReplica == SW_TRUE )
        {
            updateReplica( MathUtil::min( context.getDeltaTime().count(), ShooterEnemyComponentInternal::kMaxStepTime ) );
            return;
        }
        GameObject& owner = getOwner();
        // 디렉터는 틱 뒤에만 쓰는 형식이다(`kTickReadSafe`) — 판 상태(플레이어 자리 · 상자)를 남 읽기 길로 읽는다.
        const ShooterGameModeComponent* pGameMode = context.readOther<ShooterGameModeComponent>( getGameMode() );
        if ( pGameMode == nullptr )
            return;
        const GameSeconds stepTime{ MathUtil::min( context.getDeltaTime().count(), ShooterEnemyComponentInternal::kMaxStepTime ) }; // 긴 프레임을 자른 게임 시간
        const float32     step = stepTime.count();
        _phaseTime += step;

        // 판단은 AI 조종자가 했다 — 여기는 폰의 의도(이동 축 · 조종 요 · Attack)만 읽는다.
        const PawnComponent*     pPawn       = owner.getComponent<PawnComponent>();
        const bool               bAttackHeld = pPawn != nullptr && pPawn->isButtonDown( pPawn->findButton( ShooterEnemyComponentInternal::getAttackButtonName() ) );
        const float32            controlYaw  = pPawn != nullptr ? pPawn->getIntent()._controlYaw : _yaw;
        const ShooterPlayerView* pTarget     = pGameMode->findNearestPlayer( AbsolutePosition{ _position } );
        const float3             target      = pTarget != nullptr ? pTarget->_feet._value : _position;
        const float3             toTarget    = float3{ target._x - _position._x, 0.0f, target._z - _position._z };
        const float32            distance    = toTarget.getLength();
        // 휘두르기 간격 — 쫓는 동안 Attack 이 눌려 있으면 간격마다 한 번, 지나친 몫을 잇는다(`Countdown::updateRepeat`). 쿨다운은 어느 단계에서도 흐른다.
        // 연사가 있는 적은 손이 닿지 않는 거리의 플레이어를 쏜다 — 어느 공격인지는 거리가 정한다(`isBurstDistance`). 연사가 없는 적은 띠가 없어 앞과 같다.
        const bool bWantAttack = _phase == ShooterEnemyPhase::Chasing && bAttackHeld;
        const bool bBurstBand  = pTarget != nullptr && isBurstDistance( distance, _reach, _burstRange );
        const bool bWantSwing  = bWantAttack && bBurstBand == false;
        const bool bSwing      = _attackCooldown.updateRepeat( stepTime, _attackInterval, bWantSwing );
        // 엄폐 뒤의 플레이어에게는 연사를 시작하지 않는다(쫓아가 선을 연다). 선은 띠 안일 때만 본다.
        const bool bBurstSight = bBurstBand && pTarget->_bAlive == SW_TRUE && pGameMode->hasClearLine( computeBurstMuzzle(), target + float3{ 0.0f, _burstTargetHeight, 0.0f } );
        const bool bBurst      = _burstCooldown.updateRepeat( stepTime, _burstInterval, bWantAttack && bBurstSight );
        // 섬광에 눈먼 동안은 움찔한 채 서 있는다(레인보우 식스 시즈). 일어나는 중 · 쓰러진 적은 그대로다.
        const FlashReactionComponent* pFlash      = owner.getComponent<FlashReactionComponent>();
        const bool                    bCanStagger = _phase != ShooterEnemyPhase::Rising && _phase != ShooterEnemyPhase::Dying;
        const bool                    bBlinded    = pFlash != nullptr && pFlash->isBlinded();
        if ( bCanStagger && bBlinded )
            enterPhase( ShooterEnemyPhase::Staggered );
        switch ( _phase )
        {
            case ShooterEnemyPhase::Rising:
            {
                if ( _phaseTime >= _rise.toSecondsFloat32() )
                    enterPhase( ShooterEnemyPhase::Chasing );
                break;
            }
            case ShooterEnemyPhase::Chasing:
            {
                if ( bSwing || bBurst )
                {
                    enterPhase( ShooterEnemyPhase::Attacking );
                    _bBurst          = bBurst ? SW_TRUE : SW_FALSE;
                    _burstShotsFired = 0;
                }
                break;
            }
            case ShooterEnemyPhase::Attacking:
            {
                if ( _bBurst == SW_TRUE )
                {
                    // 연사 — 예고 뒤 발 간격마다 한 발. 다 쏘면 다시 쫓는다(발 수와 간격이 길이를 정한다).
                    if ( pTarget != nullptr )
                        stepBurst( *pGameMode, *pTarget );
                    const Duration burstLength = _burstWindup + _burstShotInterval * static_cast<int64>( _burstShotCount );
                    if ( _phaseTime >= burstLength.toSecondsFloat32() )
                        enterPhase( ShooterEnemyPhase::Chasing );
                    break;
                }
                // 클립의 맞는 알림이 왔고 손이 닿는 거리면 한 번 맞힌다 — 시각의 기준은 클립 데이터다.
                if ( _bAttackLanded == SW_FALSE && _bAttackHitReceived == SW_TRUE )
                {
                    _bAttackLanded = SW_TRUE;
                    if ( pTarget != nullptr && distance < _reach * ShooterEnemyComponentInternal::kAttackReachSlack )
                        requestPlayerDamage( pTarget->_object );
                }
                if ( _phaseTime >= _attackLength.toSecondsFloat32() )
                {
                    // 맞는 알림 없이 휘두름이 끝났다 — 클립에 알림이 없거나 알림 표 · 이벤트 이름이 어긋난 데이터 오류다(조용히 시각으로 대신하지 않는다).
                    if ( _bAttackLanded == SW_FALSE && _bHitEventMissingReported == SW_FALSE )
                    {
                        _bHitEventMissingReported = SW_TRUE;
                        SW_LOG_ERROR_ID( "ShooterEnemyComponent.EnemyFinishedSwingWithout", "[Shooter] enemy '%#' finished a swing without the '%#' notify event - check the attack clip's notifies and the notify table",
                                         owner.getName().c_str(), _attackHitEvent.c_str() );
                    }
                    enterPhase( ShooterEnemyPhase::Chasing );
                }
                break;
            }
            case ShooterEnemyPhase::Staggered:
            {
                if ( _phaseTime >= _stagger.toSecondsFloat32() )
                    enterPhase( ShooterEnemyPhase::Chasing );
                break;
            }
            case ShooterEnemyPhase::Dying:
            case ShooterEnemyPhase::Count:
            {
                break;
            }
        }

        // 쫓는 동안만 걷는다(일어남 · 휘두름 · 움찔 · 쓰러짐은 제자리) — 플레이어와 같은 몸 이동.
        float32                       horizontalSpeed = 0.0f;
        ShooterBodyMovementComponent* pMovement       = owner.getComponent<ShooterBodyMovementComponent>();
        if ( pMovement != nullptr )
        {
            if ( _phase == ShooterEnemyPhase::Chasing )
                _bodySuspension.reset();
            else if ( _bodySuspension.isActive() == false )
                _bodySuspension = pMovement->suspend();
            (void)pMovement->stepMovement( pGameMode->getBoxes(), pGameMode->getFloorSteps(), step );
            _position       = pMovement->getFeetPosition()._value;
            horizontalSpeed = pMovement->getMoveVelocity().getHorizontal().getLength();
        }
        // 몸을 조종 요 쪽으로 돌린다(일어나는 중 · 움찔 · 쓰러지는 중은 그대로).
        const bool bTurning = _phase == ShooterEnemyPhase::Chasing || _phase == ShooterEnemyPhase::Attacking;
        if ( bTurning )
            _yaw = OrientationUtil::turnTowardAngle( _yaw, controlYaw, _turnRate * step );
        syncSceneTransform();
        updateAnimator( horizontalSpeed );
    }

    void ShooterEnemyComponent::syncSceneTransform()
    {
        if ( _transform.isTargetAlive() == false && _transform.tryLink( findOwnerScene() ) == false )
            return;
        _transform.setZeroOriginPosition( _position );
        _transform.setLocalRotation( float3{ 0.0f, _yaw, 0.0f } );
    }

    void ShooterEnemyComponent::updateAnimator( float32 horizontalSpeed )
    {
        SkeletalAnimatorComponent* pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator == nullptr )
            return;
        float32 moveCode = CombatAnimationParameter::kMoveIdle;
        if ( horizontalSpeed > _walkClipSpeed )
            moveCode = horizontalSpeed >= _runSpeed ? CombatAnimationParameter::kMoveRun : CombatAnimationParameter::kMoveWalk;
        AnimationParameterSet& parameters = pAnimator->getParameters();
        parameters.set( CombatAnimationParameter::kMove, moveCode );
        parameters.set( CombatAnimationParameter::kDead, isDead() );
        if ( _bAttackStarting == SW_TRUE )
            parameters.fire( _bBurst == SW_TRUE ? CombatAnimationParameter::kBurst : CombatAnimationParameter::kAttack );
        if ( _bHitPending == SW_TRUE )
            parameters.fire( CombatAnimationParameter::kHit );
        _bAttackStarting = SW_FALSE;
        _bHitPending     = SW_FALSE;
    }

    void ShooterEnemyComponent::requestPlayerDamage( GameObjectHandle player ) const
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        // 플레이어는 다른 워커가 틱하고 있을 수 있다 — 틱 뒤(게임 스레드)에 깎는다.
        const float32 damage = _damage;
        pManager->executeOrDeferPostTickOnScene( [player, damage]( GameObjectManager& sceneManager )
        {
            GameObject*             pPlayer    = sceneManager.resolveGameObject( player );
            ShooterPlayerComponent* pComponent = pPlayer != nullptr ? pPlayer->getComponent<ShooterPlayerComponent>() : nullptr;
            if ( pComponent != nullptr )
                pComponent->takeDamage( damage );
        } );
    }

    void ShooterEnemyComponent::requestDropSocketParts() const
    {
        const GameObjectManager*            pManager    = findManager(); // 틱(피해)에서 불린다 — 쓰기는 틱 뒤 작업이 받은 매니저로
        const CharacterAppearanceComponent* pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        if ( pManager == nullptr || pAppearance == nullptr )
            return;
        vector<GameObjectHandle> listPart;
        pAppearance->collectPartObjects( listPart );
        // 강체를 동적으로 바꾸는 일은 물리 단계와 겹치지 않게 틱 뒤에 한다. 목록은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
        const shared_ptr<const vector<GameObjectHandle>> pListPart = sw::make_shared<const vector<GameObjectHandle>>( std::move( listPart ) );
        pManager->executeOrDeferPostTickOnScene( [pListPart]( GameObjectManager& sceneManager )
        {
            for ( const GameObjectHandle part : *pListPart )
            {
                GameObject*                pPart      = sceneManager.resolveGameObject( part );
                SocketAttachmentComponent* pBinding   = pPart != nullptr ? pPart->getComponent<SocketAttachmentComponent>() : nullptr;
                const bool                 bDroppable = pBinding != nullptr && pPart->getComponent<RigidBodyComponent>() != nullptr;
                if ( bDroppable && pBinding->release( SocketReleaseMode::Physics ) == false )
                    SW_LOG_ERROR_ID( "ShooterEnemyComponent.EnemyPartRigidBody", "Enemy part '%#' has a rigid body but could not be released to physics", pPart->getName().c_str() );
            }
        } );
    }
} // namespace sw
