#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"

#include "Core/Algorithm/NearestList.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/ArenaProjectileQuery.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/AutoHuntComponent.h"
#include "Game/Framework/Kits/Genre/Action/ActionBase/MonsterCatalog.h"
#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySaveState.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Party/CompanionAIControllerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief 쏠 투사체 하나입니다. 틱이 끝난 뒤(`launchProjectile` 이 미룬 일) 시뮬레이션에 넣습니다. */
    struct ArenaGameModeComponent::ProjectileRequest
    {
        AbilityEffectSpec _damageEffect{};
        AbilityEffectSpec _extraEffect{};
        hashed_string     _projectileID{};
        float3            _origin{}; ///< 쏜 유닛의 발 위치(탄은 몸 밖에서 나간다)
        float3            _direction{};
        int32             _team{ kNoTeam }; ///< 쏜 유닛의 팀(`ArenaUnitSnapshot::_team`)
        uint32            _shooterUnitID{ IDAllocator<uint32>::kInvalid };
    };

    namespace
    {
        struct ArenaGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "ARNA" };
            // 디렉터가 세우는 종류마다 짝 열쇠의 위 32 비트를 나눈다(`SpawnedChildKey::make`).
            static constexpr uint32 kUnitSpawnType       = 0; ///< 유닛 몸(아래는 유닛 번호)
            static constexpr uint32 kControllerSpawnType = 1; ///< 적 AI 조종자(아래는 그 유닛 번호)
            static constexpr uint32 kAutoBattleSpawnType = 2; ///< 자동 플레이 조종자(한 번에 하나)

            static constexpr float32 kMemberSpawnSpacing = 1.5f; ///< 동료 · 펫을 플레이어 뒤에 벌려 세우는 간격(m)

            // 상태 바이트에서 원소 하나가 차지하는 가장 작은 크기(`StateIO::list` 가 위조된 개수를 거른다).
            static constexpr uint32 kMinCargoBytes        = 4 + 4 + 4 + 4;      ///< 탄 번호 · 쏜 유닛 · 빈 스펙 둘(스펙은 그보다 크다 — 아래 한도다)
            static constexpr uint32 kMinRestoredUnitBytes = 4 + 1 + 12 + 1 + 1; ///< 번호 · 종류 · 자리 · 쓰러짐 깃발 · 보기 깃발
            static constexpr uint32 kMinLinkStrikeBytes   = 4 + 4;              ///< 대상 유닛 · 친 유닛

            /**
             * @brief 탄이 실은 이펙트 스펙 하나입니다. 칸은 어빌리티 상태와 같은 `SavedAbilityEffectSpec` 이다.
             * @details 건 쪽 핸들은 싣지 않는다 — 짐의 쏜 유닛 번호로 다시 세운 몸에 잇는다(`onFlush`). 카탈로그 밖에서 만든 정의는 다른 실행에서 찾을 길이 없어 빈 스펙으로 놓인다.
             */
            static void serializeEffect( StateIO& io, AbilityEffectSpec& inoutEffect )
            {
                SavedAbilityEffectSpec saved = io.isWriting() ? SavedAbilityEffectSpec::capture( inoutEffect ) : SavedAbilityEffectSpec{};
                io.value( saved );
                io.validate( saved.hasNamedValues() );
                if ( io.isReading() == false || io.isOk() == false )
                    return;
                if ( saved._effectID.empty() )
                {
                    inoutEffect = AbilityEffectSpec{};
                    return;
                }
                const AbilityCatalog*              pCatalog = GameInstanceSubsystem::findSubsystem<const AbilityCatalog>();
                shared_ptr<const AbilityEffectDef> pDef     = pCatalog != nullptr ? pCatalog->findEffect( saved._effectID ) : nullptr;
                if ( io.validate( pDef != nullptr ) )
                    inoutEffect = saved.makeSpec( std::move( pDef ) );
            }

            /**
             * @brief 맞은 유닛 @p target 에 짐의 스펙을 틱 뒤(게임 스레드)에 겁니다. 대상은 다른 워커가 틱하고 있을 수 있다. 무적이면 이펙트의 BlockedTag 가 막는다.
             * @details 맞은 자리(탄이 닿은 점 · 나는 방향)를 피해 스펙에 싣는다 — 이 탄으로 쓰러지면 치명 신호가 그 방향을 쓴다(`AbilityEffectSpec::setHit`).
             */
            static void applyPayload( GameObjectManager& manager, GameObjectHandle target, const AbilityEffectSpec& damageEffect, const AbilityEffectSpec& extraEffect, const ProjectileEvent& event )
            {
                GameObjectManager* pManager  = &manager;
                AbilityEffectSpec  hitEffect = damageEffect;
                HitInfo            hit;
                hit._point     = manager.getWorldOrigin().toLocal( event._hit._position );
                hit._normal    = event._hit._normal;
                hit._direction = event._projectile.getSpeed() > MathUtil::kEpsilon ? event._projectile._velocity.normalized() : float3{};
                hitEffect.setHit( hit );
                // 스펙 둘을 값으로 캡처하면 인라인 버퍼(40 B)를 넘는다 — 한 묶음을 공유한다.
                struct PayloadEffects
                {
                    AbilityEffectSpec _hitEffect;
                    AbilityEffectSpec _extraEffect;
                };
                const shared_ptr<const PayloadEffects> pEffects = make_shared<const PayloadEffects>( PayloadEffects{ std::move( hitEffect ), extraEffect } );
                manager.executeOrDeferPostTick( SW_DELEGATE_LAMBDA( GameObjectManager::PostTickDelegate, [pManager, target, pEffects]()
                {
                    GameObject*             pTarget        = pManager->resolveGameObject( target );
                    AbilitySystemComponent* pAbilitySystem = pTarget != nullptr ? pTarget->getComponent<AbilitySystemComponent>() : nullptr;
                    if ( pAbilitySystem == nullptr )
                        return;
                    if ( pEffects->_hitEffect.isValid() )
                        (void)pAbilitySystem->applyEffectSpecToSelf( pEffects->_hitEffect ); // 대상 태그 조건에 막히면 무효 핸들 — 안 걸리는 것이 규칙이다
                    if ( pEffects->_extraEffect.isValid() )
                        (void)pAbilitySystem->applyEffectSpecToSelf( pEffects->_extraEffect ); // 대상 태그 조건에 막히면 무효 핸들 — 안 걸리는 것이 규칙이다
                    // 피격음은 이펙트의 큐(`AbilityCue.Hit.*`)가 카탈로그의 `<AbilityCue>` 로 낸다 — 여기서 따로 내지 않는다.
                } ) );
            }
        };
    } // namespace

    ArenaGameModeComponent::ArenaGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _listUnit{}
        , _listUnitView{}
        , _listProjectilePayload{}
        , _listRestoredUnit{}
        , _playerObject{}
        , _autoPlay{}
        , _bUnitsRequested{ SW_FALSE }
        , _bStateRestored{ SW_FALSE }
        , _bApplyingLink{ SW_FALSE }
        , _reserved{ 0 }
        , _linkTracker{}
        , _listPendingLinkAttack{}
        , _damageSubscription{}
    {
        _projectiles.setPlaneNormal( float3{ 0.0f, 1.0f, 0.0f } ); // 탄은 아레나 바닥 위 발 높이 평면에서 난다
    }

    ArenaGameModeComponent::~ArenaGameModeComponent() = default;

    bool ArenaGameModeComponent::startGame()
    {
        const AbilityCatalog* pCatalog = GameInstanceSubsystem::findSubsystem<const AbilityCatalog>();
        if ( pCatalog == nullptr || pCatalog->getAbilitySetCount() == 0 )
        {
            SW_LOG_ERROR_ID( "ArenaGameMode.AbilityCatalogNotLoaded", "[Arena] the ability catalog is not loaded - the arena cannot start" );
            return false;
        }
        if ( _hostileSearchRadius <= 0.0f )
        {
            SW_LOG_ERROR_ID( "ArenaGameMode.HostileSearchRadiusMissing", "[Arena] the game mode needs _hostileSearchRadius above 0 - the arena cannot start" );
            return false;
        }
        bool bSetsKnown = true;
        for ( const CatalogKey<AbilitySetDef>& setID : _arrAbilitySet )
        {
            if ( pCatalog->findAbilitySet( setID.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "ArenaGameMode.DirectorAbilitySetNot", "[Arena] the game mode's ability set '%#' is not in the ability catalog - the arena cannot start", setID.c_str() );
            bSetsKnown = false;
        }
        if ( bSetsKnown == false )
            return false;
        if ( followBoundCatalog( _monsters ) == false )
            return false; // 게임 기능 AbilityArena 가 걸고 미니게임 정의의 catalogs 가 선언한다 — 없으면 알렸다
        if ( _monsters->validateKey( _gruntMonster ).has_value() == false || _monsters->validateKey( _casterMonster ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ArenaGameMode.MonsterRowMissing", "[Arena] the monster table has no row for the grunt '%#' or the caster '%#' - the arena cannot start", _gruntMonster.c_str(), _casterMonster.c_str() );
            return false;
        }
        return true;
    }

    void ArenaGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "ArenaGameMode.ArenaReadyWASDMove", "[Arena] arena is ready - WASD move, J/Space melee, K/2 fireball, L/3 heal, LeftShift/4 dash" );
    }

    void ArenaGameModeComponent::serializeGameState( StateIO& io )
    {
        using Internal = ArenaGameModeComponentInternal;
        // 웨이브 · 처치 수 · 탄 · 대기 유닛 · 초점 · 사격 수 · 유닛 번호 · 스폰 요청 깃발 · 다시 등장 시계는 상태 칸이다(`GameModeComponent::serializeState` 가 싣는다).
        // 여기는 리플렉션 밖 값인 짐(이펙트 정의 ↔ id)과 유닛 기록(파생 오브젝트)이다.
        io.header( Internal::kStateFormat );
        for ( const SpawnRequest& request : _listPendingUnit )
        {
            io.validate( request._type < ArenaUnitType::Count ); // 열거자 검사는 표식 `Count` 를 지나보낸다
        }
        io.list( _listProjectilePayload, Internal::kMinCargoBytes, [&io]( ProjectilePayload& cargo )
        {
            io.value( cargo._projectileID );
            io.value( cargo._shooterUnitID );
            Internal::serializeEffect( io, cargo._damageEffect );
            Internal::serializeEffect( io, cargo._extraEffect );
        } );
        // 연계는 유닛 번호로 가리켜 다시 세운 유닛에도 이어진다.
        io.value( _linkTracker );
        io.list( _listPendingLinkAttack, Internal::kMinLinkStrikeBytes, [&io]( PendingLinkAttack& strike )
        {
            io.value( strike._targetUnitID );
            io.value( strike._attackerUnitID );
        } );

        // 유닛은 파생 오브젝트라 기록마다 어느 유닛을 어디 세웠는지 싣는다. 몸 · 조종자의 컴포넌트 상태는 상태 코덱이 짝 열쇠(유닛 번호)로 싣는다(`ComponentStateCodec::captureObject`).
        vector<RestoredUnit> listUnit;
        if ( io.isWriting() && _bStateRestored == SW_TRUE )
        {
            listUnit = _listRestoredUnit; // 읽고 아직 세우기 전이다 — 읽은 그대로가 상태다
        }
        else if ( io.isWriting() )
        {
            const GameObjectManager* pManager = findManager();
            for ( const Unit& unit : _listUnit )
            {
                RestoredUnit& saved        = listUnit.emplace_back();
                saved._unitID              = unit._unitID;
                saved._type                = unit._type;
                saved._memberID            = unit._memberID;
                saved._death               = unit._death;
                const GameObject*    pBody = findGameObject( unit._object );
                const MeshComponent* pMesh = pBody != nullptr ? pBody->getComponent<MeshComponent>() : nullptr;
                if ( pMesh != nullptr && pManager != nullptr )
                    saved._position = pManager->getWorldOrigin().toAbsolute( pMesh->getLocalPosition() );
                if ( const ArenaUnitSnapshot* pView = VectorUtil::findBy<&ArenaUnitSnapshot::_object>( _listUnitView, unit._object ) )
                    saved._view = *pView;
            }
        }
        io.list( listUnit, Internal::kMinRestoredUnitBytes, [this, &io]( RestoredUnit& unit )
        {
            io.value( unit._unitID );
            io.enumValue( unit._type );
            io.value( unit._memberID );
            io.validate( unit._unitID != IDAllocator<uint32>::kInvalid && unit._unitID < _unitIDs.getNextValue() );
            io.value( unit._position );
            io.value( unit._death );
            uint8 bHasView = unit._view.has_value() ? SW_TRUE : SW_FALSE;
            io.flag( bHasView );
            if ( bHasView == SW_FALSE )
                return;
            if ( io.isReading() )
                unit._view.emplace();
            ArenaUnitSnapshot& view = *unit._view;
            io.value( view._position._value );
            io.value( view._team );
            io.flag( view._bAlive );
        } );
        io.end();
        if ( io.isReading() == false || io.isOk() == false )
            return;
        _listRestoredUnit = std::move( listUnit );
        _bStateRestored   = SW_TRUE; // 이어서 걷기(`despawnViews`)가 오고 다음 플러시가 이 기록대로 다시 세운다
    }

    void ArenaGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( _bUnitsRequested == SW_FALSE )
        {
            // 처음이거나 상태를 저장하기 전에 정리한 뒤다. 플레이어와 현재 웨이브를 스폰한다.
            _bUnitsRequested = SW_TRUE;
            requestUnit( ArenaUnitType::Player, float3{ 0.0f, 0.0f, 0.0f }, 1 );
            requestWave( _wave == 0 );
        }
        if ( deltaTime > 0.0f )
        {
            applyLinkStrikes( deltaTime );
            updateUnits( deltaTime );
            updatePlayerRespawn( deltaTime );
        }
        updateUnitViews();
        if ( deltaTime > 0.0f )
            requestPartyUnits(); // 플레이어 곁에 세우므로 스냅샷 뒤에 본다
        if ( deltaTime > 0.0f )
            stepProjectiles( deltaTime ); // 방금 적은 스냅샷으로 맞음을 본다
    }

    bool ArenaGameModeComponent::hasPendingSpawn() const
    {
        // 빙의는 틱이 끝난 뒤에 한다. 자동 플레이 스위치와 플레이어 폰을 쥔 조종자가 어긋나면 플러시를 잡는다.
        const GameObjectManager* const pManager = findManager();
        return _listPendingUnit.empty() == false || ( pManager != nullptr && _autoPlay.isStale( *pManager, findPlayerPawn(), isAIDriving() ) );
    }

    bool ArenaGameModeComponent::isAIDriving() const
    {
        const AutoHuntComponent* const pHunt = getOwner().getComponent<AutoHuntComponent>();
        return isAutoPlayOn( pHunt != nullptr && pHunt->isOn() );
    }

    void ArenaGameModeComponent::onViewsDespawned()
    {
        _listUnit.clear();
        _listUnitView.clear();
        _playerObject = GameObjectHandle{};
        _autoPlay.reset();
        if ( _bStateRestored == SW_TRUE )
            return; // 읽은 판(탄 · 짐 · 대기 · 시계 · 연계)은 그대로 두고 다음 플러시가 유닛을 다시 세운다
        // 읽지 않고 걷었다(플레이 끝) — 판을 비우고 다음 틱이 플레이어와 현재 웨이브를 다시 요청한다.
        _linkTracker.clear();
        _listPendingLinkAttack.clear();
        _projectiles.clear();
        _listProjectilePayload.clear();
        _listPendingUnit.clear();
        _playerRespawn.reset();
        _bUnitsRequested = SW_FALSE;
    }

    // ------------------------------------------------------------------------------
    // 다른 컴포넌트가 읽는 것
    // ------------------------------------------------------------------------------
    const ArenaUnitSnapshot* ArenaGameModeComponent::findUnitView( GameObjectHandle object ) const
    {
        return VectorUtil::findBy<&ArenaUnitSnapshot::_object>( _listUnitView, object );
    }

    const ArenaUnitSnapshot* ArenaGameModeComponent::findNearestHostileView( GameObjectHandle from, float32 maxRange ) const
    {
        const ArenaUnitSnapshot* pFrom = findUnitView( from );
        if ( pFrom == nullptr )
            return nullptr;
        NearestList<const ArenaUnitSnapshot*, 1, NearestTie::Last> nearest( maxRange ); // 같은 거리면 목록에서 나중 쪽
        for ( const ArenaUnitSnapshot& candidate : _listUnitView )
        {
            const bool bNotHostileTarget = candidate._object == from || candidate._bAlive == SW_FALSE || TeamAttitudeInfo::isHostileTeam( pFrom->_team, candidate._team ) == false;
            if ( bNotHostileTarget )
                continue;
            nearest.offer( float3::getDistance( pFrom->_position._value, candidate._position._value ), &candidate );
        }
        return nearest.getBest().has_value() ? *nearest.getBest() : nullptr;
    }

    bool ArenaGameModeComponent::tryGetUnitPosition( GameObjectHandle object, float3& outPosition ) const
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pObject  = pManager != nullptr && findUnitView( object ) != nullptr ? pManager->resolveGameObject( object ) : nullptr;
        // 유닛 틱(병렬)에서도 불린다 — 트랜스폼은 남 읽기 길로 찾는다(`kTickReadSafe`).
        const MeshComponent* pMesh = pObject != nullptr ? pObject->getTickSafeComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return false;
        outPosition = pMesh->getWorldPosition();
        return true;
    }

    optional<float32> ArenaGameModeComponent::findPlayerX() const
    {
        float3 position{};
        if ( tryGetUnitPosition( _playerObject, position ) == false )
            return nullopt;
        return position._x;
    }

    optional<float32> ArenaGameModeComponent::findPlayerZ() const
    {
        float3 position{};
        if ( tryGetUnitPosition( _playerObject, position ) == false )
            return nullopt;
        return position._z;
    }

    bool ArenaGameModeComponent::tryGetNearestHostilePosition( GameObjectHandle from, float3& outPosition ) const
    {
        const ArenaUnitSnapshot* pNearest = findNearestHostileView( from, _hostileSearchRadius );
        return pNearest != nullptr && tryGetUnitPosition( pNearest->_object, outPosition );
    }

    optional<PawnControllerType> ArenaGameModeComponent::findPlayerControllerType() const
    {
        return ControlSystem::findControllerType( findPlayerPawn() );
    }

    const PawnComponent* ArenaGameModeComponent::findPlayerPawn() const
    {
        return findOn<PawnComponent>( _playerObject );
    }

    GameObjectHandle ArenaGameModeComponent::findNearestHostile( const AbilitySystemComponent& from, float32 maxRange ) const
    {
        const GameObject&        owner    = from.getOwner();
        const ArenaUnitSnapshot* pNearest = findNearestHostileView( owner.getHandle(), maxRange );
        return pNearest != nullptr ? pNearest->_object : GameObjectHandle{};
    }

    void ArenaGameModeComponent::launchProjectile( const AbilitySystemComponent& from, const float3& facing, const hashed_string& projectileID, const AbilityEffectSpec& damageEffect,
                                                   const AbilityEffectSpec& extraEffect ) const
    {
        const GameObject&        owner     = from.getOwner();
        const ArenaUnitSnapshot* pFromView = findUnitView( owner.getHandle() );
        const GameObjectManager* pManager  = findManager();
        if ( pFromView == nullptr || pManager == nullptr )
            return;

        ProjectileRequest request;
        request._damageEffect  = damageEffect;
        request._extraEffect   = extraEffect;
        request._projectileID  = projectileID;
        request._origin        = pFromView->_position._value;
        request._direction     = facing;
        request._team          = pFromView->_team;
        request._shooterUnitID = pFromView->_unitID;
        // 어빌리티는 워커(유닛의 틱)에서 쏘고, 오브젝트는 틱이 끝난 뒤 게임 스레드에서 스폰한다. 그 사이 디렉터가 사라질 수 있으니 핸들로 다시 찾는다.
        const TComponentHandle<ArenaGameModeComponent> self{ this };
        // 요청 사본은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
        const shared_ptr<const ProjectileRequest> pRequest = sw::make_shared<const ProjectileRequest>( request );
        pManager->executeOrDeferPostTickOnScene( [self, pRequest]( GameObjectManager& sceneManager )
        {
            ArenaGameModeComponent* pGameMode = sceneManager.resolveComponent( self );
            if ( pGameMode != nullptr )
                pGameMode->spawnProjectile( *pRequest );
        } );
    }

    const ArenaGameModeComponent* ArenaGameModeComponent::findForUnit( const Component& unitPart )
    {
        const GameObjectManager*  pManager = unitPart.findManager();
        const ArenaUnitComponent* pUnit    = unitPart.getOwner().getComponent<ArenaUnitComponent>();
        if ( pManager == nullptr || pUnit == nullptr )
            return nullptr;
        return resolve<ArenaGameModeComponent>( *pManager, pUnit->getGameMode() );
    }

    // ------------------------------------------------------------------------------
    // 스폰. 요청은 틱 안에서 하고, 스폰은 틱이 끝난 뒤 게임 스레드에서 한다.
    // ------------------------------------------------------------------------------
    void ArenaGameModeComponent::requestWave( bool bAdvance )
    {
        if ( bAdvance || _wave == 0 )
            ++_wave;
        getSoundQueue().queueEvent( _waveSound );
        const uint32 gruntCount  = _baseGruntCount + _wave;
        const uint32 casterCount = _wave / _wavesPerCaster;
        const uint32 totalCount  = gruntCount + casterCount;
        const int32  level       = 1 + static_cast<int32>( ( _wave - 1u ) / _wavesPerLevel );
        for ( uint32 spawnIndex = 0; spawnIndex < totalCount; ++spawnIndex )
        {
            const float32       angle = 2.0f * MathUtil::kPi * static_cast<float32>( spawnIndex ) / static_cast<float32>( totalCount );
            const float3        position{ MathUtil::cos( angle ) * _waveRadius, 0.0f, MathUtil::sin( angle ) * _waveRadius };
            const ArenaUnitType type = spawnIndex < gruntCount ? ArenaUnitType::Grunt : ArenaUnitType::Caster;
            requestUnit( type, position, level );
        }
        SW_LOG_INFO_ID( "ArenaGameMode.WaveGruntsCastersLevel", "[Arena] wave %# - %# grunts, %# casters (level %#)", _wave, gruntCount, casterCount, level );
    }

    void ArenaGameModeComponent::requestUnit( ArenaUnitType type, const float3& position, int32 level )
    {
        SpawnRequest request;
        request._type     = type;
        request._position = position;
        request._level    = level;
        _listPendingUnit.push_back( request );
    }

    void ArenaGameModeComponent::onFlush( GameObjectManager& manager, bool /*bRespawnViews*/ )
    {
        // 플레이어와 웨이브는 틱이 요청한다(`_bUnitsRequested`). 여기서는 읽은 유닛과 쌓인 것만 스폰한다.
        const auto spawnAutoBattle = [this, &manager]
        {
            return spawnPrefab( manager, _autoBattleAIPrefab, SpawnedChildKey::make( ArenaGameModeComponentInternal::kAutoBattleSpawnType, 0 ), "ArenaAutoBattleAI" );
        };
        if ( _bStateRestored == SW_TRUE )
        {
            _bStateRestored = SW_FALSE;
            // 기록 차례로 세운다 — 유닛 · 보기 목록의 차례가 저장한 때와 같아야 다음 틱이 같다.
            for ( const RestoredUnit& restored : _listRestoredUnit )
            {
                spawnRestoredUnit( manager, restored );
            }
            _listRestoredUnit.clear();
            // 짐의 건 쪽은 쏜 유닛의 다시 세운 몸이다(쓰러져 걷힌 유닛이면 빈 핸들 — 저장 전에도 찾지 못했다).
            for ( ProjectilePayload& cargo : _listProjectilePayload )
            {
                const Unit* const      pShooter = VectorUtil::findBy<&Unit::_unitID>( _listUnit, cargo._shooterUnitID );
                const GameObjectHandle shooter  = pShooter != nullptr ? pShooter->_object : GameObjectHandle{};
                for ( AbilityEffectSpec* pEffect : { &cargo._damageEffect, &cargo._extraEffect } )
                {
                    pEffect->_context._instigator   = pEffect->isValid() ? shooter : GameObjectHandle{};
                    pEffect->_context._effectCauser = pEffect->_context._instigator;
                }
            }
            // 저장할 때 있던 자동 전투 AI 는 그 자리(대기 유닛 앞)에서 다시 세운다. 상태는 세운 뒤 다음 시작 단계 앞에서 매니저가 입힌다.
            if ( hasRestoredDerivedState( SpawnedChildKey::make( ArenaGameModeComponentInternal::kAutoBattleSpawnType, 0 ) ) )
                (void)_autoPlay.ensureController( manager, spawnAutoBattle );
        }
        for ( const SpawnRequest& request : _listPendingUnit )
        {
            (void)spawnUnit( manager, request ); // 하나가 실패해도 나머지는 스폰한다. 실패한 플레이어는 다시 등장할 시간이 지나면 다시 스폰한다.
        }
        _listPendingUnit.clear();
        PawnComponent* const pPawn = findOn<PawnComponent>( _playerObject );
        if ( _autoPlay.isStale( manager, pPawn, isAIDriving() ) )
            (void)_autoPlay.sync( manager, *pPawn, isAIDriving(), spawnAutoBattle );
    }

    void ArenaGameModeComponent::spawnRestoredUnit( GameObjectManager& manager, const RestoredUnit& restored )
    {
        if ( hasRestoredDerivedState( SpawnedChildKey::make( ArenaGameModeComponentInternal::kUnitSpawnType, restored._unitID ) ) == false )
            return; // 저장할 때 몸이 이미 없던 기록이다 — 다음 갱신이 걷던 것이라 세우지 않는다
        SpawnRequest request;
        request._type       = restored._type;
        request._position   = restored._position;
        request._memberID   = restored._memberID;
        request._unitID     = restored._unitID; // 레벨 배율은 몸 상태(어트리뷰트 base)가 싣는다. 몸 · 조종자 상태는 세운 뒤 매니저가 같은 열쇠로 입힌다
        const bool bSpawned = spawnUnit( manager, request ) && _listUnit.empty() == false && _listUnit.back()._unitID == restored._unitID;
        if ( bSpawned == false )
        {
            SW_LOG_ERROR_ID( "ArenaGameMode.RestoredUnitNotSpawned", "[Arena] restored unit %# could not be spawned again - the replay leaves the recording here", restored._unitID );
            return;
        }
        Unit& unit  = _listUnit.back();
        unit._death = restored._death; // 모델 회전은 몸 상태(바라보는 쪽)를 입힐 때 몸이 맞춘다. 여기서는 아직 스폰 때의 중앙 쪽이다
        if ( restored._view.has_value() == false )
            return;
        ArenaUnitSnapshot view = *restored._view;
        view._object           = unit._object;
        view._unitID           = unit._unitID;
        view._type             = unit._type;
        _listUnitView.push_back( view );
        if ( unit._type == ArenaUnitType::Player && _playerObject.isValid() == false )
            _playerObject = unit._object;
    }

    bool ArenaGameModeComponent::giveEnemySet( AbilitySystemComponent& abilities, const hashed_string& setID, const MonsterCatalog* pMonsters, const CatalogKey<MonsterDef>& monster )
    {
        if ( pMonsters == nullptr )
        {
            SW_LOG_ERROR_ID( "ArenaGameMode.MonsterCatalogMissing", "[Arena] no monster table is bound - the enemy of set '%#' cannot get its stats", setID.c_str() );
            return false;
        }
        const expected<const MonsterDef*> row = pMonsters->validateKey( monster );
        if ( row.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ArenaGameMode.EnemyRowMissing", "[Arena] the monster table has no row '%#' - the enemy of set '%#' cannot get its stats", monster.c_str(), setID.c_str() );
            return false;
        }
        return row.value()->_stats.applyTo( abilities, setID ); // 세트나 전투 세트가 틀리면 어빌리티 시스템이 이유를 남겼다
    }

    bool ArenaGameModeComponent::spawnUnit( GameObjectManager& manager, const SpawnRequest& request )
    {
        const bool    bPlayer    = request._type == ArenaUnitType::Player;
        const bool    bEnemy     = ArenaUnitSnapshot::isArenaEnemyType( request._type );
        const string& prefabPath = findUnitPrefabPath( request._type, request._memberID );
        const utf8*   pName      = EnumNameCache::getEnumText( request._type );
        // 늘기만 해서 리플레이 키의 짝 열쇠로 쓴다. 세우지 못하면 번호 하나를 버린다. 복원한 유닛은 읽은 번호 그대로다
        const uint32            unitID              = request._unitID != IDAllocator<uint32>::kInvalid ? request._unitID : _unitIDs.allocate();
        const SpawnedChildKey   orderKey            = SpawnedChildKey::make( ArenaGameModeComponentInternal::kUnitSpawnType, unitID );
        GameObject*             pObject             = spawnPrefab( manager, prefabPath, orderKey, pName, bEnemy ? _enemyPool : PrefabPoolPolicy{} ); // 플레이어 · 동료 몸은 다시 등장할 때만 스폰한다
        GameObjectHandle        handle              = pObject != nullptr ? pObject->getHandle() : GameObjectHandle{};
        MeshComponent*          pMesh               = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        AbilitySystemComponent* pAbilitySystem      = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
        ArenaUnitComponent*     pUnitComponent      = pObject != nullptr ? pObject->getComponent<ArenaUnitComponent>() : nullptr;
        PawnComponent*          pPawn               = pObject != nullptr ? pObject->getComponent<PawnComponent>() : nullptr;
        const bool              bMissingPrefabParts = pMesh == nullptr || pAbilitySystem == nullptr || pUnitComponent == nullptr || pPawn == nullptr;
        if ( bMissingPrefabParts )
        {
            SW_LOG_WARNING_ID( "ArenaGameMode.PrefabNeedsMeshAbility", "[Arena] prefab '%#' needs a mesh, an ability system, a pawn and an arena unit", prefabPath.c_str() );
            releaseSpawned( manager, prefabPath, handle );
            return false;
        }

        // 카탈로그는 이 컴포넌트가 정하지 않는다. 게임 서비스(`AbilityCatalog`)를 쓴다. 포인터를 박아 두면 모듈이 다시 로드된 뒤 옛 카탈로그를 가리킨다.
        // 적의 체력 · 공격력 · 이동 속도는 세트가 적지 않는다 — 몬스터 표의 행이 정한다(수치의 정본이 하나다). 플레이어는 몬스터가 아니라 세트가 다 정한다.
        const hashed_string& setID    = _arrAbilitySet[request._type].key();
        const bool           bGranted = bEnemy ? giveEnemySet( *pAbilitySystem, setID, _monsters.get(), request._type == ArenaUnitType::Caster ? _casterMonster : _gruntMonster )
                                               : pAbilitySystem->giveAbilitySet( setID, AbilitySetAttributeSetEntry{} );
        if ( bGranted == false )
        {
            SW_LOG_WARNING_ID( "ArenaGameMode.AbilitySetMissingAbilities", "[Arena] ability set '%#' is missing - is *.abilities.xml loaded?", setID.c_str() );
            releaseSpawned( manager, prefabPath, handle );
            return false;
        }
        // 웨이브가 오르면 적의 체력과 공격력이 오른다(이펙트의 perLevel 이 붙은 값만 커진다).
        if ( request._level > 1 )
        {
            const float32           levelScale  = 1.0f + _statScalePerLevel * static_cast<float32>( request._level - 1 );
            const optional<float32> maxHealth   = pAbilitySystem->attributes().findBaseValue( CombatAttributes::maxHealth() );
            const optional<float32> attackPower = pAbilitySystem->attributes().findBaseValue( CombatAttributes::attackPower() );
            if ( maxHealth.has_value() == false || attackPower.has_value() == false )
            {
                SW_LOG_ERROR_ID( "ArenaGameMode.AbilitySetGivesNo", "[Arena] ability set '%#' gives no MaxHealth / AttackPower - the unit is not spawned", setID.c_str() );
                releaseSpawned( manager, prefabPath, handle );
                return false;
            }
            (void)pAbilitySystem->setAttributeBaseValue( CombatAttributes::maxHealth(), *maxHealth * levelScale );
            (void)pAbilitySystem->setAttributeBaseValue( CombatAttributes::health(), *maxHealth * levelScale );
            (void)pAbilitySystem->setAttributeBaseValue( CombatAttributes::attackPower(), *attackPower * levelScale );
        }

        const PartyComponent* const pParty = request._memberID.empty() ? nullptr : findParty();
        if ( pParty != nullptr )
            pParty->restoreBody( request._memberID, *pObject ); // 복원한 유닛이면 뒤에 입히는 짝 열쇠 상태가 덮는다
        pMesh->setZeroOriginPosition( request._position );
        // 다시 세운 몸이면 읽은 상태(바라보는 쪽 포함)를 이 꾸미기 뒤, 다음 시작 단계 앞에 입힌다(`GameObjectManager::restoreDerivedStates`).
        pUnitComponent->initializeUnit( getOwner().getHandle(), ( float3{ 0.0f, 0.0f, 0.0f } - request._position ).getHorizontal().normalizedOr( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::kLooseEpsilon ) );

        Unit unit;
        unit._object   = pObject->getHandle();
        unit._unitID   = unitID;
        unit._type     = request._type;
        unit._memberID = request._memberID;
        if ( bPlayer == false )
            unit._controller = spawnUnitController( manager, request._type, request._memberID, unitID, *pPawn );
        _listUnit.push_back( unit );
        return true;
    }

    GameObjectHandle ArenaGameModeComponent::spawnUnitController( GameObjectManager& manager, ArenaUnitType type, const hashed_string& memberID, uint32 unitID, PawnComponent& pawn )
    {
        const string&          prefabPath = findAIPrefabPath( type, memberID );
        const SpawnedChildKey  orderKey   = SpawnedChildKey::make( ArenaGameModeComponentInternal::kControllerSpawnType, unitID );
        const bool             bEnemy     = ArenaUnitSnapshot::isArenaEnemyType( type );
        const utf8*            pName      = bEnemy ? ( type == ArenaUnitType::Caster ? "ArenaCasterAI" : "ArenaGruntAI" ) : ( type == ArenaUnitType::Pet ? "ArenaPetAI" : "ArenaCompanionAI" );
        GameObject*            pObject    = spawnPrefab( manager, prefabPath, orderKey, pName, bEnemy ? _enemyAIPool : PrefabPoolPolicy{} );
        AIControllerComponent* pAI        = pObject != nullptr ? pObject->getComponent<AIControllerComponent>() : nullptr;
        if ( pAI == nullptr )
        {
            SW_LOG_WARNING_ID( "ArenaGameMode.AIPrefabNoAI", "[Arena] AI prefab '%#' has no AI controller - the enemy stands still", prefabPath.c_str() );
            GameObjectHandle handle = pObject != nullptr ? pObject->getHandle() : GameObjectHandle{};
            releaseSpawned( manager, prefabPath, handle );
            return GameObjectHandle{};
        }
        pAI->possess( pawn );
        CompanionAIControllerComponent* pCompanion = pObject->getComponent<CompanionAIControllerComponent>();
        const GameObject*               pParty     = findPlayerState();
        if ( pCompanion != nullptr && pParty != nullptr )
            pCompanion->bind( pParty->getHandle(), memberID );
        return pObject->getHandle();
    }

    const PartyComponent* ArenaGameModeComponent::findParty() const
    {
        const GameObject* pState = findPlayerState();
        return pState != nullptr ? pState->getComponent<PartyComponent>() : nullptr;
    }

    const PartyMemberDef* ArenaGameModeComponent::findMemberDef( const hashed_string& memberID ) const
    {
        const PartyComponent* pParty = findParty();
        return pParty != nullptr ? pParty->findDefinition( memberID ) : nullptr;
    }

    bool ArenaGameModeComponent::isMemberOut( const hashed_string& memberID ) const
    {
        const PartyComponent* pParty = findParty();
        return pParty != nullptr && pParty->isMemberActive( memberID );
    }

    const string& ArenaGameModeComponent::findUnitPrefabPath( ArenaUnitType type, const hashed_string& memberID ) const
    {
        static const string s_empty;
        if ( type == ArenaUnitType::Player )
            return _playerPrefab.path();
        if ( ArenaUnitSnapshot::isArenaEnemyType( type ) )
            return ( type == ArenaUnitType::Caster ? _casterPrefab : _gruntPrefab ).path();
        const PartyMemberDef* pDef = findMemberDef( memberID );
        return pDef != nullptr ? pDef->_bodyPrefab.path() : s_empty;
    }

    const string& ArenaGameModeComponent::findAIPrefabPath( ArenaUnitType type, const hashed_string& memberID ) const
    {
        static const string s_empty;
        if ( ArenaUnitSnapshot::isArenaEnemyType( type ) )
            return ( type == ArenaUnitType::Caster ? _casterAIPrefab : _gruntAIPrefab ).path();
        const PartyMemberDef* pDef = findMemberDef( memberID );
        return pDef != nullptr ? pDef->_aiPrefab.path() : s_empty;
    }

    void ArenaGameModeComponent::requestPartyUnits()
    {
        const PartyComponent*    pParty  = findParty();
        const ArenaUnitSnapshot* pPlayer = findUnitView( _playerObject );
        if ( pParty == nullptr || pPlayer == nullptr )
            return;
        int32 memberIndex = 0;
        for ( const PartyMember& member : pParty->getMembers() )
        {
            ++memberIndex;
            const PartyMemberDef* pDef = member._bActive ? pParty->findDefinition( member._id ) : nullptr;
            const bool            bOut = VectorUtil::containsBy<&Unit::_memberID>( _listUnit, member._id ) || VectorUtil::containsBy<&SpawnRequest::_memberID>( _listPendingUnit, member._id );
            if ( pDef == nullptr || bOut )
                continue;
            SpawnRequest request;
            request._type        = pDef->_type == PartyMemberType::Pet ? ArenaUnitType::Pet : ArenaUnitType::Companion;
            const float32 offset = ArenaGameModeComponentInternal::kMemberSpawnSpacing;
            request._position    = pPlayer->_position._value + float3{ offset * static_cast<float32>( memberIndex ), 0.0f, -offset };
            request._memberID    = member._id;
            _listPendingUnit.push_back( request );
        }
    }

    void ArenaGameModeComponent::retireUnit( GameObjectManager& manager, Unit& inoutUnit )
    {
        PartyComponent* const pParty = inoutUnit._memberID.empty() ? nullptr : findOnPlayerState<PartyComponent>();
        GameObject* const     pBody  = pParty != nullptr ? manager.resolveGameObject( inoutUnit._object ) : nullptr;
        if ( pBody != nullptr )
            pParty->storeBody( inoutUnit._memberID, *pBody ); // 쓰러졌거나 편성에서 뺀 일원의 성장 · 장비는 다음 몸이 잇는다
        // 조종자를 먼저 돌려준다 — 되돌리기가 몸을 놓은 뒤 몸의 폰이 비어 돌아간다.
        if ( inoutUnit._type != ArenaUnitType::Player )
            releaseSpawned( manager, findAIPrefabPath( inoutUnit._type, inoutUnit._memberID ), inoutUnit._controller );
        releaseSpawned( manager, findUnitPrefabPath( inoutUnit._type, inoutUnit._memberID ), inoutUnit._object );
    }

    void ArenaGameModeComponent::spawnProjectile( const ProjectileRequest& request )
    {
        if ( isStarted() == false )
            return;
        // 날아가는 값은 탄 정의다(어빌리티는 어느 탄인지와 실을 스펙만 정한다). 아레나에는 벽이 없어 날지 않거나 사거리가 없는 탄은 받지 않는다.
        const ProjectileCatalog* pCatalog    = GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>();
        const ProjectileDef*     pProjectile = pCatalog != nullptr ? pCatalog->find( request._projectileID ) : nullptr;
        const bool               bUnusable   = pProjectile == nullptr || pProjectile->_speed <= 0.0f || pProjectile->_range <= 0.0f;
        if ( bUnusable )
        {
            SW_LOG_ERROR_ID( "ArenaGameMode.ProjectileUnusable", "[Arena] projectile '%#' is not in the projectile catalog or does not fly with a range - not fired", request._projectileID.c_str() );
            return;
        }
        const ResolvedShot shot       = ResolvedShot::resolve( *pProjectile, {}, {} );
        const float3       origin     = request._origin + request._direction * ( _unitRadius + shot._radius );
        ProjectileState    projectile = ProjectileState::launch( shot, origin, request._direction, 0.0f ); // 바닥 평면에 묶여 중력은 의미가 없다
        projectile._team              = request._team;
        ProjectilePayload cargo;
        cargo._damageEffect  = request._damageEffect;
        cargo._extraEffect   = request._extraEffect;
        cargo._projectileID  = _projectiles.spawn( projectile );
        cargo._shooterUnitID = request._shooterUnitID;
        _listProjectilePayload.push_back( cargo );
        if ( request._team == kPlayerTeam )
            ++_playerShotCount;
    }

    const ProjectileState* ArenaGameModeComponent::findProjectile( uint32 projectileID, uint32& inoutIndexHint ) const
    {
        const vector<ProjectileState>& listProjectile = _projectiles.getProjectiles();
        const size_t                   count          = listProjectile.size();
        const size_t                   upper          = static_cast<size_t>( inoutIndexHint ) + 1 < count ? static_cast<size_t>( inoutIndexHint ) + 1 : count;
        for ( size_t index = upper; index > 0; --index )
        {
            if ( listProjectile[index - 1]._id == projectileID )
            {
                inoutIndexHint = static_cast<uint32>( index - 1 );
                return &listProjectile[index - 1];
            }
        }
        for ( size_t index = upper; index < count; ++index )
        {
            if ( listProjectile[index]._id == projectileID )
            {
                inoutIndexHint = static_cast<uint32>( index );
                return &listProjectile[index];
            }
        }
        return nullptr;
    }

    void ArenaGameModeComponent::stepProjectiles( float32 deltaTime )
    {
        const ArenaProjectileQuery query( _listUnitView, _unitRadius, _arenaHalfSize + 2.0f );
        GameObjectManager*         pManager = findMutableManager();
        for ( const ProjectileEvent& event : _projectiles.step( deltaTime, query ) )
        {
            const uint32             projectileID = event._projectile._id;
            const bool               bUnitHit     = event._type == ProjectileEvent::Type::Hit && event._hit._type == ProjectileHitType::Target && pManager != nullptr;
            const ArenaUnitSnapshot* pVictim      = bUnitHit ? query.findView( event._hit._other ) : nullptr;
            const ProjectilePayload* pCargo       = pVictim != nullptr ? VectorUtil::findBy<&ProjectilePayload::_projectileID>( _listProjectilePayload, projectileID ) : nullptr;
            if ( pCargo != nullptr )
                ArenaGameModeComponentInternal::applyPayload( *pManager, pVictim->_object, pCargo->_damageEffect, pCargo->_extraEffect, event );
            if ( event._projectile._bAlive == SW_FALSE )
                removePayload( projectileID );
        }
    }

    void ArenaGameModeComponent::removePayload( uint32 projectileID )
    {
        const optional<size_t> index = VectorUtil::findIndexBy<&ProjectilePayload::_projectileID>( _listProjectilePayload, projectileID );
        if ( index.has_value() )
            VectorUtil::removeAtSwap( _listProjectilePayload, *index );
    }

    // ------------------------------------------------------------------------------
    // 갱신(PrePhysics). 이 그룹에서는 디렉터만 돈다.
    // ------------------------------------------------------------------------------
    void ArenaGameModeComponent::updateUnits( float32 deltaTime )
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        uint32 aliveEnemyCount    = 0;
        bool   bAnyEnemyLingering = false;
        // 정리한 유닛은 표시했다가 한 번에 뺀다(순서는 그대로 뒤에서부터 돈다). 정리가 없는 프레임(거의 전부)은 표시 목록을 만들지 않는다.
        vector<uint8> listRetired;
        const auto    markRetired = [&]( size_t unitIndex )
        {
            if ( listRetired.empty() )
                listRetired.assign( _listUnit.size(), 0 );
            listRetired[unitIndex] = 1;
        };
        for ( size_t unitIndex = _listUnit.size(); unitIndex > 0; --unitIndex )
        {
            Unit&                   unit           = _listUnit[unitIndex - 1];
            GameObject*             pObject        = pManager->resolveGameObject( unit._object );
            AbilitySystemComponent* pAbilitySystem = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
            const bool              bDismissed     = unit._memberID.empty() == false && isMemberOut( unit._memberID ) == false;
            if ( pAbilitySystem == nullptr || bDismissed )
            {
                retireUnit( *pManager, unit ); // 몸이 사라졌거나 편성에서 빠졌다 — 조종자는 돌려준다
                markRetired( unitIndex - 1 );
                continue;
            }
            if ( unit._death.has_value() == false && pAbilitySystem->getOwnedTagCounts().hasMatchingTag( TargetFilter::getDeadTag() ) )
            {
                // 쓰러진 동료는 플레이어 부활 시간 동안 누워 있다가 걷히고, 편성에 남아 있으면 다시 선다.
                unit._death = Countdown( unit._memberID.empty() ? _deathLifeSpan : _playerRespawnDelay );
                if ( unit._type == ArenaUnitType::Player )
                {
                    SW_LOG_INFO_ID( "ArenaGameMode.PlayerFellWaveAfter", "[Arena] the player fell on wave %# after %# kills", _wave, _killCount );
                    getSoundQueue().queueEvent( _playerFellSound );
                }
                else if ( ArenaUnitSnapshot::isArenaEnemyType( unit._type ) )
                {
                    ++_killCount;
                    getSoundQueue().queueEvent( _enemyFellSound );
                    // 함께 싸운 웨이브 하나가 함께 지낸 하루다(하루 횟수는 데이터의 `together perDay`). 이 그룹에서는 디렉터만 돌아 바로 쓴다.
                    PartyComponent* const pParty = findOnPlayerState<PartyComponent>();
                    if ( pParty != nullptr )
                        pParty->recordSharedActivity( static_cast<int32>( _wave ) );
                    grantCompanionExperience( *pManager );
                }
            }
            if ( unit._death.has_value() )
            {
                // 유닛이 납작해지는 동안 기다렸다가 정리한다. 조종하던 AI 조종자도 함께 정리한다.
                (void)unit._death->update( GameSeconds{ deltaTime } );
                if ( unit._death->isActive() == false )
                {
                    retireUnit( *pManager, unit );
                    markRetired( unitIndex - 1 );
                    continue;
                }
                if ( ArenaUnitSnapshot::isArenaEnemyType( unit._type ) )
                    bAnyEnemyLingering = true;
                continue;
            }
            if ( ArenaUnitSnapshot::isArenaEnemyType( unit._type ) )
                ++aliveEnemyCount;
        }
        if ( listRetired.empty() == false )
            (void)VectorUtil::removeMarked( _listUnit, listRetired );
        const bool bWaveCleared = aliveEnemyCount == 0 && bAnyEnemyLingering == false && _listPendingUnit.empty();
        if ( bWaveCleared )
            requestWave( true );
    }

    void ArenaGameModeComponent::onRegister( GameObjectManager& manager )
    {
        GameModeComponent::onRegister( manager );
        EventDispatcherSubsystem* const pDispatcher = GameInstanceSubsystem::findSubsystem<EventDispatcherSubsystem>();
        if ( pDispatcher != nullptr )
            _damageSubscription = pDispatcher->subscribe<DamageAppliedEvent, &ArenaGameModeComponent::handleDamageApplied>( GameEventUtil::getChannel(), this );
    }

    void ArenaGameModeComponent::onUnregister( GameObjectManager& manager )
    {
        _damageSubscription = Subscription{};
        GameModeComponent::onUnregister( manager );
    }

    void ArenaGameModeComponent::handleDamageApplied( const DamageAppliedEvent& event )
    {
        // 연계가 건 피해는 다시 연계를 열지 않는다
        const bool bIgnored = _bApplyingLink == SW_TRUE || _linkEffect.empty() || event._bKilled == SW_TRUE;
        if ( bIgnored )
            return;
        const Unit* const pAttacker  = VectorUtil::findBy<&Unit::_object>( _listUnit, event._instigator );
        const Unit* const pTarget    = VectorUtil::findBy<&Unit::_object>( _listUnit, event._target );
        const bool        bBothUnits = pAttacker != nullptr && pTarget != nullptr;
        if ( bBothUnits == false || ArenaUnitSnapshot::isArenaEnemyType( pTarget->_type ) == false )
            return;
        const bool bPartySide = pAttacker->_type == ArenaUnitType::Player || pAttacker->_type == ArenaUnitType::Companion;
        if ( bPartySide && _linkTracker.record( pTarget->_unitID, pAttacker->_unitID ) )
            _listPendingLinkAttack.push_back( PendingLinkAttack{ pTarget->_unitID, pAttacker->_unitID } );
    }

    void ArenaGameModeComponent::applyLinkStrikes( float32 deltaTime )
    {
        _linkTracker.advance( deltaTime, _linkWindow.toSecondsFloat32() );
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr || _listPendingLinkAttack.empty() )
            return;
        for ( const PendingLinkAttack& strike : _listPendingLinkAttack )
        {
            const Unit* const             pAttackerUnit   = VectorUtil::findBy<&Unit::_unitID>( _listUnit, strike._attackerUnitID );
            const Unit* const             pTargetUnit     = VectorUtil::findBy<&Unit::_unitID>( _listUnit, strike._targetUnitID );
            GameObject* const             pAttacker       = pAttackerUnit != nullptr ? pManager->resolveGameObject( pAttackerUnit->_object ) : nullptr;
            GameObject* const             pTarget         = pTargetUnit != nullptr ? pManager->resolveGameObject( pTargetUnit->_object ) : nullptr;
            AbilitySystemComponent* const pAttackerSystem = pAttacker != nullptr ? pAttacker->getComponent<AbilitySystemComponent>() : nullptr;
            AbilitySystemComponent* const pTargetSystem   = pTarget != nullptr ? pTarget->getComponent<AbilitySystemComponent>() : nullptr;
            const AbilityCatalog* const   pCatalog        = pAttackerSystem != nullptr ? pAttackerSystem->findCatalog() : nullptr;
            const bool                    bReady          = pTargetSystem != nullptr && pCatalog != nullptr;
            if ( bReady == false )
                continue;
            const shared_ptr<const AbilityEffectDef> pEffect = pCatalog->findEffect( _linkEffect.key() );
            if ( pEffect == nullptr )
                continue;
            _bApplyingLink = SW_TRUE;
            (void)pTargetSystem->applyEffectSpecToSelf( pAttackerSystem->makeOutgoingSpec( pEffect ) );
            _bApplyingLink = SW_FALSE;
            ++_linkCount;
        }
        _listPendingLinkAttack.clear();
    }

    void ArenaGameModeComponent::grantCompanionExperience( GameObjectManager& manager )
    {
        if ( _companionKillExperience <= 0 )
            return;
        for ( const Unit& unit : _listUnit )
        {
            if ( unit._type != ArenaUnitType::Companion || unit._death.has_value() )
                continue;
            GameObject* const               pBody   = manager.resolveGameObject( unit._object );
            CharacterGrowthComponent* const pGrowth = pBody != nullptr ? pBody->getComponent<CharacterGrowthComponent>() : nullptr;
            if ( pGrowth != nullptr )
                (void)pGrowth->addExperience( _companionKillExperience ); // 오른 레벨 수는 쓰지 않는다
        }
    }

    void ArenaGameModeComponent::updateUnitViews()
    {
        // 이번 프레임의 스냅샷이다. 유닛과 투사체가 뒤 그룹에서 읽으며 틱 전 위치다(틱 안의 쓰기는 틱이 끝난 뒤에 보인다). 이번 프레임 위치가 필요한 쪽은
        // 트랜스폼을 읽는다. 조종자의 판단은 다음 틱 전에(`tryGetUnitPosition`), 카메라는 물리 뒤 단계에서 읽는다.
        _listUnitView.clear();
        _playerObject               = GameObjectHandle{};
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        _playerFocus                                 = pManager->getWorldOrigin().toLocal( float3{ 0.0f, 0.0f, 0.0f } );
        bool                               bFocusSet = false;
        static constexpr HashedNameLiteral kPlayerTeamTag{ "Team.Player" };
        static constexpr HashedNameLiteral kEnemyTeamTag{ "Team.Enemy" };
        const TagID                        playerTeamTag = TagRegistry::requireNative( kPlayerTeamTag ); // 유닛마다 이름으로 찾지 않는다
        const TagID                        enemyTeamTag  = TagRegistry::requireNative( kEnemyTeamTag );
        for ( const Unit& unit : _listUnit )
        {
            GameObject*                   pObject        = pManager->resolveGameObject( unit._object );
            const MeshComponent*          pMesh          = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            const AbilitySystemComponent* pAbilitySystem = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
            if ( pMesh == nullptr || pAbilitySystem == nullptr )
                continue;
            ArenaUnitSnapshot view;
            view._object   = unit._object;
            view._unitID   = unit._unitID;
            view._position = AbsolutePosition{ pManager->getWorldOrigin().toAbsolute( pMesh->getWorldPosition() ) };
            view._type     = unit._type;
            view._bAlive   = unit._death.has_value() == false && pAbilitySystem->getOwnedTagCounts().hasMatchingTag( TargetFilter::getDeadTag() ) == false ? SW_TRUE : SW_FALSE;
            if ( pAbilitySystem->getOwnedTagCounts().hasMatchingTag( playerTeamTag ) )
                view._team = kPlayerTeam;
            else if ( pAbilitySystem->getOwnedTagCounts().hasMatchingTag( enemyTeamTag ) )
                view._team = kEnemyTeam;
            _listUnitView.push_back( view );
            if ( unit._type == ArenaUnitType::Player && bFocusSet == false )
            {
                _playerFocus  = pMesh->getWorldPosition();
                _playerObject = view._object;
                bFocusSet     = true;
            }
        }
    }

    void ArenaGameModeComponent::updatePlayerRespawn( float32 deltaTime )
    {
        const bool bPlayerPresent = hasPendingUnit( ArenaUnitType::Player ) || VectorUtil::containsBy<&Unit::_type>( _listUnit, ArenaUnitType::Player );
        if ( bPlayerPresent )
        {
            _playerRespawn.reset();
            return;
        }
        // 쓰러진 플레이어는 정리된 뒤 잠시 있다가 중앙에 다시 등장한다(웨이브는 이어진다).
        if ( _playerRespawn.has_value() == false )
            _playerRespawn = Countdown( _playerRespawnDelay );
        (void)_playerRespawn->update( GameSeconds{ deltaTime } );
        if ( _playerRespawn->isActive() )
            return;
        _playerRespawn.reset();
        requestUnit( ArenaUnitType::Player, float3{ 0.0f, 0.0f, 0.0f }, 1 );
    }

    void ArenaGameModeComponent::logStatus() const
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        for ( const Unit& unit : _listUnit )
        {
            const GameObject*             pObject        = unit._type == ArenaUnitType::Player ? pManager->resolveGameObject( unit._object ) : nullptr;
            const AbilitySystemComponent* pAbilitySystem = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
            if ( pAbilitySystem == nullptr )
                continue;
            const optional<float32> healthValue = pAbilitySystem->getAttributeValue( CombatAttributes::health() );
            const optional<float32> manaValue   = pAbilitySystem->getAttributeValue( CombatAttributes::mana() );
            if ( healthValue.has_value() == false || manaValue.has_value() == false )
                continue; // 전투 세트가 없는 플레이어는 상태 줄이 없다
            const int32 health = static_cast<int32>( *healthValue );
            const int32 mana   = static_cast<int32>( *manaValue );
            SW_LOG_INFO_ID( "ArenaGameMode.WaveKillsPlayerHP", "[Arena] wave %# · kills %# · player HP %# · MP %# · units %# · projectiles %#", _wave, _killCount, health, mana,
                            static_cast<uint32>( _listUnit.size() ), static_cast<uint32>( _projectiles.getProjectiles().size() ) );
        }
    }

    bool ArenaGameModeComponent::hasPendingUnit( ArenaUnitType type ) const
    {
        return VectorUtil::containsBy<&SpawnRequest::_type>( _listPendingUnit, type );
    }
} // namespace sw
