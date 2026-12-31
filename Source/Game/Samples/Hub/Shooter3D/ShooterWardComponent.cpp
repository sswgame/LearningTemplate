#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterWardComponent.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/VoiceLogComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementStatusComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBlockerComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

namespace sw
{
    namespace
    {
        struct ShooterWardComponentInternal
        {
            static constexpr float32 kAllyMaxHealth     = 100.0f;
            static constexpr float32 kGuardianMaxHealth = 100.0f;
            static constexpr float32 kGuardianPoiseMax  = 30.0f;
            static constexpr float32 kGaugeForward      = 0.6f; ///< 눈에서 체력 칸까지 앞 · 옆 · 아래(m)
            static constexpr float32 kGaugeSide         = 0.3f;
            static constexpr float32 kGaugeDrop         = 0.3f;
            static constexpr float32 kGaugeSpacing      = 0.045f; ///< 체력 칸 사이(m)
            static constexpr float32 kFollowGap         = 1.5f;   ///< 따라가는 쪽이 두는 간격(m)
            static constexpr float32 kHiddenDepth       = 10.0f;  ///< 치운 상자를 바닥 아래로 내리는 깊이(m)
            static constexpr float32 kDialBase          = 1.0f;   ///< 눈금판 자리 0 의 높이(m)
            static constexpr float32 kDialStep          = 0.2f;   ///< 눈금 한 칸의 높이(m)
            static constexpr float32 kStaggerPoise      = 40.0f;  ///< 감전 · 결빙이 깎는 경직 게이지
            static constexpr float32 kRescueHealth      = 40.0f;  ///< 아이를 구원하면 돌려받는 체력
            static constexpr int32   kHarvestCharge     = 2;      ///< 거두면 한도 위로 더 받는 기력

            static SceneComponent* findScene( GameObjectManager& manager, GameObjectHandle handle )
            {
                GameObject* pObject = manager.resolveGameObject( handle );
                return pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            }

            /** @brief @p mover 를 @p target 쪽으로 @p gap 앞까지 최대 @p step 만큼 옮깁니다(높이는 그대로). */
            static void approach( SceneComponent& mover, const float3& target, float32 step, float32 gap )
            {
                const float3  position = mover.getWorldPosition();
                const float3  toward{ target._x - position._x, 0.0f, target._z - position._z };
                const float32 distance = toward.getLength();
                if ( distance <= gap )
                    return;
                mover.setWorldPosition( position + toward * ( MathUtil::min( step, distance - gap ) / distance ) );
            }
        };
        using Internal = ShooterWardComponentInternal;

        /** @brief 병동 무대 규칙(체력 · 단말 · 경직 · 동료 · 수호자 · 문 · 이면 세계)의 상태입니다. 올리지 않으면 `game.load` 가 병동 판을 새로 연다. */
        SW_COMPONENT_STATE_CODEC( ShooterWardComponent )
    } // namespace

    ShooterWardComponent::ShooterWardComponent( GameObject& owner )
        : GameComponent{ owner }
        , _bHostile{ SW_FALSE }
        , _bFinisherReady{ SW_FALSE }
        , _bDoorOpen{ SW_FALSE }
        , _bOtherworld{ SW_FALSE }
    {
    }

    void ShooterWardComponent::onBeginPlay()
    {
        GameComponent::onBeginPlay();
        HealthRules ally;
        ally._maxHealth      = Internal::kAllyMaxHealth;
        ally._bDownedEnabled = SW_TRUE;
        ally._bleedoutRate   = 0.0f; // 일으킬 때까지 기다린다(튜토리얼의 부상자)
        ally._reviveTime     = Duration::fromSeconds( 2 );
        HealthRules guardian;
        guardian._maxHealth          = Internal::kGuardianMaxHealth;
        guardian._poiseMax           = Internal::kGuardianPoiseMax;
        guardian._poiseBreakDuration = Duration::fromSeconds( 3 );
        const bool bReady            = _allyHealth.initialize( ally ) && _guardianHealth.initialize( guardian );
        if ( bReady == false )
        {
            SW_LOG_ERROR_ID( "ShooterWard.HealthRejected", "병동의 체력 설정이 거절돼 판을 열지 않는다" );
            return;
        }
        (void)_allyHealth.applyDamage( ally._maxHealth ); // 동료는 쓰러진 채 시작한다
        _charges = _maxCharges;
    }

