#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"

#include "Core/Container/EnumArray.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamedFollowerAIControllerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct TameableComponentInternal
        {
            static constexpr int32   kMaxPoints            = 100;         ///< 호감 · 충성도의 위 끝(`TamedCreatureRecord` 의 복제 범위와 같다)
            static constexpr uint32  kSeedSalt             = 0x54414D45u; ///< "TAME" — 같은 씨앗을 쓰는 다른 규칙과 수열을 가른다
            static constexpr float32 kHealthRatioTolerance = 0.01f;       ///< 받은 체력 비율의 간격(`TamedCreatureRecord::_healthRatio` 의 Step)
        };
    } // namespace

    TameableComponent::TameableComponent( GameObject& owner )
        : Component{ owner }
        , _bTamed{ SW_FALSE }
        , _bSeeded{ SW_FALSE }
        , _bPendingHealth{ SW_FALSE }
        , _bDowned{ SW_FALSE }
        , _bControlRefused{ SW_FALSE }
        , _bSeatsReserved{ SW_FALSE }
    {
    }

    void TameableComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        reserveSeats();
    }

    void TameableComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        EventDispatcherSubsystem* const pDispatcher = GameInstanceSubsystem::findSubsystem<EventDispatcherSubsystem>();
        if ( pDispatcher != nullptr )
            _damageSubscription = pDispatcher->subscribe<DamageAppliedEvent, &TameableComponent::onDamageApplied>( GameEventUtil::getChannel(), this );
    }

    void TameableComponent::onUnregister( GameObjectManager& manager )
    {
        _damageSubscription = Subscription{};
        // 길든 조종자는 이 생물을 위해 세운 것이라 함께 간다(`PawnComponent::onUnregister` 가 자동 빙의 조종자에 하는 일). 시스템이 없으면 씬을 비우는 중이다.
        if ( ControlSystem::find( manager ) != nullptr )
            releaseControl( manager );
        Component::onUnregister( manager );
    }

    void TameableComponent::onDamageApplied( const DamageAppliedEvent& event )
    {
        const bool bOwnKill = event._bKilled == SW_TRUE && event._instigator == getOwner().getHandle();
        const bool bDecides = _bTamed == SW_TRUE && hasAuthority();
        if ( bOwnKill == false || bDecides == false )
            return;
        const auto                    pCatalog = _catalogPath.load();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        if ( pSpecies != nullptr )
            queueExperience( pSpecies->_experiencePerKill );
    }

    void TameableComponent::queueExperience( int64 amount )
    {
        if ( amount <= 0 )
            return;
        if ( _pendingExperience == 0 )
            _pendingLevel = getGrowthLevel(); // 경험치를 더하기 전까지 기록의 레벨이다(`makeRecord`)
        _pendingExperience += amount;
    }

    void TameableComponent::reserveSeats()
    {
        // 접속한 클라이언트는 서버가 정한 탑승을 따라 태운다. 복제된 주인이 늦게 와도 거절하지 않게 막지 않는다.
        if ( hasAuthority() == false )
            return;
        const GameObjectHandle rider = _bTamed == SW_TRUE ? _tamer : GameObjectHandle{};
        getOwner().forEachComponentOfType<VehicleSeatComponent>( [&rider]( VehicleSeatComponent* pSeat )
        { pSeat->setReservedRider( rider ); } );
        _reservedRider  = rider;
        _bSeatsReserved = SW_TRUE;
    }

    bool TameableComponent::isRidden() const
    {
        bool bRidden = false;
        getOwner().forEachComponentOfType<VehicleSeatComponent>( [&bRidden]( const VehicleSeatComponent* pSeat )
        { bRidden = bRidden || pSeat->isFree() == false; } );
        return bRidden;
    }

    bool TameableComponent::tame( GameObject& tamer )
    {
        if ( hasAuthority() == false )
            return finish( TamingResult::NotAuthorized );
        GameObjectManager* const      pManager = findMutableManager();
        IItemCollector* const         pBag     = IItemCollector::findForTarget( tamer );
        const auto                    pCatalog = _catalogPath.load();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        const optional<float32>       ratio    = findHealthRatio();
        const bool                    bNoRule  = pSpecies == nullptr || ratio.has_value() == false;
        if ( bNoRule || pBag == nullptr )
            return finish( TamingResult::NotTameable );
        if ( _bTamed == SW_TRUE )
            return finish( TamingResult::AlreadyTamed );

        const bool                   bHasTool  = pBag->countItem( pSpecies->_tool.key() ) > 0;
        const bool                   bHasFood  = pBag->countItem( pSpecies->_food.key() ) > 0;
        const optional<TamingResult> rejection = pSpecies->findRejection( *ratio, computeDistance( tamer ), bHasTool, bHasFood );
        if ( rejection.has_value() )
            return finish( *rejection );
        if ( pBag->consumeItem( pSpecies->_food.key(), 1 ) == false )
            return finish( TamingResult::NoFood );

        if ( _bSeeded == SW_FALSE )
        {
            _random.setSeed( DeterministicRandom32::deriveSeed( WorldSeed::makeForWorld( *this, _seed ).getValue(), TameableComponentInternal::kSeedSalt ) );
            _bSeeded = SW_TRUE;
        }
        if ( _random.nextChance( pSpecies->computeChance( _affinity ) ) == false )
        {
            _affinity = MathUtil::min( _affinity + pSpecies->_affinityPerAttempt, TameableComponentInternal::kMaxPoints );
            return finish( TamingResult::RollFailed );
        }
        _bTamed  = SW_TRUE;
        _tamer   = tamer.getHandle();
        _loyalty = pSpecies->_startLoyalty;
        syncTamedState( *pManager );
        return finish( TamingResult::Tamed );
    }

    bool TameableComponent::feed( GameObject& tamer )
    {
        if ( hasAuthority() == false )
            return finish( TamingResult::NotAuthorized );
        if ( _bTamed == SW_FALSE || tamer.getHandle() != _tamer )
            return finish( TamingResult::NotTamed );
        IItemCollector* const         pBag     = IItemCollector::findForTarget( tamer );
        const auto                    pCatalog = _catalogPath.load();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        if ( pSpecies == nullptr || pBag == nullptr )
            return finish( TamingResult::NotTameable );
        if ( computeDistance( tamer ) > pSpecies->_reach )
            return finish( TamingResult::TooFar );
        if ( pBag->consumeItem( pSpecies->_food.key(), 1 ) == false )
            return finish( TamingResult::NoFood );
        _loyalty = MathUtil::min( _loyalty + pSpecies->_loyaltyPerFeed, TameableComponentInternal::kMaxPoints );
        queueExperience( pSpecies->_experiencePerFeed );
        return finish( TamingResult::Fed );
    }

    bool TameableComponent::cycleOrder( const GameObject& tamer )
    {
        if ( hasAuthority() == false )
            return finish( TamingResult::NotAuthorized );
        if ( tamer.getHandle() != _tamer || isObedient() == false )
            return false;
        _order = EnumRange<PartyOrder>::getNextWrapped( _order );
        SW_LOG_INFO_ID( "Taming.OrderChanged", "'%#' 명령 %#", getOwner().getName().c_str(), EnumNameCache::getEnumName( _order ) );
        return true;
    }

    bool TameableComponent::tameByName( const hashed_string& tamerName )
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pTamer   = pManager != nullptr ? pManager->findGameObjectByName( tamerName ) : nullptr;
        return pTamer != nullptr ? tame( *pTamer ) : finish( TamingResult::NotTameable );
    }

    void TameableComponent::restoreTamed( const GameObjectHandle& owner, const TamedCreatureRecord& record )
    {
        _order              = record._order;
        _bTamed             = SW_TRUE;
        _tamer              = owner;
        _affinity           = record._affinity;
        _loyalty            = record._loyalty;
        _pendingExperience  = record._experience;
        _pendingHealthRatio = record._healthRatio;
        _pendingLevel       = record._level;
        _bPendingHealth     = SW_TRUE;
        _evolution          = record._evolution;
    }

    void TameableComponent::applyReplicated( const GameObjectHandle& tamer, const TamedCreatureRecord& record, bool bTamed )
    {
        SW_ASSERT( hasAuthority() == false );
        _order    = record._order;
        _bTamed   = bTamed ? SW_TRUE : SW_FALSE;
        _tamer    = tamer;
        _affinity = record._affinity;
        _loyalty  = record._loyalty;
        queueExperience( record._experience - makeRecord( record._healthRatio )._experience );
        const optional<float32> shown = findHealthRatio();
        if ( shown.has_value() && MathUtil::abs( *shown - record._healthRatio ) <= TameableComponentInternal::kHealthRatioTolerance )
            return;
        _pendingHealthRatio = record._healthRatio;
        _bPendingHealth     = SW_TRUE;
    }

    TamedCreatureRecord TameableComponent::makeRecord( float32 healthRatio ) const
    {
        const CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        TamedCreatureRecord                   record;
        record._speciesID   = _speciesID;
        record._healthRatio = healthRatio;
        record._experience  = _pendingExperience + ( pGrowth != nullptr ? pGrowth->getState()._level.getTotalXP() : 0 );
        record._affinity    = _affinity;
        record._loyalty     = _loyalty;
        record._order       = _order;
        record._level       = _pendingExperience > 0 ? _pendingLevel : getGrowthLevel(); // 경험치를 더하기 전의 성장 레벨은 프리팹 값이다
        record._evolution   = _evolution;
        return record;
    }

    GameObject* TameableComponent::spawnFromRecord( GameObjectManager& manager, const TamingSpeciesDef& species, const TamedCreatureRecord& record, const GameObjectHandle& owner,
                                                    const float3& position, const utf8* pName )
    {
        GameObject* const        pCreature = PrefabCache::spawnInScene( manager, species._creaturePrefab.path(), SpawnLifetime::Persistent, pName );
        TameableComponent* const pTameable = pCreature != nullptr ? pCreature->getComponent<TameableComponent>() : nullptr;
        if ( pTameable == nullptr || pTameable->_speciesID != record._speciesID )
        {
            SW_LOG_ERROR_ID( "Taming.SpawnFailed", "종 '%#' 의 프리팹이 그 종의 길들일 수 있는 생물을 세우지 못했다", record._speciesID.c_str() );
            if ( pCreature != nullptr )
                manager.destroyGameObject( pCreature );
            return nullptr;
        }
        SceneComponent* const pRoot = pCreature->getPrimarySceneComponent();
        if ( pRoot != nullptr )
            pRoot->setLocalPosition( position );
        pTameable->restoreTamed( owner, record );
        return pCreature;
    }

    void TameableComponent::destroyAfterTransfer( GameObjectManager& manager, DestroyUndo undo )
    {
        releaseControl( manager );
        manager.destroyGameObjectAfterTransfer( &getOwner(), std::move( undo ) );
    }

    void TameableComponent::releaseControl( GameObjectManager& manager )
    {
        GameObject* const pController = manager.resolveGameObject( _controller );
        if ( pController != nullptr )
            manager.destroyGameObject( pController );
        _controller     = GameObjectHandle{};
        _appliedControl = TComponentHandle<ControllerComponent>{};
    }

    string TameableComponent::describeLastResult() const
    {
        return string( EnumNameCache::getEnumName( _lastResult ) );
    }

    int32 TameableComponent::getDrivenValue() const
    {
        const GameObjectManager* const   pManager = findManager();
        const PawnComponent* const       pPawn    = getOwner().getComponent<PawnComponent>();
        const ControllerComponent* const pCurrent = pManager != nullptr && pPawn != nullptr && pPawn->isPossessed() ? pManager->resolveComponent( pPawn->getController() ) : nullptr;
        return pCurrent != nullptr && pCurrent->getOwner().getHandle() == _controller ? 1 : 0;
    }

    bool TameableComponent::isObedient() const
    {
        const auto                    pCatalog = _catalogPath.load();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        if ( _bTamed == SW_FALSE || pSpecies == nullptr )
            return false;
        const optional<float32> ratio  = findHealthRatio();
        const bool              bAlive = ratio.has_value() && *ratio > 0.0f;
        return bAlive && _loyalty >= pSpecies->_fightLoyalty;
    }

    bool TameableComponent::isWithinReach( const GameObject& tamer ) const
    {
        const auto                    pCatalog = _catalogPath.load();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        return pSpecies != nullptr && computeDistance( tamer ) <= pSpecies->_reach;
    }

    optional<float32> TameableComponent::findHealthRatio() const
    {
        // 다시 세운 직후(어트리뷰트를 열기 전)는 기록의 비율이 지금 값이다 - 읽으면 없거나 가득 찬 프리팹 값이라 보관이 거절되거나 상처가 나았다.
        if ( _bPendingHealth == SW_TRUE )
            return _pendingHealthRatio;
        const AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        if ( pAbility == nullptr )
            return nullopt;
        const HealthReading reading = pAbility->getHealthReading();
        if ( reading._bHasHealth == SW_FALSE || reading._maxHealth <= 0.0f )
            return nullopt;
        return MathUtil::max( reading._health, 0.0f ) / reading._maxHealth;
    }

    void TameableComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 조종자는 파생 몸이라 세이브에 없다. 저장한 사실(`_bTamed`)과 지금 폰이 어긋나면 다시 맞춘다.
        const PawnComponent* const pPawn         = getOwner().getComponent<PawnComponent>();
        const bool                 bControlMoved = pPawn != nullptr && ( _appliedControl.isValid() == false || pPawn->getController() != _appliedControl );
        const bool                 bWantsControl = _bTamed == SW_TRUE && _bControlRefused == SW_FALSE;
        const bool                 bControlDue   = bWantsControl && bControlMoved;
        const bool                 bControlStale = bControlDue && hasAuthority(); // 복제된 사본은 받은 자리로 움직인다. 조종자를 세우지 않는다
        // 쓰러짐이 바뀐 틱만 큐에 건다. 벌은 상태를 정하는 월드만 매긴다.
        const optional<float32> ratio        = _bTamed == SW_TRUE ? findHealthRatio() : nullopt;
        const bool              bFlipped     = ratio.has_value() && ( *ratio <= 0.0f ) != ( _bDowned == SW_TRUE );
        const bool              bDownChanged = bFlipped && hasAuthority();
        const bool              bPending     = _bPendingHealth == SW_TRUE || _pendingExperience > 0;
        const bool              bGrown       = _bTamed == SW_TRUE && ( getGrowthLevel() != _checkedLevel || _loyalty != _checkedLoyalty );
        const bool              bRestore     = bPending || bDownChanged;
        const bool              bFreeToGrow  = bGrown && isRidden() == false;
        const bool              bEvolve      = bFreeToGrow && hasAuthority();
        const GameObjectHandle  seatRider    = _bTamed == SW_TRUE ? _tamer : GameObjectHandle{};
        const bool              bSeatMoved   = _bSeatsReserved == SW_FALSE || _reservedRider != seatRider;
        const bool              bSeatStale   = bSeatMoved && hasAuthority();
        const bool              bRuleDue     = bEvolve || bSeatStale;
        const bool              bIdle        = bRestore == false && bRuleDue == false;
        if ( bControlStale == false && bIdle )
            return;
        context.deferPostTickOnComponent( *this, []( TameableComponent& self, GameObjectManager& manager )
        { self.syncTamedState( manager ); } );
    }

    void TameableComponent::syncTamedState( GameObjectManager& manager )
    {
        if ( _pendingExperience > 0 )
        {
            CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
            if ( pGrowth != nullptr )
                (void)pGrowth->addExperience( _pendingExperience ); // 오른 레벨 수는 아래 진화 판정이 레벨로 본다
            else
                SW_LOG_ERROR_ID( "Taming.GrowthMissing", "'%#': 경험치를 받을 CharacterGrowthComponent 가 없다", getOwner().getName().c_str() );
            _pendingExperience = 0;
        }
        if ( _bPendingHealth == SW_TRUE )
        {
            AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
            if ( pAbility != nullptr )
            {
                const HealthReading reading = pAbility->getHealthReading();
                if ( reading._bHasHealth == SW_TRUE && reading._maxHealth > 0.0f )
                    _bPendingHealth = pAbility->setAttributeBaseValue( pAbility->getHealthAttribute(), reading._maxHealth * _pendingHealthRatio ) ? SW_FALSE : SW_TRUE;
            }
        }
        reserveSeats();
        if ( _bTamed == SW_FALSE )
            return;
        syncTeam( manager );
        if ( hasAuthority() == false )
            return;
        applyDownPenalty();
        if ( evolveIfReady( manager ) == false )
            syncController( manager );
    }

    void TameableComponent::syncTeam( const GameObjectManager& manager ) const
    {
        const GameObject* const                pTamer    = manager.resolveGameObject( _tamer );
        const AIStimulusSourceComponent* const pTamerOwn = pTamer != nullptr ? pTamer->getComponent<AIStimulusSourceComponent>() : nullptr;
        AIStimulusSourceComponent* const       pStimulus = getOwner().getComponent<AIStimulusSourceComponent>();
        if ( pTamerOwn != nullptr && pStimulus != nullptr )
            pStimulus->setTeam( pTamerOwn->getTeam() );
    }

    void TameableComponent::syncController( GameObjectManager& manager )
    {
        PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || _bControlRefused == SW_TRUE )
            return;
        ControllerComponent* const pCurrent = pPawn->isPossessed() ? manager.resolveComponent( pPawn->getController() ) : nullptr;
        if ( pCurrent != nullptr && pCurrent->getOwner().getComponent<AIControllerComponent>() == nullptr )
        {
            // 사람이 조종하는 동안(탑승)은 가져오지 않는다. 적어 두어 내릴 때까지 다시 맞추지 않는다.
            _appliedControl = pPawn->getController();
            return;
        }

        GameObject*                         pObject = manager.resolveGameObject( _controller );
        TamedFollowerAIControllerComponent* pTamed  = pObject != nullptr ? pObject->getComponent<TamedFollowerAIControllerComponent>() : nullptr;
        if ( pTamed == nullptr )
        {
            const auto                    pCatalog = _catalogPath.load();
            const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
            if ( pSpecies != nullptr )
                pObject = PrefabCache::spawnInScene( manager, pSpecies->_controllerPrefab.path(), SpawnLifetime::Derived, "TamedController" );
            pTamed = pObject != nullptr ? pObject->getComponent<TamedFollowerAIControllerComponent>() : nullptr;
            if ( pTamed == nullptr )
            {
                SW_LOG_ERROR_ID( "Taming.ControllerMissing", "'%#': 종 '%#' 의 조종자 프리팹이 길든 조종자를 세우지 못했다", getOwner().getName().c_str(), _speciesID.c_str() );
                if ( pObject != nullptr )
                    manager.destroyGameObject( pObject );
                _bControlRefused = SW_TRUE;
                return;
            }
            _controller = pObject->getHandle();
        }
        pTamed->setOwnerObject( _tamer );
        if ( pCurrent != pTamed )
        {
            GameObject* const pPrevious = pCurrent != nullptr && pCurrent->isSpawnedForPawn() ? &pCurrent->getOwner() : nullptr;
            pTamed->possess( *pPawn );
            if ( pPrevious != nullptr )
                manager.destroyGameObject( pPrevious );
        }
        _appliedControl = pPawn->getController();
    }

    bool TameableComponent::evolveIfReady( GameObjectManager& manager )
    {
        if ( getOwner().isDestroyed() )
            return false; // 이미 진화 · 보관돼 되감기가 꺼 두었다
        if ( isRidden() )
            return false; // 내린 뒤의 틱이 다시 본다
        _checkedLevel   = getGrowthLevel();
        _checkedLoyalty = _loyalty;
        if ( _evolution.isDeclined( _checkedLevel ) )
            return false;
        const auto                    pCatalog   = _catalogPath.load();
        const TamingSpeciesDef* const pSpecies   = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        const EvolutionDef* const     pEvolution = pSpecies != nullptr ? pSpecies->findEvolution( _checkedLevel, _checkedLoyalty ) : nullptr;
        const optional<float32>       ratio      = findHealthRatio();
        const bool                    bAlive     = ratio.has_value() && *ratio > 0.0f;
        const SceneComponent* const   pRoot      = findOwnerScene();
        const bool                    bReady     = pEvolution != nullptr && bAlive;
        if ( bReady == false || pRoot == nullptr )
            return false;
        TamedCreatureRecord record = makeRecord( *ratio );
        if ( record._evolution.commit( *pEvolution, _speciesID, nullptr, false ) == false )
            return false;
        record._speciesID                      = pEvolution->_targetID;
        const TamingSpeciesDef* const pTarget  = pCatalog->findSpecies( record._speciesID ); // 로드가 대상 종을 보장한다
        const GameObject* const       pEvolved = spawnFromRecord( manager, *pTarget, record, _tamer, pRoot->getWorldPosition(), "Evolved" );
        if ( pEvolved == nullptr )
            return false;
        SW_LOG_INFO_ID( "Taming.Evolved", "'%#' 가 종 '%#' 로 진화했다", getOwner().getName().c_str(), record._speciesID.c_str() );
        destroyAfterTransfer( manager, GameObjectManager::makeReplacementUndo( pEvolved->getHandle() ) );
        return true;
    }

    int32 TameableComponent::getGrowthLevel() const
    {
        const CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        return pGrowth != nullptr ? pGrowth->getLevel() : 0;
    }

    void TameableComponent::applyDownPenalty()
    {
        const optional<float32> ratio  = findHealthRatio();
        const bool              bDown  = ratio.has_value() && *ratio <= 0.0f;
        const bool              bNewly = bDown && _bDowned == SW_FALSE;
        _bDowned                       = bDown ? SW_TRUE : SW_FALSE;
        if ( bNewly == false )
            return;
        const auto                    pCatalog = _catalogPath.load();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        if ( pSpecies != nullptr )
            _loyalty = MathUtil::max( _loyalty - pSpecies->_loyaltyLossOnDown, 0 );
    }

    bool TameableComponent::hasAuthority() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr && GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager );
    }

    float32 TameableComponent::computeDistance( const GameObject& tamer ) const
    {
        const SceneComponent* const pTamerRoot = tamer.getPrimarySceneComponent();
        const SceneComponent* const pRoot      = findOwnerScene();
        if ( pTamerRoot == nullptr || pRoot == nullptr )
            return MathUtil::kMaxFloat;
        return float3::getHorizontalDistance( pTamerRoot->getWorldPosition(), pRoot->getWorldPosition() );
    }

    bool TameableComponent::finish( TamingResult result )
    {
        _lastResult = result;
        SW_LOG_INFO_ID( "Taming.Result", "'%#' 테이밍 결과 %# (호감 %#, 충성도 %#)", getOwner().getName().c_str(), EnumNameCache::getEnumName( result ), _affinity, _loyalty );
        return result == TamingResult::Tamed || result == TamingResult::Fed;
    }
} // namespace sw
