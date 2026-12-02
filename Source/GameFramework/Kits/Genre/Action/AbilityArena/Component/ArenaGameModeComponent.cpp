#include "pch.h"

#include "GameFramework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "GameFramework/Kits/Genre/Action/AbilityArena/ArenaProjectileQuery.h"
#include "GameFramework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"
#include "GameFramework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "GameFramework/Runtime/Character/Combat/Projectile/ResolvedShot.h"
#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "GameFramework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "GameFramework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "GameFramework/Runtime/Gameplay/Ability/AbilitySaveState.h"
#include "GameFramework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "GameFramework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

namespace sw
{
    namespace
    {
        struct ArenaGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "ARNA" };
            // 디렉터가 세우는 종류마다 짝 열쇠의 위 32 비트를 나눈다(`DerivedSpawnRecord::makeOrderKey`).
            static constexpr uint32 kUnitSpawnKind       = 0; ///< 유닛 몸(아래는 유닛 번호)
            static constexpr uint32 kControllerSpawnKind = 1; ///< 적 AI 조종자(아래는 그 유닛 번호)
            static constexpr uint32 kAutoBattleSpawnKind = 2; ///< 자동 플레이 조종자(한 번에 하나)

            // 상태 바이트에서 원소 하나가 차지하는 가장 작은 크기(`StateIO::list` 가 위조된 개수를 거른다).
            static constexpr uint32 kPendingUnitBytes     = 12 + 4 + 4 + 1;             ///< 자리 · 레벨 · 번호 · 종류
            static constexpr uint32 kMinCargoBytes        = 4 + 4 + 4 + 4;              ///< 탄 번호 · 쏜 유닛 · 빈 스펙 둘
            static constexpr uint32 kAttributeValueBytes  = 4 + 4;                      ///< 빈 이름 · 값
            static constexpr uint32 kMinRestoredUnitBytes = 4 + 1 + 12 + 1 + 4 + 4 + 1; ///< 번호 · 종류 · 자리 · 쓰러짐 깃발 · 몸 · 조종자 · 보기 깃발

            /** @brief 있을 수도 없을 수도 있는 시계 하나입니다(깃발 + 남은 시간). */
            static void serializeOptionalCountdown( StateIO& io, optional<Countdown>& inoutCountdown )
            {
                uint8 bHas = inoutCountdown.has_value() ? SW_TRUE : SW_FALSE;
                io.flag( bHas );
                if ( bHas == SW_FALSE )
                {
                    if ( io.isReading() )
                        inoutCountdown.reset();
                    return;
                }
                if ( io.isReading() )
                    inoutCountdown.emplace();
                io.value( *inoutCountdown );
            }

            /** @brief 이름 · 값 목록입니다(SetByCaller · 쏜 쪽 어트리뷰트 스냅샷). */
            static void serializeAttributeValues( StateIO& io, vector<SavedAttributeValue>& inoutListValue )
            {
                io.list( inoutListValue, kAttributeValueBytes, [&io]( SavedAttributeValue& entry )
                {
                    io.value( entry._attribute );
                    io.value( entry._value );
                } );
            }

            /**
             * @brief 탄이 실은 이펙트 스펙 하나입니다. 정의는 카탈로그 id 로, 맵은 이름 차례로 놓습니다(어빌리티 상태 `SavedAbilityEffect` 와 같은 칸).
             * @details 건 쪽 핸들은 싣지 않는다 — 짐의 쏜 유닛 번호로 다시 세운 몸에 잇는다(`onFlush`). 카탈로그 밖에서 만든 정의는 다른 실행에서 찾을 길이 없어 빈 스펙으로 놓인다.
             */
            static void serializeEffect( StateIO& io, AbilityEffectSpec& inoutEffect )
            {
                hashed_string effectID = inoutEffect._pDef != nullptr ? inoutEffect._pDef->_id : hashed_string{};
                io.value( effectID );
                if ( io.isReading() )
                    inoutEffect = AbilityEffectSpec{};
                if ( effectID.empty() )
                    return;
                if ( io.isReading() )
                {
                    const AbilityCatalog* pCatalog = game::findSubsystem<const AbilityCatalog>();
                    inoutEffect._pDef              = pCatalog != nullptr ? pCatalog->findEffect( effectID ) : nullptr;
                    if ( io.check( inoutEffect._pDef != nullptr ) == false )
                        return;
                }
                io.value( inoutEffect._level );
                io.value( inoutEffect._context._sourceName );
                vector<SavedAttributeValue> listSetByCaller;
                vector<SavedAttributeValue> listSourceAttribute;
                vector<string>              listDynamicTag;
                if ( io.isWriting() )
                {
                    SavedAttributeValue::collectSorted( inoutEffect._mapSetByCaller, listSetByCaller );
                    SavedAttributeValue::collectSorted( inoutEffect._mapSourceAttribute, listSourceAttribute );
                    for ( const TagID& tag : inoutEffect._dynamicGrantedTags.getTags() )
                    {
                        listDynamicTag.push_back( string( tag.getString() ) );
                    }
                }
                serializeAttributeValues( io, listSetByCaller );
                serializeAttributeValues( io, listSourceAttribute );
                io.list( listDynamicTag );
                if ( io.isReading() == false || io.isOk() == false )
                    return;
                for ( const SavedAttributeValue& entry : listSetByCaller )
                {
                    inoutEffect._mapSetByCaller.insert_or_assign( entry._attribute, entry._value );
                }
                for ( const SavedAttributeValue& entry : listSourceAttribute )
                {
                    inoutEffect._mapSourceAttribute.insert_or_assign( entry._attribute, entry._value );
                }
                for ( const string& tagText : listDynamicTag )
                {
                    inoutEffect._dynamicGrantedTags.addTag( TagID::request( tagText ) );
                }
            }

