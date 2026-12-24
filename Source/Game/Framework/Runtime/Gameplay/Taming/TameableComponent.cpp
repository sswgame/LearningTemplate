#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamedFollowerAIControllerComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct TameableComponentInternal
        {
            static constexpr int32  kMaxPoints = 100;         ///< 호감 · 충성도의 위 끝
            static constexpr uint32 kSeedSalt  = 0x54414D45u; ///< "TAME" — 같은 씨앗을 쓰는 다른 규칙과 수열을 가른다
        };
    } // namespace

    TameableComponent::TameableComponent( GameObject& owner )
        : Component{ owner }
        , _bTamed{ SW_FALSE }
        , _bSeeded{ SW_FALSE }
        , _bPendingHealth{ SW_FALSE }
        , _bControlRefused{ SW_FALSE }
    {
    }

    bool TameableComponent::tame( const hashed_string& tamerName )
    {
        GameObjectManager* const      pManager = findMutableManager();
        GameObject* const             pTamer   = pManager != nullptr ? pManager->findGameObjectByName( tamerName ) : nullptr;
        InventoryComponent* const     pBag     = pTamer != nullptr ? pTamer->getComponent<InventoryComponent>() : nullptr;
        const auto                    pCatalog = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        const optional<float32>       ratio    = findHealthRatio();
        const bool                    bNoRule  = pSpecies == nullptr || ratio.has_value() == false;
        const bool                    bNoBag   = pBag == nullptr || pBag->isOpen() == false;
        if ( bNoRule || bNoBag )
            return finish( TamingResult::NotTameable );
        if ( _bTamed == SW_TRUE )
            return finish( TamingResult::AlreadyTamed );

        Inventory&                   bag       = pBag->requireInventory();
        const bool                   bHasTool  = bag.getItemCount( pSpecies->_tool.key() ) > 0;
        const bool                   bHasFood  = bag.getItemCount( pSpecies->_food.key() ) > 0;
        const optional<TamingResult> rejection = pSpecies->findRejection( *ratio, bHasTool, bHasFood );
        if ( rejection.has_value() )
            return finish( *rejection );
        if ( bag.consumeItem( pSpecies->_food.key(), 1 ) == false )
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
        _tamer   = pTamer->getHandle();
        _loyalty = pSpecies->_startLoyalty;
        syncTamedState( *pManager );
        return finish( TamingResult::Tamed );
    }

    bool TameableComponent::feed( const hashed_string& tamerName )
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pTamer   = pManager != nullptr ? pManager->findGameObjectByName( tamerName ) : nullptr;
        const bool                     bOwner   = pTamer != nullptr && pTamer->getHandle() == _tamer;
        if ( _bTamed == SW_FALSE || bOwner == false )
            return finish( TamingResult::NotTamed );
        InventoryComponent* const     pBag     = findMutableManager()->resolveGameObject( _tamer )->getComponent<InventoryComponent>();
        const auto                    pCatalog = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        const bool                    bNoBag   = pBag == nullptr || pBag->isOpen() == false;
        if ( pSpecies == nullptr || bNoBag )
            return finish( TamingResult::NotTameable );
        if ( pBag->requireInventory().consumeItem( pSpecies->_food.key(), 1 ) == false )
            return finish( TamingResult::NoFood );
        _loyalty = MathUtil::min( _loyalty + pSpecies->_loyaltyPerFeed, TameableComponentInternal::kMaxPoints );
        return finish( TamingResult::Fed );
    }

    bool TameableComponent::finish( TamingResult result )
    {
        _lastResult = result;
        SW_LOG_INFO_ID( "Taming.Result", "'%#' 테이밍 결과 %# (호감 %#, 충성도 %#)", getOwner().getName().c_str(), getEnumName( result ), _affinity, _loyalty );
        return result == TamingResult::Tamed || result == TamingResult::Fed;
    }

    bool TameableComponent::cycleOrder()
    {
        if ( isObedient() == false )
            return false;
        _order = static_cast<PartyOrder>( ( static_cast<uint32>( _order ) + 1 ) % static_cast<uint32>( PartyOrder::Count ) );
        SW_LOG_INFO_ID( "Taming.OrderChanged", "'%#' 명령 %#", getOwner().getName().c_str(), getEnumName( _order ) );
        return true;
    }

    void TameableComponent::restoreTamed( const GameObjectHandle& owner, int32 affinity, int32 loyalty, float32 healthRatio, PartyOrder order )
    {
        _order              = order;
        _bTamed             = SW_TRUE;
        _tamer              = owner;
        _affinity           = affinity;
        _loyalty            = loyalty;
        _pendingHealthRatio = healthRatio;
        _bPendingHealth     = SW_TRUE;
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
        return string( getEnumName( _lastResult ) );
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
        const auto                    pCatalog = _catalogPath.acquire();
        const TamingSpeciesDef* const pSpecies = pCatalog != nullptr ? pCatalog->findSpecies( _speciesID ) : nullptr;
        if ( _bTamed == SW_FALSE || pSpecies == nullptr )
            return false;
        const optional<float32> ratio  = findHealthRatio();
        const bool              bAlive = ratio.has_value() && *ratio > 0.0f;
        return bAlive && _loyalty >= pSpecies->_fightLoyalty;
    }

    optional<float32> TameableComponent::findHealthRatio() const
    {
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
        const bool                 bControlStale = _bTamed == SW_TRUE && _bControlRefused == SW_FALSE && bControlMoved;
        if ( bControlStale == false && _bPendingHealth == SW_FALSE )
            return;
        context.deferPostTickOnComponent( *this, []( TameableComponent& self, GameObjectManager& manager )
        { self.syncTamedState( manager ); } );
    }

    void TameableComponent::syncTamedState( GameObjectManager& manager )
    {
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
        if ( _bTamed == SW_FALSE )
            return;
        syncTeam( manager );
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
            const auto                    pCatalog = _catalogPath.acquire();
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
} // namespace sw
