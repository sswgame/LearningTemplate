#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Estate/Component/EstateGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        constexpr int32 kHoursPerDay = 24;
    } // namespace

    EstateGameModeComponent::EstateGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pCatalog{}
    {
    }

    EstateGameModeComponent::~EstateGameModeComponent() = default;

    bool EstateGameModeComponent::startGame()
    {
        return loadRequired( _estateDataPath, _pCatalog );
    }

    void EstateGameModeComponent::updateGame( GameSeconds /*frameTime*/ )
    {
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr )
            return;
        const int32 hour = pState->getClock().getDay() * kHoursPerDay + pState->getClock().getWholeHour();
        if ( _lastHour >= 0 && hour > _lastHour )
            _state.advanceHours( *_pCatalog, hour - _lastHour );
        _lastHour = hour;
    }

    void EstateGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kStateFormat ); // 진행은 상태 칸이 싣는다
        if ( io.isOk() == false )
            return;
        io.end();
    }

    int32 EstateGameModeComponent::getUsedContribution() const
    {
        return _pCatalog != nullptr ? _state.computeUsedContribution( *_pCatalog ) : 0;
    }

    int32 EstateGameModeComponent::findConnected( const hashed_string& node ) const
    {
        return _pCatalog != nullptr && _state.isConnected( *_pCatalog, node ) ? 1 : 0;
    }

    int32 EstateGameModeComponent::findTownStock( const hashed_string& town ) const
    {
        int32 count = 0;
        for ( const EstateStock& stock : _state._listStock )
        {
            if ( stock._town == town )
                count += stock._count;
        }
        return count;
    }

    int32 EstateGameModeComponent::findStock( const hashed_string& item ) const
    {
        int32 count = 0;
        for ( const EstateStock& stock : _state._listStock )
        {
            if ( stock._item == item )
                count += stock._count;
        }
        return count;
    }

    optional<int32> EstateGameModeComponent::findWorkerStamina( const hashed_string& worker ) const
    {
        const EstateHiredWorker* const pHired = VectorUtil::findBy<&EstateHiredWorker::_worker>( _state._listHire, worker );
        if ( pHired == nullptr )
            return nullopt;
        return pHired->_stamina;
    }

    bool EstateGameModeComponent::connectNode( const hashed_string& node )
    {
        return _pCatalog != nullptr && finish( "connect", _state.connect( *_pCatalog, node ) );
    }

    bool EstateGameModeComponent::disconnectNode( const hashed_string& node )
    {
        return _pCatalog != nullptr && finish( "disconnect", _state.disconnect( *_pCatalog, node ) );
    }

    bool EstateGameModeComponent::hireWorker( const hashed_string& worker, const hashed_string& node )
    {
        Wallet* const pWallet = findWallet();
        return _pCatalog != nullptr && pWallet != nullptr && finish( "hire", _state.hire( *_pCatalog, worker, node, *pWallet ) );
    }

    bool EstateGameModeComponent::dismissWorker( const hashed_string& worker )
    {
        return finish( "dismiss", _state.dismiss( worker ) );
    }

    bool EstateGameModeComponent::feedWorker( const hashed_string& worker, const hashed_string& food )
    {
        Inventory* const pBag = findBag();
        return _pCatalog != nullptr && pBag != nullptr && finish( "feed", _state.feed( *_pCatalog, worker, food, *pBag ) );
    }

    bool EstateGameModeComponent::shipGoods( const hashed_string& from, const hashed_string& to, const hashed_string& item, int32 count )
    {
        return _pCatalog != nullptr && finish( "ship", _state.ship( *_pCatalog, from, to, item, count ) );
    }

    bool EstateGameModeComponent::withdrawGoods( const hashed_string& town, const hashed_string& item, int32 count )
    {
        Inventory* const pBag = findBag();
        return pBag != nullptr && finish( "withdraw", _state.withdraw( town, item, count, *pBag ) );
    }

    bool EstateGameModeComponent::depositGoods( const hashed_string& town, const hashed_string& item, int32 count )
    {
        Inventory* const pBag = findBag();
        return _pCatalog != nullptr && pBag != nullptr && finish( "deposit", _state.deposit( *_pCatalog, town, item, count, *pBag ) );
    }

    bool EstateGameModeComponent::sellGoods( const hashed_string& town, const hashed_string& item, int32 count )
    {
        Wallet* const pWallet = findWallet();
        return _pCatalog != nullptr && pWallet != nullptr && finish( "sell", _state.sell( *_pCatalog, town, item, count, *pWallet, findLifeSkill() ) );
    }

    bool EstateGameModeComponent::runJob( const hashed_string& job )
    {
        Inventory* const          pBag   = findBag();
        LifeSkillComponent* const pSkill = findLifeSkill();
        const bool                bReady = _pCatalog != nullptr && pBag != nullptr && pSkill != nullptr;
        return bReady && finish( "job", _state.runJob( *_pCatalog, job, *pBag, *pSkill ) );
    }

    bool EstateGameModeComponent::startTalk( const hashed_string& person )
    {
        LifeSkillComponent* const pSkill = findLifeSkill();
        return _pCatalog != nullptr && pSkill != nullptr && finish( "talk", _state.startTalk( *_pCatalog, person, *pSkill ) );
    }

    bool EstateGameModeComponent::pickTopic( const hashed_string& topic )
    {
        return _pCatalog != nullptr && finish( "topic", _state.pickTopic( *_pCatalog, topic ) );
    }

    Inventory* EstateGameModeComponent::findBag()
    {
        InventoryComponent* const pBag = findOnPlayerState<InventoryComponent>();
        return pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr;
    }

    Wallet* EstateGameModeComponent::findWallet()
    {
        WalletComponent* const pWallet = findOnPlayerState<WalletComponent>();
        return pWallet != nullptr ? &pWallet->getWallet() : nullptr;
    }

    LifeSkillComponent* EstateGameModeComponent::findLifeSkill()
    {
        LifeSkillComponent* const pSkill = findOnPlayerState<LifeSkillComponent>();
        return pSkill != nullptr && pSkill->isOpen() ? pSkill : nullptr;
    }

    bool EstateGameModeComponent::finish( const utf8* pCommand, EstateResult result )
    {
        _lastResult = result;
        SW_LOG_INFO_ID( "Estate.Command", "[Estate] %#: %#", pCommand, EnumNameCache::getEnumName( result ) );
        return result == EstateResult::Ok;
    }
} // namespace sw