            /**
             * @brief 맞은 유닛 @p target 에 짐의 스펙을 틱 뒤(게임 스레드)에 겁니다. 대상은 다른 워커가 틱하고 있을 수 있다. 무적이면 이펙트의 BlockedTag 가 막는다.
             * @details 맞은 자리(탄이 닿은 점 · 나는 방향)를 피해 스펙에 싣는다 — 이 탄으로 쓰러지면 치명 신호가 그 방향을 쓴다(`AbilityEffectSpec::setHit`).
             */
            static void applyCargo( GameObjectManager& manager, GameObjectHandle target, const AbilityEffectSpec& damageEffect, const AbilityEffectSpec& extraEffect, const ProjectileEvent& event )
            {
                GameObjectManager* pManager  = &manager;
                AbilityEffectSpec  hitEffect = damageEffect;
                HitInfo            hit;
                hit._point     = manager.getWorldOrigin().toLocal( event._hit._position );
                hit._normal    = event._hit._normal;
                hit._direction = event._projectile.getSpeed() > MathUtil::kEpsilon ? event._projectile._velocity.normalize() : float3{};
                hitEffect.setHit( hit );
                manager.executeOrDeferPostTick( SW_DELEGATE_LAMBDA( GameObjectManager::PostTickDelegate, [pManager, target, hitEffect, extraEffect]()
                {
                    GameObject*             pTarget        = pManager->resolveGameObject( target );
                    AbilitySystemComponent* pAbilitySystem = pTarget != nullptr ? pTarget->getComponent<AbilitySystemComponent>() : nullptr;
                    if ( pAbilitySystem == nullptr )
                        return;
                    if ( hitEffect.isValid() )
                        (void)pAbilitySystem->applyGameplayEffectSpecToSelf( hitEffect ); // 대상 태그 조건에 막히면 무효 핸들 — 안 걸리는 것이 규칙이다
                    if ( extraEffect.isValid() )
                        (void)pAbilitySystem->applyGameplayEffectSpecToSelf( extraEffect ); // 대상 태그 조건에 막히면 무효 핸들 — 안 걸리는 것이 규칙이다
                    // 피격음은 이펙트의 큐(`AbilityPresentation.Hit.*`)가 카탈로그의 `<AbilityPresentation>` 로 낸다 — 여기서 따로 내지 않는다.
                } ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ArenaGameModeComponent::ArenaGameModeComponent()
        : _listUnit{}
        , _listUnitView{}
        , _projectiles{}
        , _listProjectileCargo{}
        , _listPendingUnit{}
        , _listRestoredUnit{}
        , _restoredAutoBattleBytes{}
        , _playerFocus{ 0.0f, 0.0f, 0.0f }
        , _playerObject{}
        , _autoBattleObject{}
        , _playerRespawn{}
        , _playerShotCount{ 0 }
        , _unitIDs{}
        , _bUnitsRequested{ SW_FALSE }
        , _bPossessionDirty{ SW_FALSE }
        , _bStateRestored{ SW_FALSE }
        , _reserved{ 0 }
    {
        _projectiles.setPlaneNormal( float3{ 0.0f, 1.0f, 0.0f } ); // 탄은 아레나 바닥 위 발 높이 평면에서 난다
    }

    ArenaGameModeComponent::~ArenaGameModeComponent() = default;

    bool ArenaGameModeComponent::startGame()
    {
        const AbilityCatalog* pCatalog = game::findSubsystem<const AbilityCatalog>();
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
        startStatusLog( _statusLogIntervalSeconds );
        return true;
    }

    void ArenaGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "ArenaGameMode.ArenaReadyWASDMove", "[Arena] arena is ready - WASD move, J/Space melee, K/2 fireball, L/3 heal, LeftShift/4 dash" );
    }

    void ArenaGameModeComponent::serializeGameState( StateIO& io )
    {
        using Internal = ArenaGameModeComponentInternal;
        // 웨이브 · 처치 수는 상태 칸이다(`GameModeComponent::serializeState` 가 싣는다). 여기는 다음 틱을 바꾸는 나머지 — 유닛 · 탄 · 짐 · 대기 · 시계 · 보기다.
        io.header( Internal::kStateFormat );
        io.value( _unitIDs );
        io.value( _projectiles );
        io.list( _listProjectileCargo, Internal::kMinCargoBytes, [&io]( ProjectileCargo& cargo )
        {
            io.value( cargo._projectileID );
            io.value( cargo._shooterUnitID );
            Internal::serializeEffect( io, cargo._damageEffect );
            Internal::serializeEffect( io, cargo._extraEffect );
        } );
        io.list( _listPendingUnit, Internal::kPendingUnitBytes, [&io]( SpawnRequest& request )
        {
            io.value( request._position );
            io.value( request._level );
            io.value( request._unitID );
            io.enumValue( request._kind, ArenaUnitKind::Caster );
        } );
        Internal::serializeOptionalCountdown( io, _playerRespawn );
        io.value( _playerShotCount );
        io.value( _playerFocus );
        uint8 bUnitsRequested = _bUnitsRequested;
        io.flag( bUnitsRequested );

        // 유닛은 파생 오브젝트라 기록마다 몸 · 조종자 상태 바이트를 싣는다. 핸들은 월드마다 달라 싣지 않는다 — 유닛 번호가 짝 열쇠다.
        vector<RestoredUnit> listUnit;
        vector<uint8>        autoBattleBytes;
        if ( io.isWriting() && _bStateRestored == SW_TRUE )
        {
            listUnit        = _listRestoredUnit; // 읽고 아직 세우기 전이다 — 읽은 그대로가 상태다
            autoBattleBytes = _restoredAutoBattleBytes;
        }
        else if ( io.isWriting() )
        {
            const GameObjectManager* pManager = getObjectManager();
            for ( const ArenaUnit& unit : _listUnit )
            {
                RestoredUnit& saved        = listUnit.emplace_back();
                saved._unitID              = unit._unitID;
                saved._kind                = unit._kind;
                saved._death               = unit._death;
                const GameObject*    pBody = findGameObject( unit._object );
                const MeshComponent* pMesh = pBody != nullptr ? pBody->getComponent<MeshComponent>() : nullptr;
                if ( pMesh != nullptr && pManager != nullptr )
                {
                    saved._position = pManager->getWorldOrigin().toAbsolute( pMesh->getLocalPosition() );
                    ComponentStateCodec::captureObject( *pBody, saved._bodyBytes );
                }
                if ( const GameObject* pController = findGameObject( unit._controller ) )
                    ComponentStateCodec::captureObject( *pController, saved._controllerBytes );
                if ( const ArenaUnitView* pView = VectorUtil::findBy<&ArenaUnitView::_object>( _listUnitView, unit._object ) )
                    saved._view = *pView;
            }
            if ( const GameObject* pAutoBattle = findGameObject( _autoBattleObject ) )
                ComponentStateCodec::captureObject( *pAutoBattle, autoBattleBytes );
        }
        io.list( listUnit, Internal::kMinRestoredUnitBytes, [this, &io]( RestoredUnit& unit )
        {
            io.value( unit._unitID );
            io.enumValue( unit._kind, ArenaUnitKind::Caster );
            io.check( unit._unitID != IDAllocator<uint32>::kInvalid && unit._unitID < _unitIDs.getNextValue() );
            io.value( unit._position );
            Internal::serializeOptionalCountdown( io, unit._death );
            io.list( unit._bodyBytes );
            io.list( unit._controllerBytes );
            uint8 bHasView = unit._view.has_value() ? SW_TRUE : SW_FALSE;
            io.flag( bHasView );
            if ( bHasView == SW_FALSE )
                return;
            if ( io.isReading() )
                unit._view.emplace();
            ArenaUnitView& view = *unit._view;
            io.value( view._position._value );
            io.value( view._team );
            io.flag( view._bAlive );
        } );
        io.list( autoBattleBytes );
        io.end();
        if ( io.isReading() == false || io.isOk() == false )
            return;
        _bUnitsRequested         = bUnitsRequested;
        _listRestoredUnit        = std::move( listUnit );
        _restoredAutoBattleBytes = std::move( autoBattleBytes );
        _bStateRestored          = SW_TRUE; // 이어서 걷기(`despawnViews`)가 오고 다음 플러시가 이 기록대로 다시 세운다
    }

    void ArenaGameModeComponent::onStateRestored( bool bRestored )
    {
        // 실패해도 앞 상태로 되돌려 읽었다. 어느 쪽이든 다음 플러시가 읽은 유닛을 다시 세운다.
        if ( bRestored )
            SW_LOG_INFO_ID( "ArenaGameMode.ArenaStateRestoredWave", "[Arena] arena state restored - wave %#, %# kills", _wave, _killCount );
        else
            SW_LOG_WARNING_ID( "ArenaGameMode.SavedArenaStateDoes", "[Arena] the saved arena state does not match this build - the arena keeps its previous state" );
    }

    void ArenaGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( _bUnitsRequested == SW_FALSE )
        {
            // 처음이거나 상태를 저장하기 전에 정리한 뒤다. 플레이어와 현재 웨이브를 스폰한다.
            _bUnitsRequested = SW_TRUE;
            requestUnit( ArenaUnitKind::Player, float3{ 0.0f, 0.0f, 0.0f }, 1 );
            requestWave( _wave == 0 );
        }
        if ( deltaTime > 0.0f )
        {
            updateUnits( deltaTime );
            updatePlayerRespawn( deltaTime );
        }
        updateUnitViews();
        if ( deltaTime > 0.0f )
            stepProjectiles( deltaTime ); // 방금 적은 스냅샷으로 맞음을 본다

        // 빙의는 틱이 끝난 뒤에 한다. 자동 플레이 스위치와 플레이어 폰을 조종하는 조종자가 다르면 플러시를 잡는다(`hasPendingSpawn`).
        const PawnComponent* pPlayerPawn = findPlayerPawn();
        if ( pPlayerPawn != nullptr )
        {
            const bool bWantAI = isAutoPlayOn();
            _bPossessionDirty  = pPlayerPawn->isPossessed() == false || bWantAI != isPlayerDrivenByAI() ? SW_TRUE : SW_FALSE;
        }
    }

