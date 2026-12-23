#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/StealthDemoComponent.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Law/HoldingCellComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthObserverComponent.h"

namespace sw
{
    namespace
    {
        struct StealthDemoComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "FDST" };

            static HoldingCellComponent* findCell( GameObjectManager* pManager, const hashed_string& cellName )
            {
                GameObject* pCell = pManager != nullptr ? pManager->findGameObjectByName( cellName ) : nullptr;
                return pCell != nullptr ? pCell->getComponent<HoldingCellComponent>() : nullptr;
            }
        };
    } // namespace

    StealthDemoComponent::StealthDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pLawCatalog{}
        , _pLaw{}
        , _pCustody{}
        , _wallet{}
    {
    }

    StealthDemoComponent::~StealthDemoComponent() = default;

    bool StealthDemoComponent::startGame()
    {
        if ( acquireRequired( _lawDataPath, _pLawCatalog ) == false )
            return false;
        if ( _pLawCatalog->findRegion( _regionID ) == nullptr )
        {
            SW_LOG( Error, "Stealth demo: 법 데이터에 지역 '{}' 이 없습니다", _regionID.view() );
            return false;
        }
        _pLaw     = make_unique<LawState>( *_pLawCatalog );
        _pCustody = make_unique<CustodyState>( *_pLawCatalog );
        _wallet.clear();
        _wallet.setBalance( _pLawCatalog->getCurrency(), _startMoney );
        refreshRecord();
        return true;
    }

    void StealthDemoComponent::updateGame( GameSeconds frameTime )
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || _pLaw == nullptr )
            return;
        _pLaw->setSeenByLaw( _regionID, StealthObserverComponent::isAnyAlerted( *pManager ) );
        _pLaw->update( frameTime );
        refreshRecord();
    }

    uint64 StealthDemoComponent::findPlayerID() const
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pPlayer  = pManager != nullptr ? pManager->findGameObjectByName( _playerName ) : nullptr;
        return pPlayer != nullptr ? pPlayer->getHandle().value() : 0;
    }

    bool StealthDemoComponent::commitCrime( const hashed_string& crimeID )
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pPlayer  = pManager != nullptr ? pManager->findGameObjectByName( _playerName ) : nullptr;
        const SceneComponent*    pScene   = pPlayer != nullptr ? pPlayer->getPrimarySceneComponent() : nullptr;
        if ( _pLaw == nullptr || pScene == nullptr )
            return false;
        vector<LawWitness> listWitness;
        LawWitnessComponent::collect( *pManager, listWitness );
        const LawPerceptionSight sight{ AIPerceptionSettings{}, nullptr };
        const bool               bCommitted = _pLaw->commitCrime( crimeID, _regionID, pScene->getWorldPosition(), listWitness, sight, false ) != 0;
        refreshRecord();
        return bCommitted;
    }

    bool StealthDemoComponent::surrender( const hashed_string& cellName )
    {
        GameObjectManager*    pManager = findMutableManager();
        GameObject*           pPlayer  = pManager != nullptr ? pManager->findGameObjectByName( _playerName ) : nullptr;
        HoldingCellComponent* pCell    = StealthDemoComponentInternal::findCell( pManager, cellName );
        const bool            bMissing = pPlayer == nullptr || pCell == nullptr;
        if ( _pCustody == nullptr || bMissing )
            return false;
        const uint64 playerID = pPlayer->getHandle().value();
        if ( _pCustody->arrest( playerID, _regionID, *_pLaw ) == 0 )
            return false; // 현상금이 없으면 잡을 까닭이 없다
        const bool bJailed = _pCustody->imprison( playerID ) && pCell->confine( *pPlayer );
        refreshRecord();
        return bJailed;
    }

    bool StealthDemoComponent::escape( const hashed_string& cellName )
    {
        if ( _pCustody == nullptr || _pCustody->escape( findPlayerID(), *_pLaw ) == false )
            return false;
        openCell( cellName );
        refreshRecord();
        return true;
    }

    void StealthDemoComponent::serveDays( int32 days, const hashed_string& cellName )
    {
        if ( _pCustody == nullptr )
            return;
        const uint64 playerID = findPlayerID();
        if ( _pCustody->findStage( playerID ) != CustodyStage::Jailed )
            return;
        _pCustody->serveDays( playerID, days );
        if ( _pCustody->findStage( playerID ) == CustodyStage::Free )
            openCell( cellName );
        refreshRecord();
    }

    bool StealthDemoComponent::payBail( const hashed_string& cellName )
    {
        if ( _pCustody == nullptr || _pCustody->payBail( findPlayerID(), _wallet ) != CustodyBailResult::Ok )
            return false;
        openCell( cellName );
        refreshRecord();
        return true;
    }

    void StealthDemoComponent::openCell( const hashed_string& cellName )
    {
        HoldingCellComponent* pCell = StealthDemoComponentInternal::findCell( findMutableManager(), cellName );
        if ( pCell != nullptr )
            pCell->open();
    }

    void StealthDemoComponent::refreshRecord()
    {
        const uint64 playerID = findPlayerID();
        _bounty               = _pLaw->getBounty( _regionID );
        _wantedLevel          = _pLaw->getWantedLevel( _regionID );
        _remainingDays        = _pCustody->getRemainingDays( playerID );
        _money                = static_cast<int32>( _wallet.getBalance( _pLawCatalog->getCurrency() ) );
        switch ( _pCustody->findStage( playerID ) )
        {
            case CustodyStage::Free:
                _custodyName = hashed_string{ "Free" };
                break;
            case CustodyStage::Arrested:
                _custodyName = hashed_string{ "Arrested" };
                break;
            case CustodyStage::Jailed:
                _custodyName = hashed_string{ "Jailed" };
                break;
        }
    }

    void StealthDemoComponent::serializeGameState( StateIO& io )
    {
        // shortcut: 시연이라 법 · 구금 상태를 저장하지 않는다(대상이 런타임 id). 세이브에 싣게 되면 플레이어를 안정 id 로 바꾸고 함께 싣는다.
        io.header( StealthDemoComponentInternal::kStateFormat );
        io.end();
    }
} // namespace sw
