#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/StealthDemoComponent.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/HoldingCellComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawPursuitComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"

namespace sw
{
    namespace
    {
        struct StealthDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDST" };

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
        , _listWitness{}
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
        if ( _pLaw == nullptr )
            return;
        updateLawSight();
        _pLaw->update( frameTime );
        dispatchPursuit();
        advanceEscort( frameTime );
        refreshRecord();
    }

    void StealthDemoComponent::updateLawSight()
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pPlayer  = findPlayer();
        const SceneComponent*    pScene   = pPlayer != nullptr ? pPlayer->getPrimarySceneComponent() : nullptr;
        if ( pManager == nullptr || pScene == nullptr )
            return;
        if ( TargetFilter::isSelectable( *pPlayer ) == false ) // 숨었거나 쓰러진 사람은 보이지 않는다
            _listWitness.clear();
        else
            LawWitnessComponent::collect( *pManager, _listWitness );
        _pLaw->updateSeenByLaw( _regionID, pScene->getWorldPosition(), _listWitness, LawPerceptionSight{ AIPerceptionSettings{}, nullptr } );
    }

    void StealthDemoComponent::dispatchPursuit()
    {
        GameObjectManager*    pManager = findMutableManager();
        const GameObject*     pPlayer  = findPlayer();
        const SceneComponent* pScene   = pPlayer != nullptr ? pPlayer->getPrimarySceneComponent() : nullptr;
        if ( pManager == nullptr || pScene == nullptr )
            return;
        const LawPursuitDef* pPursuit    = _pLaw->findPursuit( _regionID );
        const int32          lawmanCount = pPursuit != nullptr ? pPursuit->_lawmen : 0;
        const bool           bSeen       = _pLaw->isSeenByLaw( _regionID );
        for ( LawPursuitComponent* pPost : pManager->getComponentRegistry().getAll<LawPursuitComponent>() )
        {
            pPost->update( *pManager, lawmanCount, pScene->getWorldPosition(), bSeen );
        }
        DispatchComponent* const pDispatch = pManager->getComponentRegistry().findUniqueActive<DispatchComponent>(); // 출동을 두지 않은 씬은 초소만 쓴다
        if ( pDispatch != nullptr )
            pDispatch->updatePursuit( pPursuit, pScene->getWorldPosition(), bSeen );
    }

    void StealthDemoComponent::advanceEscort( GameSeconds frameTime )
    {
        if ( _escortCell.empty() )
            return;
        GameObject*           pPlayer = findPlayer();
        HoldingCellComponent* pCell   = StealthDemoComponentInternal::findCell( findMutableManager(), _escortCell );
        const bool            bGone   = pPlayer == nullptr || pCell == nullptr;
        if ( bGone || _pCustody->findStage( pPlayer->getObjectID() ) != CustodyPhase::Arrested )
        {
            _escortCell = hashed_string{};
            return;
        }
        if ( pCell->escort( *pPlayer, frameTime.count() ) == false || pCell->jail( *_pCustody, *pPlayer ) == false )
            return; // 걷는 중이거나 감옥에 못 넣으면 압송 중으로 남는다
        _captiveCount = pCell->getCaptiveCount();
        _escortCell   = hashed_string{};
    }

    GameObject* StealthDemoComponent::findPlayer()
    {
        GameObjectManager* pManager = findMutableManager();
        return pManager != nullptr ? pManager->findGameObjectByName( _playerName ) : nullptr;
    }

    uint64 StealthDemoComponent::findPlayerID() const
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pPlayer  = pManager != nullptr ? pManager->findGameObjectByName( _playerName ) : nullptr;
        return pPlayer != nullptr ? pPlayer->getObjectID() : 0;
    }

    bool StealthDemoComponent::commitCrime( const hashed_string& crimeID, const hashed_string& regionID )
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pPlayer  = pManager != nullptr ? pManager->findGameObjectByName( _playerName ) : nullptr;
        const SceneComponent*    pScene   = pPlayer != nullptr ? pPlayer->getPrimarySceneComponent() : nullptr;
        if ( _pLaw == nullptr || pScene == nullptr )
            return false;
        LawWitnessComponent::collect( *pManager, _listWitness );
        const LawPerceptionSight sight{ AIPerceptionSettings{}, nullptr };
        const hashed_string&     crimeRegionID = regionID.empty() ? _regionID : regionID;
        const bool               bCommitted    = _pLaw->commitCrime( crimeID, crimeRegionID, pScene->getWorldPosition(), _listWitness, sight, false ) != 0;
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

    bool StealthDemoComponent::escort( const hashed_string& cellName )
    {
        const bool bArrested = _pCustody != nullptr && _pCustody->findStage( findPlayerID() ) == CustodyPhase::Arrested;
        if ( bArrested == false || StealthDemoComponentInternal::findCell( findMutableManager(), cellName ) == nullptr )
            return false;
        _escortCell = cellName;
        return true;
    }

    bool StealthDemoComponent::confine( const hashed_string& objectName, const hashed_string& cellName )
    {
        GameObjectManager*    pManager = findMutableManager();
        GameObject*           pCaptive = pManager != nullptr ? pManager->findGameObjectByName( objectName ) : nullptr;
        HoldingCellComponent* pCell    = StealthDemoComponentInternal::findCell( pManager, cellName );
        const bool            bMissing = pCaptive == nullptr || pCell == nullptr;
        if ( _pCustody == nullptr || bMissing )
            return false;
        const bool bHeld = pCell->capture( *_pCustody, *pCaptive, _regionID );
        _captiveCount    = pCell->getCaptiveCount();
        return bHeld;
    }

    bool StealthDemoComponent::escape( const hashed_string& cellName )
    {
        if ( _pCustody == nullptr || _pCustody->escape( findPlayerID(), *_pLaw ) == false )
            return false;
        leaveCell( cellName, false ); // 압수품은 두고 나온다
        refreshRecord();
        return true;
    }

    void StealthDemoComponent::serveDays( int32 days, const hashed_string& cellName )
    {
        if ( _pCustody == nullptr )
            return;
        const uint64 playerID = findPlayerID();
        if ( _pCustody->findStage( playerID ) != CustodyPhase::Jailed )
            return;
        _pCustody->serveDays( playerID, days );
        if ( _pCustody->findStage( playerID ) == CustodyPhase::Free )
            leaveCell( cellName, true );
        refreshRecord();
    }

    bool StealthDemoComponent::payBail( const hashed_string& cellName )
    {
        if ( _pCustody == nullptr || _pCustody->payBail( findPlayerID(), _wallet ) != CustodyBailResult::Ok )
            return false;
        leaveCell( cellName, true );
        refreshRecord();
        return true;
    }

    void StealthDemoComponent::leaveCell( const hashed_string& cellName, bool bReturnBelongings )
    {
        HoldingCellComponent* pCell   = StealthDemoComponentInternal::findCell( findMutableManager(), cellName );
        GameObject*           pPlayer = findPlayer();
        if ( pCell == nullptr || pPlayer == nullptr )
            return;
        if ( bReturnBelongings )
            pCell->returnBelongings( *pPlayer );
        (void)pCell->release( *pPlayer );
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
            case CustodyPhase::Free:
                _custodyName = hashed_string{ "Free" };
                break;
            case CustodyPhase::Arrested:
                _custodyName = hashed_string{ "Arrested" };
                break;
            case CustodyPhase::Jailed:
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