    void ArenaGameModeComponent::onViewsDespawned()
    {
        _listUnit.clear();
        _listUnitView.clear();
        _playerObject     = GameObjectHandle{};
        _autoBattleObject = GameObjectHandle{};
        _bPossessionDirty = SW_FALSE;
        if ( _bStateRestored == SW_TRUE )
            return; // 읽은 판(탄 · 짐 · 대기 · 시계)은 그대로 두고 다음 플러시가 유닛을 다시 세운다
        // 읽지 않고 걷었다(플레이 끝) — 판을 비우고 다음 틱이 플레이어와 현재 웨이브를 다시 요청한다.
        _projectiles.clear();
        _listProjectileCargo.clear();
        _listPendingUnit.clear();
        _playerRespawn.reset();
        _bUnitsRequested = SW_FALSE;
    }

    // ------------------------------------------------------------------------------
    // 다른 컴포넌트가 읽는 것
    // ------------------------------------------------------------------------------
    const ArenaUnitView* ArenaGameModeComponent::findUnitView( GameObjectHandle object ) const
    {
        const ArenaUnitView* pView = _listUnitView.data();
        for ( size_t viewIndex = 0; viewIndex < _listUnitView.size(); ++viewIndex )
        {
            if ( pView[viewIndex]._object == object )
                return pView + viewIndex;
        }
        return nullptr;
    }