    void ShooterWardComponent::onTick( TickContext& context )
    {
        GameComponent::onTick( context );
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        static const hashed_string s_use( "WardUse" );
        static const hashed_string s_cycle( "WardCycle" );
        static const hashed_string s_power( "WardPower" );
        static const hashed_string s_finish( "WardFinish" );
        static const hashed_string s_shift( "WardShift" );
        static const hashed_string s_harvest( "WardHarvest" );
        const ControlIntent&       intent = pPawn->getIntent();
        _command._bUse                    = intent.wasTriggered( pPawn->findButton( s_use ) );
        _command._bUseHeld                = intent.isDown( pPawn->findButton( s_use ) );
        _command._bCycle                  = intent.wasTriggered( pPawn->findButton( s_cycle ) );
        _command._bPower                  = intent.wasTriggered( pPawn->findButton( s_power ) );
        _command._bFinish                 = intent.wasTriggered( pPawn->findButton( s_finish ) );
        _command._bShift                  = intent.wasTriggered( pPawn->findButton( s_shift ) );
        _command._bHarvest                = intent.wasTriggered( pPawn->findButton( s_harvest ) );
        _step                             = context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( ShooterWardComponent& self )
        { self.update(); } );
    }

    void ShooterWardComponent::update()
    {
        ShooterPlayerComponent* pPlayer   = getOwner().getComponent<ShooterPlayerComponent>();
        const bool              bNoPlayer = pPlayer == nullptr || pPlayer->isAlive() == false;
        if ( bNoPlayer || _step <= 0.0f )
            return;
        const float3 eye = pPlayer->getEyePosition();
        if ( _command._bShift )
            shiftWorld();
        updateAlly( eye );
        updateTerminal( eye );
        if ( _command._bPower )
            castPower( eye );
        if ( _command._bFinish )
            finishGuardian( eye );
        decideFate( *pPlayer );
        updateGuardian( *pPlayer );
        updateBodyGauge( *pPlayer );
    }

    void ShooterWardComponent::updateAlly( const float3& eye )
    {
        GameObjectManager* pManager = findMutableManager();
        SceneComponent*    pAlly    = pManager != nullptr ? Internal::findScene( *pManager, _ally ) : nullptr;
        if ( pAlly == nullptr )
            return;
        const float32 distance = float3::getHorizontalDistance( eye, pAlly->getWorldPosition() );
        if ( _allyHealth.isDowned() )
        {
            if ( _command._bUseHeld && distance <= _reach )
                (void)_allyHealth.startRevive( 0 );
            else
                _allyHealth.stopRevive();
        }
        else if ( _allyHealth.isAlive() )
        {
            Internal::approach( *pAlly, eye, _guardianSpeed * 2.0f * _step, Internal::kFollowGap ); // 일어난 동료는 따라온다
        }
        _allyHealth.update( GameSeconds{ _step } );
    }

    void ShooterWardComponent::updateTerminal( const float3& eye )
    {
        GameObjectManager* pManager  = findMutableManager();
        SceneComponent*    pTerminal = pManager != nullptr ? Internal::findScene( *pManager, _terminal ) : nullptr;
        if ( pTerminal == nullptr )
            return;
        const bool bNear       = float3::getHorizontalDistance( eye, pTerminal->getWorldPosition() ) <= _reach;
        const bool bRunning    = _hack.getState() == RunState::Running;
        const bool bReviving   = _allyHealth.isDowned() && _allyHealth.isReviving();
        const bool bSelectDial = bNear && bRunning;
        if ( bSelectDial && _command._bCycle )
            _hack.selectNext();
        else if ( _command._bCycle )
            _power = EnumRange<ShooterWardPower>::getNextWrapped( _power );

        const bool bUsed   = bNear && _command._bUse;
        const bool bLocked = bReviving == false && _bDoorOpen == SW_FALSE;
        if ( bUsed && bLocked )
        {
            if ( bRunning )
                _hack.rotate();
            else if ( _hack.start( _listHackTarget, _hackTime ) == false )
                SW_LOG_ERROR_ID( "ShooterWard.HackRejected", "해킹 목표(_listHackTarget)가 비었거나 0..3 밖이다" );
        }
        if ( _hack.update( GameSeconds{ _step } ) )
            _bHostile = SW_TRUE; // 시간을 넘기면 경보가 울려 수호자가 온다
        for ( int32 index = 0; index < _hack.getDialCount() && index < static_cast<int32>( _listDial.size() ); ++index )
        {
            SceneComponent* pDial = Internal::findScene( *pManager, _listDial[static_cast<size_t>( index )] );
            if ( pDial == nullptr )
                continue;
            float3 position = pDial->getWorldPosition();
            position._y     = Internal::kDialBase + Internal::kDialStep * static_cast<float32>( _hack.getDial( index ) );
            pDial->setWorldPosition( position );
        }
        if ( _hack.getState() == RunState::Succeeded && _bDoorOpen == SW_FALSE )
        {
            _bDoorOpen = SW_TRUE;
            moveBlocker( _door, -Internal::kHiddenDepth );
            VoiceLogComponent* pLog = pTerminal->getOwner().getComponent<VoiceLogComponent>();
            if ( pLog != nullptr )
                pLog->play();
        }
    }

    void ShooterWardComponent::castPower( const float3& eye )
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || _charges <= 0 )
            return;
        --_charges;
        const hashed_string&  stimulus     = _power == ShooterWardPower::Electric ? _electricStimulus : ( _power == ShooterWardPower::Fire ? _fireStimulus : _iceStimulus );
        const SceneComponent* pGuardian    = Internal::findScene( *pManager, _guardian );
        bool                  bHasReaction = false;
        for ( const GameObjectHandle handle : _listElementObject )
        {
            GameObject*             pObject   = pManager->resolveGameObject( handle );
            ElementStatusComponent* pStatus   = pObject != nullptr ? pObject->getComponent<ElementStatusComponent>() : nullptr;
            const SceneComponent*   pScene    = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            const bool              bNoTarget = pStatus == nullptr || pScene == nullptr;
            if ( bNoTarget || float3::getHorizontalDistance( eye, pScene->getWorldPosition() ) > _castRange )
                continue;
            (void)pStatus->applyStimulus( stimulus ); // 바뀌지 않아도(이미 타는 상자) 아래 반응은 본다
            const bool bNearGuardian = pGuardian != nullptr && float3::getHorizontalDistance( pScene->getWorldPosition(), pGuardian->getWorldPosition() ) <= _reactionRadius;
            if ( bNearGuardian == false )
                continue;
            const bool bElectric = _power == ShooterWardPower::Electric && pStatus->hasStatus( _chargedStatus );
            const bool bBurn     = _power == ShooterWardPower::Fire && pStatus->hasStatus( _burningStatus );
            bHasReaction         = bHasReaction || bElectric || bBurn || _power == ShooterWardPower::Ice;
        }
        if ( bHasReaction == false )
            return;
        switch ( _power )
        {
            case ShooterWardPower::Electric:
            {
                damageGuardian( _electricDamage, Internal::kStaggerPoise );
                break;
            }
            case ShooterWardPower::Fire:
            {
                damageGuardian( _burnDamage, 0.0f );
                break;
            }
            case ShooterWardPower::Ice:
            {
                damageGuardian( 0.0f, Internal::kStaggerPoise ); // 얼려 비틀거리게 한다
                break;
            }
            case ShooterWardPower::Count:
            {
                break;
            }
        }
    }

    void ShooterWardComponent::damageGuardian( float32 amount, float32 poise )
    {
        (void)_guardianHealth.applyDamage( amount, poise );
        _bHostile = SW_TRUE;
    }

    void ShooterWardComponent::finishGuardian( const float3& eye )
    {
        GameObjectManager* pManager  = findMutableManager();
        SceneComponent*    pGuardian = pManager != nullptr ? Internal::findScene( *pManager, _guardian ) : nullptr;
        if ( pGuardian == nullptr || _guardianHealth.isAlive() == false )
            return;
        const float32 distance = float3::getHorizontalDistance( eye, pGuardian->getWorldPosition() );
        const float32 ratio    = _guardianHealth.getHealthRatio();
        if ( _finisher.canFinish( ratio, _guardianHealth.isPoiseBroken(), distance ) == false )
            return;
        _guardianHealth.kill();
        pGuardian->getOwner().setActive( false ); // 태그로 세는 라디오 잡음(ThreatProximityComponent)이 함께 멎는다
        ++_finisherCount;
    }

    void ShooterWardComponent::decideFate( ShooterPlayerComponent& player )
    {
        const bool bPressed   = _command._bUse || _command._bHarvest;
        const bool bCanDecide = bPressed && _fate == 0;
        if ( bCanDecide == false || _guardianHealth.isAlive() )
            return;
        GameObjectManager*    pManager = findMutableManager();
        const SceneComponent* pChild   = pManager != nullptr ? Internal::findScene( *pManager, _child ) : nullptr;
        if ( pChild == nullptr || float3::getHorizontalDistance( player.getEyePosition(), pChild->getWorldPosition() ) > _reach )
            return;
        if ( _command._bHarvest )
        {
            _fate    = 2;
            _charges = _maxCharges + Internal::kHarvestCharge;
            return;
        }
        _fate = 1;
        player.restoreHealth( Internal::kRescueHealth );
    }

    void ShooterWardComponent::updateGuardian( ShooterPlayerComponent& player )
    {
        GameObjectManager* pManager  = findMutableManager();
        SceneComponent*    pGuardian = pManager != nullptr ? Internal::findScene( *pManager, _guardian ) : nullptr;
        SceneComponent*    pChild    = pManager != nullptr ? Internal::findScene( *pManager, _child ) : nullptr;
        _bFinisherReady              = SW_FALSE;
        const bool bNoPair           = pGuardian == nullptr || pChild == nullptr;
        if ( bNoPair || _guardianHealth.isAlive() == false )
            return;
        _guardianHealth.update( GameSeconds{ _step } );
        (void)_guardianCooldown.update( GameSeconds{ _step } );
        const float3  eye      = player.getEyePosition();
        const float32 distance = float3::getHorizontalDistance( eye, pGuardian->getWorldPosition() );
        const float32 ratio    = _guardianHealth.getHealthRatio();
        _bFinisherReady        = _finisher.canFinish( ratio, _guardianHealth.isPoiseBroken(), distance );
        if ( ShooterWardRules::shouldTurnHostile( float3::getHorizontalDistance( eye, pChild->getWorldPosition() ), _aggroRadius, player.isFlashlightOut() ) )
            _bHostile = SW_TRUE;
        if ( _guardianHealth.isPoiseBroken() )
            return;
        Internal::approach( *pGuardian, _bHostile == SW_TRUE ? eye : pChild->getWorldPosition(), _guardianSpeed * _step, Internal::kFollowGap );
        if ( _bHostile == SW_FALSE )
        {
            Internal::approach( *pChild, pGuardian->getWorldPosition(), _guardianSpeed * _step, Internal::kFollowGap );
            return;
        }
        if ( distance <= _finisher._range && _guardianCooldown.isActive() == false )
        {
            _guardianCooldown.start( _guardianAttackInterval );
            player.takeDamage( _guardianDamage );
        }
    }

    void ShooterWardComponent::updateBodyGauge( const ShooterPlayerComponent& player )
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const int32  segmentCount = static_cast<int32>( _listSpine.size() );
        const int32  lit          = ShooterWardRules::computeLitSegments( player.getHealth() / player.getMaxHealth(), segmentCount );
        const float3 forward      = OrientationUtil::computeForward( player.getLookYaw() );
        const float3 right        = OrientationUtil::computeRight( player.getLookYaw() );
        const float3 base         = player.getEyePosition() + forward * Internal::kGaugeForward + right * Internal::kGaugeSide - float3{ 0.0f, Internal::kGaugeDrop, 0.0f };
        for ( int32 index = 0; index < segmentCount; ++index )
        {
            GameObject*     pObject = pManager->resolveGameObject( _listSpine[static_cast<size_t>( index )] );
            SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                continue;
            pScene->setWorldPosition( base + float3{ 0.0f, Internal::kGaugeSpacing * static_cast<float32>( index ), 0.0f } );
            if ( lit != _spineLit )
                pObject->setActive( index < lit );
        }
        _spineLit = lit;
    }

    void ShooterWardComponent::shiftWorld()
    {
        _bOtherworld = _bOtherworld == SW_TRUE ? SW_FALSE : SW_TRUE;
        moveBlocker( _realWall, _bOtherworld == SW_TRUE ? -Internal::kHiddenDepth : Internal::kHiddenDepth );
        moveBlocker( _otherWall, _bOtherworld == SW_TRUE ? Internal::kHiddenDepth : -Internal::kHiddenDepth );
    }

    void ShooterWardComponent::moveBlocker( GameObjectHandle handle, float32 height )
    {
        GameObjectManager* pManager = findMutableManager();
        SceneComponent*    pScene   = pManager != nullptr ? Internal::findScene( *pManager, handle ) : nullptr;
        if ( pScene == nullptr )
            return;
        pScene->setWorldPosition( pScene->getWorldPosition() + float3{ 0.0f, height, 0.0f } );
        ShooterBlockerComponent* pBlocker = pScene->getOwner().getComponent<ShooterBlockerComponent>();
        if ( pBlocker != nullptr )
            pBlocker->syncBody();
        ShooterGameModeComponent* pGameMode = findMutableGameMode<ShooterGameModeComponent>( *pManager );
        if ( pGameMode != nullptr )
            pGameMode->collectBoxes();
    }

    bool ShooterHackPuzzle::start( const vector<int32>& listTarget, Duration limit )
    {
        if ( listTarget.empty() || limit <= Duration::zero() )
            return false;
        for ( const int32 target : listTarget )
        {
            if ( target < 0 || kPositionCount <= target )
                return false;
        }
        _listTarget = listTarget;
        _listDial.clear();
        for ( size_t index = 0; index < listTarget.size(); ++index )
        {
            _listDial.push_back( 0 );
        }
        _timeLeft.start( limit );
        _selected = 0;
        _state    = RunState::Running;
        return true;
    }

    void ShooterHackPuzzle::rotate()
    {
        if ( _state != RunState::Running )
            return;
        int32& dial = _listDial[static_cast<size_t>( _selected )];
        dial        = ( dial + 1 ) % kPositionCount;
        if ( _listDial == _listTarget )
            _state = RunState::Succeeded;
    }

    void ShooterHackPuzzle::selectNext()
    {
        if ( _state == RunState::Running )
            _selected = ( _selected + 1 ) % getDialCount();
    }

    bool ShooterHackPuzzle::update( GameSeconds frameTime )
    {
        if ( _state != RunState::Running )
            return false;
        (void)_timeLeft.update( frameTime );
        if ( _timeLeft.isActive() )
            return false;
        _state = RunState::Failed;
        return true;
    }

    bool ShooterWardRules::shouldTurnHostile( float32 distance, float32 aggroRadius, bool bFlashlight )
    {
        return distance <= aggroRadius * ( bFlashlight ? kFlashlightAggroScale : 1.0f );
    }

    int32 ShooterWardRules::computeLitSegments( float32 ratio, int32 segmentCount )
    {
        const float32 lit = MathUtil::ceil( MathUtil::saturate( ratio ) * static_cast<float32>( segmentCount ) );
        return static_cast<int32>( lit );
    }
} // namespace sw
