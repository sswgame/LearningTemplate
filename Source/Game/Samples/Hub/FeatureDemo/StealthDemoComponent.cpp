#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/StealthDemoComponent.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/HoldingCellComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthObserverComponent.h"

namespace sw
{
    namespace
    {
        struct StealthDemoComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "FDST", 1 };

            static HoldingCellComponent* findCell( GameObjectManager* pManager, const hashed_string& cellName )
            {
                GameObject* pCell = pManager != nullptr ? pManager->findGameObjectByName( cellName ) : nullptr;
                return pCell != nullptr ? pCell->getComponent<HoldingCellComponent>() : nullptr;
            }

            static Inventory* findBag( GameObjectManager* pManager, const hashed_string& objectName )
            {
                GameObject*         pObject = pManager != nullptr ? pManager->findGameObjectByName( objectName ) : nullptr;
                InventoryComponent* pBag    = pObject != nullptr ? pObject->getComponent<InventoryComponent>() : nullptr;
                return pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr;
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
            SW_LOG_ERROR_ID( "StealthDemo.UnknownRegion", "Stealth demo: 법 데이터에 지역 '%#' 이 없습니다", _regionID.c_str() );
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

    bool StealthDemoComponent::surrender()
    {
        const uint64 playerID = findPlayerID();
        if ( _pCustody == nullptr || playerID == 0 )
            return false;
        const bool bArrested = _pCustody->arrest( playerID, _regionID, *_pLaw ) != 0; // 현상금이 없으면 잡을 까닭이 없다
        refreshRecord();
        return bArrested;
    }

    bool StealthDemoComponent::imprison( const hashed_string& cellName )
    {
        GameObjectManager*    pManager = findMutableManager();
        GameObject*           pPlayer  = pManager != nullptr ? pManager->findGameObjectByName( _playerName ) : nullptr;
        HoldingCellComponent* pCell    = StealthDemoComponentInternal::findCell( pManager, cellName );
        Inventory*            pBag     = StealthDemoComponentInternal::findBag( pManager, _playerName );
        Inventory*            pLocker  = StealthDemoComponentInternal::findBag( pManager, cellName );
        const bool            bMissing = pPlayer == nullptr || pCell == nullptr;
        const bool            bNoBag   = pBag == nullptr || pLocker == nullptr;
        const bool            bBlocked = _pCustody == nullptr || bNoBag;
        if ( bMissing || bBlocked )
            return false;
        const uint64 playerID  = pPlayer->getHandle().value();
        const bool   bArrested = _pCustody->findStage( playerID ) == CustodyStage::Arrested;
        const bool   bJailed   = bArrested && pCell->confine( *pPlayer ) && _pCustody->imprison( playerID ); // 감옥에 못 넣으면 압송 중으로 남는다
        if ( bJailed )
            CustodyState::transferBelongings( *pBag, *pLocker );
        _captiveCount = pCell->getCaptiveCount();
        refreshRecord();
        return bJailed;
    }

    bool StealthDemoComponent::confine( const hashed_string& objectName, const hashed_string& cellName )
    {
        GameObjectManager*    pManager = findMutableManager();
        GameObject*           pCaptive = pManager != nullptr ? pManager->findGameObjectByName( objectName ) : nullptr;
        HoldingCellComponent* pCell    = StealthDemoComponentInternal::findCell( pManager, cellName );
        const bool            bMissing = pCaptive == nullptr || pCell == nullptr;
        if ( _pCustody == nullptr || bMissing )
            return false;
        const uint64 captiveID = pCaptive->getHandle().value();
        if ( _pCustody->capture( captiveID, _regionID ) == false ) // 잡는 즉시 형기 없는 수감이다
            return false;
        const bool bHeld = pCell->confine( *pCaptive );
        if ( bHeld == false )
            _pCustody->release( captiveID );
        _captiveCount = pCell->getCaptiveCount();
        return bHeld;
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
            releaseFrom( cellName );
        refreshRecord();
    }

    bool StealthDemoComponent::payBail( const hashed_string& cellName )
    {
        if ( _pCustody == nullptr || _pCustody->payBail( findPlayerID(), _wallet ) != CustodyBailResult::Ok )
            return false;
        releaseFrom( cellName );
        refreshRecord();
        return true;
    }

    void StealthDemoComponent::releaseFrom( const hashed_string& cellName )
    {
        GameObjectManager* pManager = findMutableManager();
        Inventory*         pBag     = StealthDemoComponentInternal::findBag( pManager, _playerName );
        Inventory*         pLocker  = StealthDemoComponentInternal::findBag( pManager, cellName );
        const bool         bBoth    = pBag != nullptr && pLocker != nullptr;
        if ( bBoth )
            CustodyState::transferBelongings( *pLocker, *pBag );
        openCell( cellName );
    }

    void StealthDemoComponent::openCell( const hashed_string& cellName )
    {
        HoldingCellComponent* pCell = StealthDemoComponentInternal::findCell( findMutableManager(), cellName );
        if ( pCell == nullptr )
            return;
        pCell->open();
        _captiveCount = pCell->getCaptiveCount();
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
        io.header( StealthDemoComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 법 · 구금 객체는 판을 열 때 카탈로그로 만든다. 죄수 · 목격자 id 는 두 형식이 읽으며 지금 오브젝트 id 로 옮긴다.
        if ( _pLaw == nullptr || _pCustody == nullptr )
        {
            SW_LOG_ERROR_ID( "StealthDemo.StateNeedsRun", "Stealth demo: 판을 열기 전에 상태를 읽거나 쓸 수 없습니다" );
            io.fail();
            return;
        }
        io.value( *_pLaw );
        io.value( *_pCustody );
        io.value( _wallet );
        io.end();
    }
} // namespace sw