    const ArenaUnitView* ArenaGameModeComponent::findNearestHostileView( GameObjectHandle from, float32 maxRange ) const
    {
        const ArenaUnitView* pFrom = findUnitView( from );
        if ( pFrom == nullptr )
            return nullptr;
        const ArenaUnitView* pView           = _listUnitView.data();
        const ArenaUnitView* pNearest        = nullptr;
        float32              nearestDistance = maxRange;
        for ( size_t viewIndex = 0; viewIndex < _listUnitView.size(); ++viewIndex )
        {
            const ArenaUnitView& candidate         = pView[viewIndex];
            const bool           bNotHostileTarget = candidate._object == from || candidate._bAlive == SW_FALSE || isHostileTeam( pFrom->_team, candidate._team ) == false;
            if ( bNotHostileTarget )
                continue;
            const float32 distance = float3::getDistance( pFrom->_position._value, candidate._position._value );
            if ( distance <= nearestDistance )
            {
                nearestDistance = distance;
                pNearest        = &candidate;
            }
        }
        return pNearest;
    }

    bool ArenaGameModeComponent::findUnitPosition( GameObjectHandle object, float3& outPosition ) const
    {
        const GameObjectManager* pManager = getObjectManager();
        const GameObject*        pObject  = pManager != nullptr && findUnitView( object ) != nullptr ? pManager->resolveGameObject( object ) : nullptr;
        // 유닛 틱(병렬)에서도 불린다 — 트랜스폼은 남 읽기 길로 찾는다(`kTickReadSafe`).
        const MeshComponent* pMesh = pObject != nullptr ? pObject->getTickSafeComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return false;
        outPosition = pMesh->getWorldPosition();
        return true;
    }

    bool ArenaGameModeComponent::findNearestHostilePosition( GameObjectHandle from, float3& outPosition ) const
    {
        const ArenaUnitView* pNearest = findNearestHostileView( from, _hostileSearchRadius );
        return pNearest != nullptr && findUnitPosition( pNearest->_object, outPosition );
    }

    bool ArenaGameModeComponent::isPlayerDrivenByAI() const
    {
        const GameObjectManager* pManager    = getObjectManager();
        const PawnComponent*     pPlayerPawn = findPlayerPawn();
        return pManager != nullptr && pPlayerPawn != nullptr && ControlSystem::isPawnControlledBy( *pManager, *pPlayerPawn, _autoBattleObject );
    }

    const PawnComponent* ArenaGameModeComponent::findPlayerPawn() const
    {
        return findOn<PawnComponent>( _playerObject );
    }

    GameObjectHandle ArenaGameModeComponent::findNearestHostile( const AbilitySystemComponent& from, float32 maxRange ) const
    {
        const GameObject*    pFromOwner = from.getOwner();
        const ArenaUnitView* pNearest   = pFromOwner != nullptr ? findNearestHostileView( pFromOwner->getHandle(), maxRange ) : nullptr;
        return pNearest != nullptr ? pNearest->_object : GameObjectHandle{};
    }

    void ArenaGameModeComponent::launchProjectile( const AbilitySystemComponent& from, const float3& facing, const hashed_string& projectileID, const AbilityEffectSpec& damageEffect,
                                                   const AbilityEffectSpec& extraEffect ) const
    {
        const GameObject*        pFrom     = from.getOwner();
        const ArenaUnitView*     pFromView = pFrom != nullptr ? findUnitView( pFrom->getHandle() ) : nullptr;
        const GameObjectManager* pManager  = getObjectManager();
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
        pManager->executeOrDeferPostTickOnScene( [self, request]( GameObjectManager& sceneManager )
        {
            ArenaGameModeComponent* pGameMode = sceneManager.resolveComponent( self );
            if ( pGameMode != nullptr )
                pGameMode->spawnProjectile( request );
        } );
    }

    const ArenaGameModeComponent* ArenaGameModeComponent::findForUnit( const AbilitySystemComponent& unit )
    {
        const GameObject*         pOwner   = unit.getOwner();
        const GameObjectManager*  pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const ArenaUnitComponent* pUnit    = pOwner != nullptr ? pOwner->getComponent<ArenaUnitComponent>() : nullptr;
        if ( pManager == nullptr || pUnit == nullptr )
            return nullptr;
        return resolve<ArenaGameModeComponent>( *pManager, pUnit->getGameMode() );
    }

    const ArenaGameModeComponent* ArenaGameModeComponent::findForPawn( const PawnComponent& pawn )
    {
        const GameObject*         pOwner   = pawn.getOwner();
        const GameObjectManager*  pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const ArenaUnitComponent* pUnit    = pOwner != nullptr ? pOwner->getComponent<ArenaUnitComponent>() : nullptr;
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
            const ArenaUnitKind kind = spawnIndex < gruntCount ? ArenaUnitKind::Grunt : ArenaUnitKind::Caster;
            requestUnit( kind, position, level );
        }
        SW_LOG_INFO_ID( "ArenaGameMode.WaveGruntsCastersLevel", "[Arena] wave %# - %# grunts, %# casters (level %#)", _wave, gruntCount, casterCount, level );
    }

    void ArenaGameModeComponent::requestUnit( ArenaUnitKind kind, const float3& position, int32 level )
    {
        SpawnRequest request;
        request._kind     = kind;
        request._position = position;
        request._level    = level;
        _listPendingUnit.push_back( request );
    }

    void ArenaGameModeComponent::onFlush( GameObjectManager& manager, bool bRespawnViews )
    {
        (void)bRespawnViews; // 플레이어와 웨이브는 틱이 요청한다(`_bUnitsRequested`). 여기서는 읽은 유닛과 쌓인 것만 스폰한다.
        AIControllerComponent* pRestoredAutoBattle = nullptr;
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
            for ( ProjectileCargo& cargo : _listProjectileCargo )
            {
                const ArenaUnit* const pShooter = VectorUtil::findBy<&ArenaUnit::_unitID>( _listUnit, cargo._shooterUnitID );
                const GameObjectHandle shooter  = pShooter != nullptr ? pShooter->_object : GameObjectHandle{};
                for ( AbilityEffectSpec* pEffect : { &cargo._damageEffect, &cargo._extraEffect } )
                {
                    pEffect->_context._instigator   = pEffect->isValid() ? shooter : GameObjectHandle{};
                    pEffect->_context._effectCauser = pEffect->_context._instigator;
                }
            }
            if ( _restoredAutoBattleBytes.empty() == false )
                pRestoredAutoBattle = spawnAutoBattleController( manager );
        }
        for ( const SpawnRequest& request : _listPendingUnit )
        {
            (void)spawnUnit( manager, request ); // 하나가 실패해도 나머지는 스폰한다. 실패한 플레이어는 다시 등장할 시간이 지나면 다시 스폰한다.
        }
        _listPendingUnit.clear();
        syncPlayerPossession( manager );
        // 조종자 상태는 빙의한 뒤에 입힌다(적 AI 조종자와 같은 차례).
        if ( pRestoredAutoBattle != nullptr && pRestoredAutoBattle->getOwner() != nullptr )
            ComponentStateCodec::restoreObject( *pRestoredAutoBattle->getOwner(), _restoredAutoBattleBytes );
        _restoredAutoBattleBytes.clear();
    }

    void ArenaGameModeComponent::spawnRestoredUnit( GameObjectManager& manager, const RestoredUnit& restored )
    {
        if ( restored._bodyBytes.empty() )
            return; // 저장할 때 몸이 이미 없던 기록이다 — 다음 갱신이 걷던 것이라 세우지 않는다
        SpawnRequest request;
        request._kind     = restored._kind;
        request._position = restored._position;
        request._unitID   = restored._unitID; // 레벨 배율은 몸 상태(어트리뷰트 base)가 싣는다
        if ( spawnUnit( manager, request ) == false || _listUnit.empty() || _listUnit.back()._unitID != restored._unitID )
        {
            SW_LOG_ERROR_ID( "ArenaGameMode.RestoredUnitNotSpawned", "[Arena] restored unit %# could not be spawned again - the replay leaves the recording here", restored._unitID );
            return;
        }
        ArenaUnit& unit   = _listUnit.back();
        unit._death       = restored._death;
        GameObject* pBody = manager.resolveGameObject( unit._object );
        ComponentStateCodec::restoreObject( *pBody, restored._bodyBytes ); // `spawnUnit` 이 몸을 보았다
        GameObject* pController = manager.resolveGameObject( unit._controller );
        if ( pController != nullptr && restored._controllerBytes.empty() == false )
            ComponentStateCodec::restoreObject( *pController, restored._controllerBytes );
        // 모델 회전은 몸이 틱마다 바라보는 쪽에서 다시 적는다 — 쓰러진 몸은 다시 적지 않으므로 여기서 맞춘다.
        MeshComponent*            pMesh  = pBody->getComponent<MeshComponent>();
        const ArenaUnitComponent* pUnit  = pBody->getComponent<ArenaUnitComponent>();
        const float3&             facing = pUnit->getFacing();
        pMesh->setLocalRotation( float3{ 0.0f, MathUtil::atan2( facing._x, facing._z ), 0.0f } );
        if ( restored._view.has_value() == false )
            return;
        ArenaUnitView view = *restored._view;
        view._object       = unit._object;
        view._unitID       = unit._unitID;
        view._kind         = unit._kind;
        _listUnitView.push_back( view );
        if ( unit._kind == ArenaUnitKind::Player && _playerObject.isValid() == false )
            _playerObject = unit._object;
    }

    bool ArenaGameModeComponent::spawnUnit( GameObjectManager& manager, const SpawnRequest& request )
    {
        const bool    bPlayer    = request._kind == ArenaUnitKind::Player;
        const string& prefabPath = findUnitPrefabPath( request._kind );
        const utf8*   pName      = bPlayer ? "ArenaPlayer" : ( request._kind == ArenaUnitKind::Caster ? "ArenaCaster" : "ArenaGrunt" );
        // 늘기만 해서 리플레이 키의 짝 열쇠로 쓴다. 세우지 못하면 번호 하나를 버린다. 복원한 유닛은 읽은 번호 그대로다
        const uint32            unitID              = request._unitID != IDAllocator<uint32>::kInvalid ? request._unitID : _unitIDs.allocate();
        const uint64            orderKey            = DerivedSpawnRecord::makeOrderKey( ArenaGameModeComponentInternal::kUnitSpawnKind, unitID );
        GameObject*             pObject             = spawnPrefab( manager, prefabPath, orderKey, pName, bPlayer ? PrefabPoolPolicy{} : _enemyPool ); // 플레이어 몸은 다시 등장할 때만 스폰한다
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
        const hashed_string& setID = _arrAbilitySet[request._kind].key();
        if ( pAbilitySystem->grantAbilitySet( setID ) == false )
        {
            SW_LOG_WARNING_ID( "ArenaGameMode.AbilitySetMissingAbilities", "[Arena] ability set '%#' is missing - is abilities.xml loaded?", setID.c_str() );
            releaseSpawned( manager, prefabPath, handle );
            return false;
        }
        // 웨이브가 오르면 적의 체력과 공격력이 오른다(이펙트의 perLevel 이 붙은 값만 커진다).
        if ( request._level > 1 )
        {
            const float32           levelScale  = 1.0f + _statScalePerLevel * static_cast<float32>( request._level - 1 );
            const optional<float32> maxHealth   = pAbilitySystem->getAttributeBaseValue( CombatAttributes::maxHealth() );
            const optional<float32> attackPower = pAbilitySystem->getAttributeBaseValue( CombatAttributes::attackPower() );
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

        pMesh->setLocalPosition( manager.getWorldOrigin().toLocal( request._position ) );
        const float3 facing = ArenaUnitComponent::flattenDirection( float3{ 0.0f, 0.0f, 0.0f } - request._position, float3{ 0.0f, 0.0f, 1.0f } );
        pUnitComponent->assignGameMode( getOwner()->getHandle(), facing );

        ArenaUnit unit;
        unit._object = pObject->getHandle();
        unit._unitID = unitID;
        unit._kind   = request._kind;
        if ( bPlayer == false )
            unit._controller = spawnEnemyController( manager, request._kind, unitID, *pPawn );
        _listUnit.push_back( unit );
        return true;
    }

    GameObjectHandle ArenaGameModeComponent::spawnEnemyController( GameObjectManager& manager, ArenaUnitKind kind, uint32 unitID, PawnComponent& pawn )
    {
        const string&          prefabPath = findEnemyAIPrefabPath( kind );
        const uint64           orderKey   = DerivedSpawnRecord::makeOrderKey( ArenaGameModeComponentInternal::kControllerSpawnKind, unitID );
        GameObject*            pObject    = spawnPrefab( manager, prefabPath, orderKey, kind == ArenaUnitKind::Caster ? "ArenaCasterAI" : "ArenaGruntAI", _enemyAIPool );
        AIControllerComponent* pAI        = pObject != nullptr ? pObject->getComponent<AIControllerComponent>() : nullptr;
        if ( pAI == nullptr )
        {
            SW_LOG_WARNING_ID( "ArenaGameMode.AIPrefabNoAI", "[Arena] AI prefab '%#' has no AI controller - the enemy stands still", prefabPath.c_str() );
            GameObjectHandle handle = pObject != nullptr ? pObject->getHandle() : GameObjectHandle{};
            releaseSpawned( manager, prefabPath, handle );
            return GameObjectHandle{};
        }
        pAI->possess( pawn );
        return pObject->getHandle();
    }

    const string& ArenaGameModeComponent::findUnitPrefabPath( ArenaUnitKind kind ) const
    {
        if ( kind == ArenaUnitKind::Player )
            return _playerPrefab.path();
        return ( kind == ArenaUnitKind::Caster ? _casterPrefab : _gruntPrefab ).path();
    }

    const string& ArenaGameModeComponent::findEnemyAIPrefabPath( ArenaUnitKind kind ) const
    {
        return ( kind == ArenaUnitKind::Caster ? _casterAIPrefab : _gruntAIPrefab ).path();
    }

    void ArenaGameModeComponent::retireUnit( GameObjectManager& manager, ArenaUnit& inoutUnit )
    {
        // 조종자를 먼저 돌려준다 — 되돌리기가 몸을 놓은 뒤 몸의 폰이 비어 돌아간다.
        if ( inoutUnit._kind != ArenaUnitKind::Player )
            releaseSpawned( manager, findEnemyAIPrefabPath( inoutUnit._kind ), inoutUnit._controller );
        releaseSpawned( manager, findUnitPrefabPath( inoutUnit._kind ), inoutUnit._object );
    }

    void ArenaGameModeComponent::syncPlayerPossession( GameObjectManager& manager )
    {
        _bPossessionDirty    = SW_FALSE;
        PawnComponent* pPawn = findOn<PawnComponent>( _playerObject );
        if ( pPawn == nullptr )
            return;
        if ( isAutoPlayOn() )
        {
            GameObject*            pObject = manager.resolveGameObject( _autoBattleObject );
            AIControllerComponent* pAI     = pObject != nullptr ? pObject->getComponent<AIControllerComponent>() : nullptr;
            if ( pAI == nullptr )
                pAI = spawnAutoBattleController( manager );
            if ( pAI == nullptr )
            {
                SW_LOG_WARNING_ID( "ArenaGameMode.AutoBattlePrefabNo", "[Arena] auto battle prefab '%#' has no AI controller - auto play cannot take the player", _autoBattleAIPrefab.c_str() );
                return;
            }
            if ( isPlayerDrivenByAI() == false )
                pAI->possess( *pPawn );
            return;
        }
        // 자동 플레이를 끄면 플레이어 0 의 조종자가 되찾는다(씬에 없으면 만든다).
        (void)ControlSystem::returnPawnToPlayer( manager, *pPawn, _autoBattleObject );
    }

    AIControllerComponent* ArenaGameModeComponent::spawnAutoBattleController( GameObjectManager& manager )
    {
        GameObject* pObject = spawnPrefab( manager, _autoBattleAIPrefab, DerivedSpawnRecord::makeOrderKey( ArenaGameModeComponentInternal::kAutoBattleSpawnKind, 0 ), "ArenaAutoBattleAI" );
        _autoBattleObject   = pObject != nullptr ? pObject->getHandle() : GameObjectHandle{};
        return pObject != nullptr ? pObject->getComponent<AIControllerComponent>() : nullptr;
    }

    void ArenaGameModeComponent::spawnProjectile( const ProjectileRequest& request )
    {
        if ( isStarted() == false )
            return;
        // 날아가는 값은 탄 정의다(어빌리티는 어느 탄인지와 실을 스펙만 정한다). 아레나에는 벽이 없어 날지 않거나 사거리가 없는 탄은 받지 않는다.
        const ProjectileCatalog* pCatalog    = game::findSubsystem<const ProjectileCatalog>();
        const ProjectileDef*     pProjectile = pCatalog != nullptr ? pCatalog->find( request._projectileID ) : nullptr;
        if ( pProjectile == nullptr || pProjectile->_speed <= 0.0f || pProjectile->_range <= 0.0f )
        {
            SW_LOG_ERROR_ID( "ArenaGameMode.ProjectileUnusable", "[Arena] projectile '%#' is not in the projectile catalog or does not fly with a range - not fired", request._projectileID.c_str() );
            return;
        }
        const ResolvedShot shot       = ResolvedShot::resolve( *pProjectile, {}, {} );
        const float3       origin     = request._origin + request._direction * ( _unitRadius + shot._radius );
        ProjectileState    projectile = ProjectileState::launch( shot, origin, request._direction, 0.0f ); // 바닥 평면에 묶여 중력은 의미가 없다
        projectile._team              = request._team;
        ProjectileCargo cargo;
        cargo._damageEffect  = request._damageEffect;
        cargo._extraEffect   = request._extraEffect;
        cargo._projectileID  = _projectiles.spawn( projectile );
        cargo._shooterUnitID = request._shooterUnitID;
        _listProjectileCargo.push_back( cargo );
        if ( request._team == ArenaUnitView::kPlayerTeam )
            ++_playerShotCount;
    }

    const ProjectileState* ArenaGameModeComponent::findProjectile( uint32 projectileID ) const
    {
        const vector<ProjectileState>& listProjectile = _projectiles.getProjectiles();
        const ProjectileState*         pProjectile    = listProjectile.data(); // 여러 모습이 같은 그룹에서 함께 읽으므로 첨자 대신 포인터로
        for ( size_t index = 0; index < listProjectile.size(); ++index )
        {
            if ( pProjectile[index]._id == projectileID )
                return pProjectile + index;
        }
        return nullptr;
    }

    void ArenaGameModeComponent::stepProjectiles( float32 deltaTime )
    {
        const ArenaProjectileQuery query( _listUnitView, _unitRadius, _arenaHalfSize + 2.0f );
        GameObjectManager*         pManager = getObjectManager();
        for ( const ProjectileEvent& event : _projectiles.step( deltaTime, query ) )
        {
            const uint32         projectileID = event._projectile._id;
            const bool           bUnitHit     = event._kind == ProjectileEvent::Kind::Hit && event._hit._kind == ProjectileHitKind::Target && pManager != nullptr;
            const ArenaUnitView* pVictim      = bUnitHit ? query.findView( event._hit._other ) : nullptr;
            if ( pVictim != nullptr )
            {
                for ( const ProjectileCargo& cargo : _listProjectileCargo )
                {
                    if ( cargo._projectileID == projectileID )
                        ArenaGameModeComponentInternal::applyCargo( *pManager, pVictim->_object, cargo._damageEffect, cargo._extraEffect, event );
                }
            }
            if ( event._projectile._bAlive == SW_FALSE )
                dropCargo( projectileID );
        }
    }

    void ArenaGameModeComponent::dropCargo( uint32 projectileID )
    {
        for ( size_t index = 0; index < _listProjectileCargo.size(); ++index )
        {
            if ( _listProjectileCargo[index]._projectileID != projectileID )
                continue;
            _listProjectileCargo[index] = _listProjectileCargo.back();
            _listProjectileCargo.pop_back();
            return;
        }
    }

    // ------------------------------------------------------------------------------
    // 갱신(PrePhysics). 이 그룹에서는 디렉터만 돈다.
    // ------------------------------------------------------------------------------
    void ArenaGameModeComponent::updateUnits( float32 deltaTime )
    {
        GameObjectManager* pManager = getObjectManager();
        if ( pManager == nullptr )
            return;
        uint32 aliveEnemyCount    = 0;
        bool   bAnyEnemyLingering = false;
        for ( size_t unitIndex = _listUnit.size(); unitIndex > 0; --unitIndex )
        {
            ArenaUnit&              unit           = _listUnit[unitIndex - 1];
            GameObject*             pObject        = pManager->resolveGameObject( unit._object );
            AbilitySystemComponent* pAbilitySystem = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
            if ( pAbilitySystem == nullptr )
            {
                retireUnit( *pManager, unit ); // 몸이 사라졌다 — 조종자는 돌려준다
                _listUnit.erase( _listUnit.begin() + static_cast<ptrdiff_t>( unitIndex - 1 ) );
                continue;
            }
            if ( unit._death.has_value() == false && pAbilitySystem->getOwnedTagCounts().hasMatchingTag( CombatAttributeSet::getDeadTag() ) )
            {
                unit._death = Countdown( _deathLifeSpanSeconds );
                if ( unit._kind == ArenaUnitKind::Player )
                {
                    SW_LOG_INFO_ID( "ArenaGameMode.PlayerFellWaveAfter", "[Arena] the player fell on wave %# after %# kills", _wave, _killCount );
                    getSoundQueue().queueEvent( _playerFellSound );
                }
                else
                {
                    ++_killCount;
                    getSoundQueue().queueEvent( _enemyFellSound );
                }
            }
            if ( unit._death.has_value() )
            {
                // 유닛이 납작해지는 동안 기다렸다가 정리한다. 조종하던 AI 조종자도 함께 정리한다.
                (void)unit._death->update( GameSeconds{ deltaTime } );
                if ( unit._death->isActive() == false )
                {
                    retireUnit( *pManager, unit );
                    _listUnit.erase( _listUnit.begin() + static_cast<ptrdiff_t>( unitIndex - 1 ) );
                    continue;
                }
                if ( unit._kind != ArenaUnitKind::Player )
                    bAnyEnemyLingering = true;
                continue;
            }
            if ( unit._kind != ArenaUnitKind::Player )
                ++aliveEnemyCount;
        }
        const bool bWaveCleared = aliveEnemyCount == 0 && bAnyEnemyLingering == false && _listPendingUnit.empty();
        if ( bWaveCleared )
            requestWave( true );
    }

    void ArenaGameModeComponent::updateUnitViews()
    {
        // 이번 프레임의 스냅샷이다. 유닛과 투사체가 뒤 그룹에서 읽으며 틱 전 위치다(틱 안의 쓰기는 틱이 끝난 뒤에 보인다). 이번 프레임 위치가 필요한 쪽은
        // 트랜스폼을 읽는다. 조종자의 판단은 다음 틱 전에(`findUnitPosition`), 카메라는 물리 뒤 단계에서 읽는다.
        _listUnitView.clear();
        _playerObject               = GameObjectHandle{};
        GameObjectManager* pManager = getObjectManager();
        if ( pManager == nullptr )
            return;
        _playerFocus   = pManager->getWorldOrigin().toLocal( float3{ 0.0f, 0.0f, 0.0f } );
        bool bFocusSet = false;
        for ( const ArenaUnit& unit : _listUnit )
        {
            GameObject*                   pObject        = pManager->resolveGameObject( unit._object );
            const MeshComponent*          pMesh          = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            const AbilitySystemComponent* pAbilitySystem = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
            if ( pMesh == nullptr || pAbilitySystem == nullptr )
                continue;
            ArenaUnitView view;
            view._object   = unit._object;
            view._unitID   = unit._unitID;
            view._position = AbsolutePosition{ pManager->getWorldOrigin().toAbsolute( pMesh->getWorldPosition() ) };
            view._kind     = unit._kind;
            view._bAlive   = unit._death.has_value() == false && pAbilitySystem->getOwnedTagCounts().hasMatchingTag( CombatAttributeSet::getDeadTag() ) == false ? SW_TRUE : SW_FALSE;
            if ( pAbilitySystem->getOwnedTagCounts().hasMatchingTag( "Team.Player"_tag ) )
                view._team = ArenaUnitView::kPlayerTeam;
            else if ( pAbilitySystem->getOwnedTagCounts().hasMatchingTag( "Team.Enemy"_tag ) )
                view._team = ArenaUnitView::kEnemyTeam;
            _listUnitView.push_back( view );
            if ( unit._kind == ArenaUnitKind::Player && bFocusSet == false )
            {
                _playerFocus  = pMesh->getWorldPosition();
                _playerObject = view._object;
                bFocusSet     = true;
            }
        }
    }

    void ArenaGameModeComponent::updatePlayerRespawn( float32 deltaTime )
    {
        bool bPlayerPresent = hasPendingUnit( ArenaUnitKind::Player );
        for ( const ArenaUnit& unit : _listUnit )
        {
            bPlayerPresent = bPlayerPresent || unit._kind == ArenaUnitKind::Player;
        }
        if ( bPlayerPresent )
        {
            _playerRespawn.reset();
            return;
        }
        // 쓰러진 플레이어는 정리된 뒤 잠시 있다가 중앙에 다시 등장한다(웨이브는 이어진다).
        if ( _playerRespawn.has_value() == false )
            _playerRespawn = Countdown( _playerRespawnDelaySeconds );
        (void)_playerRespawn->update( GameSeconds{ deltaTime } );
        if ( _playerRespawn->isActive() )
            return;
        _playerRespawn.reset();
        requestUnit( ArenaUnitKind::Player, float3{ 0.0f, 0.0f, 0.0f }, 1 );
    }

    void ArenaGameModeComponent::logStatus() const
    {
        const GameObjectManager* pManager = getObjectManager();
        if ( pManager == nullptr )
            return;
        for ( const ArenaUnit& unit : _listUnit )
        {
            const GameObject*             pObject        = unit._kind == ArenaUnitKind::Player ? pManager->resolveGameObject( unit._object ) : nullptr;
            const AbilitySystemComponent* pAbilitySystem = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
            if ( pAbilitySystem == nullptr )
                continue;
            const optional<float32> healthValue = pAbilitySystem->getAttributeValue( CombatAttributes::health() );
            const optional<float32> manaValue   = pAbilitySystem->getAttributeValue( CombatAttributes::mana() );
            if ( healthValue.has_value() == false || manaValue.has_value() == false )
                continue; // 전투 세트가 없는 플레이어는 상태 줄이 없다
            [[maybe_unused]] const int32 health = static_cast<int32>( *healthValue );
            [[maybe_unused]] const int32 mana   = static_cast<int32>( *manaValue );
            SW_LOG_INFO_ID( "ArenaGameMode.WaveKillsPlayerHP", "[Arena] wave %# · kills %# · player HP %# · MP %# · units %# · projectiles %#", _wave, _killCount, health, mana,
                            static_cast<uint32>( _listUnit.size() ), static_cast<uint32>( _projectiles.getProjectiles().size() ) );
        }
    }

    bool ArenaGameModeComponent::hasPendingUnit( ArenaUnitKind kind ) const
    {
        return VectorUtil::containsBy<&SpawnRequest::_kind>( _listPendingUnit, kind );
    }
} // namespace sw
