#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternCarcassComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternHorseComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternInteractionComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternProtagonistComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/DamageMarkComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/GrabberComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/GoodsDisplayComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawResponderComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

namespace sw
{
    WesternGameModeComponent::WesternGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _outlaw{}
        , _store{}
        , _encounter{}
        , _pEncounterTable{}
        , _pWesternCatalog{}
        , _pItemCatalog{}
        , _pShopCatalog{}
        , _listLawEvent{}
        , _listHonorEvent{}
        , _listWitness{}
        , _listRequestedVerb{}
        , _bAutoMountRequested{ SW_FALSE }
        , _bGoodsDirty{ SW_FALSE }
        , _bPossessDirty{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    WesternGameModeComponent::~WesternGameModeComponent() = default;

    void WesternGameModeComponent::serializeGameState( StateIO& io )
    {
        // 플레이어의 삶만 싣는다 — 지갑 · 평판 · 시계 · 날씨는 판 상태가, 말 상태는 말 컴포넌트가, 자리는 씬 오브젝트가 싣는다.
        if ( _outlaw.has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.StateNeedsOutlaw", "[Western] state read or written before the game is open - refused" );
            io.fail();
            return;
        }
        io.header( kStateFormat );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            if ( io.validate( _pWesternCatalog->getLawCatalog().findRegion( _regionID.key() ) != nullptr ) == false )
                return;
            const WesternStoreDef* const pStoreRules = _pWesternCatalog->findStore();
            if ( io.validate( _store.has_value() == false || pStoreRules != nullptr ) == false )
                return;
            _outlaw->relinkCatalog( *_pWesternCatalog, *_pItemCatalog ); // 다시 읽힌 카탈로그면 새 판으로 읽는다
            if ( _store.has_value() )
                _store->relink( *pStoreRules, *_pShopCatalog, *_pItemCatalog );
            _bGoodsDirty   = SW_TRUE;
            _bPossessDirty = _switchButton.empty() ? SW_FALSE : SW_TRUE; // 주인공이 하나인 맵의 빙의는 건드리지 않는다
        }
        io.value( *_outlaw );
        if ( _store.has_value() )
            io.value( *_store );
        if ( _encounter.has_value() )
            io.value( *_encounter ); // 표는 `startGame` 이 묶었다 — 감독은 그 표로 읽는다
        io.end();
    }

    bool WesternGameModeComponent::startGame()
    {
        _outlaw.reset();
        _store.reset();
        _encounter.reset();
        _bAutoMountRequested = SW_FALSE;
        _bPossessDirty       = SW_FALSE; // 앞 판에서 읽은 상태가 남긴 다시 빙의 요청
        if ( loadRequired( _westernDataPath, _pWesternCatalog ) == false || followBoundCatalog( _pItemCatalog ) == false )
            return false;
        if ( validateCarcassBodies() == false )
            return false; // 까닭은 검사가 남겼다
        const PawnComponent* pPlayerPawn = findPlayerPawn();
        if ( pPlayerPawn == nullptr )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.PlayerDoesNotPoint", "[Western] Player does not point at an object with a pawn - the game cannot open" );
            return false;
        }
        if ( validateRiderPawn( *pPlayerPawn ) == false )
            return false; // 까닭은 검사가 남겼다
        const WesternProtagonistComponent* const pStarting = pPlayerPawn->getOwner().getComponent<WesternProtagonistComponent>();
        if ( _switchButton.empty() == false )
        {
            if ( pStarting == nullptr )
            {
                SW_LOG_ERROR_ID( "WesternGameMode.PlayerNotProtagonist", "[Western] 전환 버튼이 있는 맵의 Player 에 WesternProtagonistComponent 가 없다 - 판을 열 수 없다" );
                return false;
            }
            const GameObjectManager* pProtagonistManager = findManager();
            if ( pProtagonistManager == nullptr )
                return false;
            for ( const WesternProtagonistComponent* pProtagonist : pProtagonistManager->getComponentRegistry().getAll<WesternProtagonistComponent>() )
            {
                const PawnComponent* pPawn = pProtagonist->getOwner().getComponent<PawnComponent>();
                if ( pPawn == nullptr || validateRiderPawn( *pPawn ) == false )
                {
                    SW_LOG_ERROR_ID( "WesternGameMode.ProtagonistNotRider", "[Western] 주인공 '%#' 이 기수 폰이 아니다 - 판을 열 수 없다", pProtagonist->getID().c_str() );
                    return false;
                }
            }
        }
        // 탄 동안 조종자가 말 폰에 빙의하므로 돌봄은 말 폰의 버튼으로 읽는다 — 버튼이 없는 말은 타면 돌볼 수 없다.
        const GameObjectManager* pHorseManager = findManager();
        if ( pHorseManager == nullptr )
            return false;
        for ( const WesternHorseComponent* pHorse : pHorseManager->getComponentRegistry().getAll<WesternHorseComponent>() )
        {
            const PawnComponent* pHorsePawn = pHorse->getOwner().getComponent<PawnComponent>();
            if ( pHorsePawn == nullptr || pHorsePawn->findButton( _careButton ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "WesternGameMode.HorsePawnNoCare", "[Western] 말 '%#' 의 폰에 돌봄 버튼 '%#' 이 없다 - 판을 열 수 없다", pHorse->getOwner().getName().c_str(), _careButton.c_str() );
                return false;
            }
        }
        if ( _pItemCatalog->findFragment<WesternFoodFragment>( _horseFood.key() ) == nullptr )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.HorseFoodNotFood", "[Western] 말 먹이 '%#' 은 아이템 카탈로그에 없거나 서부극 음식 조각이 없다 - 판을 열 수 없다", _horseFood.key().c_str() );
            return false;
        }
        shared_ptr<const WeatherCatalog> pWeatherCatalog; // 판 상태가 연 때의 판을 쥔다 — 디렉터가 따라가지 않는다
        if ( loadRequiredSnapshot( _weatherDataPath, pWeatherCatalog ) == false )
            return false;
        GameStateDesc settings{};
        settings._clock._dayLength = _dayLength;
        settings._pWeatherCatalog  = std::move( pWeatherCatalog );
        GameStateComponent* pState = GameStateComponent::openOnOwner( *this, settings );
        if ( pState == nullptr )
            return false; // 까닭은 판 상태가 남겼다
        const GameObject* const pPlayerState = requirePlayerState();
        if ( pPlayerState == nullptr )
            return false; // 까닭은 베이스가 남겼다
        ReputationComponent* const pReputation = PlayerComponentUtil::openOn<ReputationComponent>( *pPlayerState, _pWesternCatalog->getHonorReputation() );
        WalletComponent* const     pWallet     = PlayerComponentUtil::requireOn<WalletComponent>( *pPlayerState );
        if ( pReputation == nullptr || pWallet == nullptr )
            return false;                                                                  // 까닭은 찾기 · 열기가 남겼다
        InventoryComponent* const pBag = pPlayerState->getComponent<InventoryComponent>(); // 가방은 선택이다 — 가게가 있는 맵은 붙여야 한다
        AIPerceptionSettings      sight{};
        sight._sightRange = _witnessSightRange;
        // 전리품 카탈로그는 없다 — 프레리 동물은 전리품 테이블을 적지 않는다(적으면 손질이 오류를 낸다).
        _outlaw = WesternOutlaw::make( *_pWesternCatalog, *_pItemCatalog, nullptr, pWallet->getWallet(), pReputation->requireReputation(), pState->getClock(), pState->getFlags(), pState->getWeather(),
                                       pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr, _regionID.key(), _regionBaseTemperature, sight );
        if ( _outlaw.has_value() == false )
            return false; // 까닭은 무법자가 남겼다
        if ( pStarting != nullptr )
            _outlaw->setStartingProtagonist( pStarting->getID() );
        if ( pWallet->isFreshGame() && _startingMoney > 0 )
            pWallet->getWallet().add( _pWesternCatalog->getCurrency(), _startingMoney );
        // 새 판만 수배된 채 연다 — 이어 하는 판의 현상금은 읽는 상태가 정한다.
        const bool bStartsWanted = pWallet->isFreshGame() && _startingCrime.key().empty() == false;
        if ( bStartsWanted && _outlaw->reportKnownCrime( _startingCrime.key() ) == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.StartingCrimeUnknown", "[Western] 판을 열 때의 범죄 '%#' 은 카탈로그에 없거나 지역 '%#' 에서 죄가 아니다 - 판을 열 수 없다", _startingCrime.key().c_str(), _regionID.key().c_str() );
            return false;
        }
        if ( _encounterTable.empty() == false && openEncounter() == false )
            return false; // 까닭은 열기가 남겼다
        return _shopDataPath.empty() || openStore( *pWallet, pBag );
    }

    bool WesternGameModeComponent::validateCarcassBodies() const
    {
        if ( _pWesternCatalog->findHaul() == nullptr )
            return true; // 잡은 사체가 바로 가진 것이 되는 카탈로그는 몸이 필요 없다
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return false;
        for ( const WesternInteractionComponent* pDeed : pManager->getComponentRegistry().getAll<WesternInteractionComponent>() )
        {
            if ( pDeed->getType() != WesternInteractionType::Hunt || pDeed->findCarcassBody( *pManager ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "WesternGameMode.HuntNoCarcassBody", "[Western] 사체를 들어 옮기는 카탈로그(<Haul>)인데 사냥 자리 '%#' 에 사체 몸(_carcassBody 의 WesternCarcassComponent)이 없다 - 판을 열 수 없다", pDeed->getOwner().getName().c_str() );
            return false;
        }
        return true;
    }

    bool WesternGameModeComponent::openEncounter()
    {
        if ( loadRequired( _encounterTable, _pEncounterTable ) == false )
            return false;
        const GameObject* const pSite = findGameObject( _encounterSite );
        if ( pSite == nullptr || pSite->getPrimarySceneComponent() == nullptr )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.EncounterNoSite", "[Western] 매복 구성 표가 있는 맵의 Encounter Site 가 자리 있는 오브젝트를 가리키지 않는다 - 판을 열 수 없다" );
            return false;
        }
        _encounter = WesternEncounter::make( *_pWesternCatalog, *_pEncounterTable, _encounterSeed );
        return _encounter.has_value(); // 까닭은 매복이 남겼다
    }

    bool WesternGameModeComponent::isRiderAtEncounter() const
    {
        const SceneComponent* const pRoot      = findPlayerScene();
        const GameObject* const     pSite      = findGameObject( _encounterSite );
        const SceneComponent* const pSiteScene = pSite != nullptr ? pSite->getPrimarySceneComponent() : nullptr;
        return pRoot != nullptr && pSiteScene != nullptr && float3::getDistance( pSiteScene->getWorldPosition(), pRoot->getWorldPosition() ) <= _encounterRange;
    }

    void WesternGameModeComponent::updateEncounter()
    {
        if ( _encounter.has_value() == false )
            return;
        const bool bNear = isRiderAtEncounter();
        if ( bNear == false && _encounter->isTriggered() == false )
            return; // 기수가 다가오기 전에는 매복의 시간이 흐르지 않는다
        const float32 damage = _encounter->update( GameSeconds{ _frameSeconds } );
        if ( bNear && damage > 0.0f )
        {
            // shortcut: 탄 채로도 기수가 맞는다(법의 총알은 탄 말이 맞는다), 말이 맞게 하려면 `WesternOutlaw::update` 의 총상 길로 넘긴다.
            WesternSurvival& survival = requireOutlaw().getMutableSurvival();
            survival.setCore( WesternCore::Health, survival.getCore( WesternCore::Health ) - damage );
        }
        const int32 standingCount = _encounter->getAliveCount();
        for ( size_t bodyIndex = 0; bodyIndex < _listRaiderBody.size(); ++bodyIndex )
        {
            GameObject* const pBody     = findGameObject( _listRaiderBody[bodyIndex] );
            const bool        bStanding = static_cast<int32>( bodyIndex ) < standingCount;
            if ( pBody != nullptr && pBody->isActiveInHierarchy() != bStanding )
                pBody->setActive( bStanding );
        }
    }

    bool WesternGameModeComponent::fightEncounter()
    {
        if ( _encounter.has_value() == false || isRiderAtEncounter() == false )
            return false;
        const optional<int32> reward = _encounter->defeatOne();
        if ( reward.has_value() == false )
            return false;
        WalletComponent* const pWallet = findOnPlayerState<WalletComponent>();
        if ( pWallet != nullptr && *reward > 0 )
            pWallet->getWallet().add( _pWesternCatalog->getCurrency(), *reward );
        SW_LOG_INFO_ID( "WesternGameMode.RaiderDown", "[Western] 습격자 하나를 쓰러뜨렸다 - %# 을 얻었고 %# 명이 남았다", *reward, _encounter->getAliveCount() );
        return true;
    }

    bool WesternGameModeComponent::stowHeldCarcass()
    {
        GrabberComponent* const        pGrabber  = findOn<GrabberComponent>( findPlayerHandle() );
        GameObject* const              pHeld     = pGrabber != nullptr ? findGameObject( pGrabber->getHeld() ) : nullptr;
        WesternCarcassComponent* const pBody     = pHeld != nullptr ? pHeld->getComponent<WesternCarcassComponent>() : nullptr;
        const bool                     bCarrying = pBody != nullptr && pBody->hasCarcass();
        if ( bCarrying == false || findNearestHorse() == nullptr )
            return false;
        if ( requireOutlaw().loadCarcass( pBody->getCarcass() ) == false )
        {
            SW_LOG_INFO_ID( "WesternGameMode.CarcassNotLoaded", "[Western] 말에 사체를 더 실을 수 없다" );
            return true;
        }
        (void)pGrabber->dropHeld();
        pBody->clear();
        SW_LOG_INFO_ID( "WesternGameMode.CarcassLoaded", "[Western] 사체를 말에 실었다 - 실은 사체 %#", requireOutlaw().getCarcassCount() );
        return true;
    }

    bool WesternGameModeComponent::openStore( WalletComponent& wallet, InventoryComponent* pBag )
    {
        if ( loadRequired( _shopDataPath, _pShopCatalog ) == false )
            return false;
        if ( pBag == nullptr || pBag->isOpen() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.StoreNeedsBag", "[Western] 가게가 있는 맵은 플레이어 상태에 열린 가방이 있어야 한다 - 판을 열 수 없다" );
            return false;
        }
        const WesternStoreDef* const pStoreRules = _pWesternCatalog->findStore();
        if ( pStoreRules == nullptr )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.StoreRulesMissing", "[Western] 가게가 있는 맵의 WesternCatalog 에 <Store bagItem styleCategories> 가 없다 - 판을 열 수 없다" );
            return false;
        }
        _store.emplace( *pStoreRules, *_pShopCatalog, *_pItemCatalog, _shopID, wallet.getWallet(), pBag->requireInventory() );
        if ( _store->isOpenable() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.StoreNotOpened", "[Western] 가게 '%#' 를 열지 못했다 - 판을 열 수 없다", _shopID.c_str() );
            _store.reset();
            return false;
        }
        _bGoodsDirty = SW_TRUE;
        return true;
    }

    void WesternGameModeComponent::updateStore()
    {
        GameObjectManager*    pManager = findMutableManager();
        const SceneComponent* pRoot    = findPlayerScene();
        const bool            bPlaced  = pManager != nullptr && pRoot != nullptr;
        if ( _store.has_value() == false || bPlaced == false )
            return;
        const int32 dayCount = requireOutlaw().getFrameDayCount();
        for ( int32 dayIndex = 0; dayIndex < dayCount; ++dayIndex )
        {
            _store->advanceDay();
        }
        if ( dayCount > 0 )
            _bGoodsDirty = SW_TRUE;
        leaveStoreUnpaid( *pManager, pRoot->getWorldPosition() );
        if ( _bGoodsDirty == SW_TRUE )
            refreshGoods( *pManager );
    }

    void WesternGameModeComponent::leaveStoreUnpaid( GameObjectManager& manager, const float3& position )
    {
        if ( _store->getBasketItems().isEmpty() )
            return;
        const WesternInteractionComponent* pCounter = WesternInteractionComponent::findFirst( manager, WesternInteractionType::Checkout );
        const SceneComponent*              pScene   = pCounter != nullptr ? pCounter->findOwnerScene() : nullptr;
        if ( pScene == nullptr || float3::getDistance( pScene->getWorldPosition(), position ) <= _storeLeaveRange )
            return;
        _bGoodsDirty = SW_TRUE;
        if ( _store->takeUnpaid() == false )
            return;
        WesternInteraction deed;
        deed._type     = WesternInteractionType::Crime;
        deed._id       = _unpaidCrime.key();
        deed._position = position;
        LawWitnessComponent::collect( manager, _listWitness );
        const bool bWitnessed = requireOutlaw().performInteraction( deed, _listWitness );
        recordSighting( manager );
        SW_LOG_INFO_ID( "WesternGameMode.Shoplifted", "[Western] 값을 치르지 않고 가게를 나갔다 - 목격 %#", bWitnessed ? "있음" : "없음" );
    }

    void WesternGameModeComponent::refreshGoods( GameObjectManager& manager )
    {
        _bGoodsDirty = SW_FALSE;
        ItemStackList shelf;
        ItemStackList worn;
        _store->computeShelf( shelf );
        _store->computeWorn( worn );
        const GameObject* pPlayer = findGameObject( findPlayerHandle() );
        for ( GoodsDisplayComponent* pDisplay : manager.getComponentRegistry().getAll<GoodsDisplayComponent>() )
        {
            const GameObject&                  owner = pDisplay->getOwner();
            const WesternInteractionComponent* pDeed = owner.getComponent<WesternInteractionComponent>();
            if ( &owner == pPlayer )
                pDisplay->setItems( worn );
            else if ( owner.getComponent<WesternHorseComponent>() != nullptr )
                pDisplay->setItems( _store->getLoadedItems() );
            else if ( pDeed != nullptr && pDeed->getType() == WesternInteractionType::PickGoods )
                pDisplay->setItems( shelf );
            else if ( pDeed != nullptr && pDeed->getType() == WesternInteractionType::Checkout )
                pDisplay->setItems( _store->getBasketItems() );
        }
    }

    void WesternGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "WesternGameMode.Opened", "[Western] the western is open - walk with WASD, E to mount or dismount, hold Shift to gallop, F to whistle, G to act" );
    }

    void WesternGameModeComponent::onEndPlay()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            (void)pManager->getTimeClocks().setScale( SceneTimeClocks::kWorldClock, 1.0f ); // 1 은 범위 안이라 거절되지 않는다
        GameModeComponent::onEndPlay();
    }

    void WesternGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const WesternHorseComponent* pMount = findMountedHorse();
        requireOutlaw().update( frameTime, pMount != nullptr );
        _frameSeconds = frameTime.count();
        reportEvents();
        const PawnComponent* pPlayerPawn = findPlayerPawn();
        GameObjectManager*   pManager    = findMutableManager();
        if ( pPlayerPawn == nullptr || pManager == nullptr )
            return;
        // 다른 오브젝트(말 AI · 좌석)를 바꾸는 일은 틱 뒤에 한다.
        pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
        { gameMode.applyOutlawToWorld(); } );
        const bool bWhistle = pPlayerPawn->wasButtonTriggered( pPlayerPawn->findButton( _whistleButton ) );
        if ( bWhistle )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.whistleHorses(); } );
        }
        const bool bSlowAim = pPlayerPawn->wasButtonTriggered( pPlayerPawn->findButton( _deadEyeButton ) );
        if ( bSlowAim )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.toggleSlowAim(); } );
        }
        const PawnComponent* pControlledPawn = findControlledPawn( pMount ); // 탄 동안은 말 폰이 의도를 받는다
        const bool           bCare           = pControlledPawn != nullptr && pControlledPawn->wasButtonTriggered( pControlledPawn->findButton( _careButton ) );
        if ( bCare )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.careForHorse(); } );
        }
        const bool bBreed = pControlledPawn != nullptr && pControlledPawn->wasButtonTriggered( pControlledPawn->findButton( _breedButton ) );
        if ( bBreed )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.breedHorse(); } );
        }
        if ( _bPossessDirty == SW_TRUE )
        {
            _bPossessDirty = SW_FALSE;
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.possessPlayerPawn(); } );
        }
        const bool bSwitch = _switchButton.empty() == false && pPlayerPawn->wasButtonTriggered( pPlayerPawn->findButton( _switchButton ) );
        if ( bSwitch )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.switchProtagonist(); } );
        }
        const bool bUse = pPlayerPawn->wasButtonTriggered( pPlayerPawn->findButton( _useButton ) );
        if ( bUse )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.useInteraction(); } );
        }
        for ( size_t index = 0; index < static_cast<size_t>( SocialVerb::Count ); ++index )
        {
            const SocialVerb verb = static_cast<SocialVerb>( index );
            if ( pPlayerPawn->wasButtonTriggered( pPlayerPawn->findButton( _arrSocialButton[verb] ) ) )
                _listRequestedVerb.push_back( verb );
        }
        if ( _listRequestedVerb.empty() == false )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.talkToNearest(); } );
        }
        const bool bAutoMount = isAutoPlayOn() && _bAutoMountRequested == SW_FALSE;
        if ( bAutoMount )
        {
            _bAutoMountRequested = SW_TRUE;
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.mountNearestHorse(); } );
        }
        // 수배가 아닌 프레임(거의 전부)은 일감을 올리지 않는다. 수배 단계를 올리는 길은 앞에서 올린 행동 · 데드아이 발사뿐이라(같은 큐에서 이 일감보다 먼저 돈다) 그 프레임은 올려 막 수배된 프레임에도 시야를 판정한다.
        const bool bMayRaiseWanted = bUse || bSlowAim;
        if ( bMayRaiseWanted || requireOutlaw().getWantedLevel() > 0 )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.updateLawSight(); } );
        }
    }

    GameObjectHandle WesternGameModeComponent::findPlayerHandle() const
    {
        const GameObjectManager* pManager = findManager();
        const bool               bSingle  = _outlaw.has_value() == false || _outlaw->getProtagonist().empty();
        if ( bSingle || pManager == nullptr )
            return _player;
        const WesternProtagonistComponent* pProtagonist = WesternProtagonistComponent::find( *pManager, _outlaw->getProtagonist() );
        return pProtagonist != nullptr ? pProtagonist->getOwner().getHandle() : GameObjectHandle{};
    }

    const PawnComponent* WesternGameModeComponent::findPlayerPawn() const
    {
        return findOn<PawnComponent>( findPlayerHandle() );
    }

    bool WesternGameModeComponent::validateRiderPawn( const PawnComponent& pawn ) const
    {
        if ( pawn.findButton( _whistleButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoWhistle", "[Western] the rider pawn has no whistle button '%#' - the game cannot open", _whistleButton.c_str() );
            return false;
        }
        if ( pawn.findButton( _useButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoUse", "[Western] the rider pawn has no use button '%#' - the game cannot open", _useButton.c_str() );
            return false;
        }
        if ( pawn.findButton( _deadEyeButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoSlowAim", "[Western] the rider pawn has no dead eye button '%#' - the game cannot open", _deadEyeButton.c_str() );
            return false;
        }
        if ( pawn.findButton( _careButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoCare", "[Western] 기수 폰에 돌봄 버튼 '%#' 이 없다 - 판을 열 수 없다", _careButton.c_str() );
            return false;
        }
        for ( const hashed_string& button : _arrSocialButton )
        {
            if ( pawn.findButton( button ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoSocial", "[Western] 기수 폰에 말 걸기 버튼 '%#' 이 없다 - 판을 열 수 없다", button.c_str() );
                return false;
            }
        }
        if ( _switchButton.empty() == false && pawn.findButton( _switchButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoSwitch", "[Western] 기수 폰에 전환 버튼 '%#' 이 없다 - 판을 열 수 없다", _switchButton.c_str() );
            return false;
        }
        return true;
    }

    void WesternGameModeComponent::switchProtagonist()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager ) == false )
            return;
        WesternOutlaw&                           outlaw       = requireOutlaw();
        const WesternProtagonistComponent* const pNext        = WesternProtagonistComponent::findNext( *pManager, outlaw.getProtagonist() );
        const bool                               bUnavailable = pNext == nullptr || findMountedHorse() != nullptr;
        // 치르지 않은 장바구니를 든 채 바꾸면 '기수' 가 가게에서 멀어져 그 자리에서 절도가 판정된다
        const bool bUnpaid  = _store.has_value() && _store->getBasketItems().isEmpty() == false;
        const bool bRefused = bUnavailable || bUnpaid;
        if ( bRefused || outlaw.switchProtagonist( pNext->getID() ) == false )
        {
            SW_LOG_INFO_ID( "WesternGameMode.SwitchRefused", "[Western] 지금은 주인공을 바꿀 수 없다" );
            return;
        }
        possessPlayerPawn();
        _bGoodsDirty = SW_TRUE; // 새 주인공에게 `GoodsDisplayComponent` 가 있으면 걸친 옷을 그쪽에 보인다
        SW_LOG_INFO_ID( "WesternGameMode.Switched", "[Western] 주인공을 '%#' 로 바꿨다", pNext->getID().c_str() );
    }

    void WesternGameModeComponent::possessPlayerPawn()
    {
        GameObjectManager* pManager = findMutableManager();
        PawnComponent*     pPawn    = findOn<PawnComponent>( findPlayerHandle() );
        if ( pManager == nullptr || pPawn == nullptr )
            return;
        if ( VehicleSeatComponent::findSeatOf( *pPawn ) != nullptr )
            return; // 탄 채로 불러왔으면 조종자는 말 폰에 있어야 한다
        PlayerControllerComponent* const pController = ControlSystem::getOrCreatePlayerController( *pManager, 0 );
        if ( pController != nullptr )
            pController->possess( *pPawn );
    }

    const SceneComponent* WesternGameModeComponent::findPlayerScene() const
    {
        const PawnComponent* pPawn = findPlayerPawn();
        return pPawn != nullptr ? pPawn->findOwnerScene() : nullptr;
    }

    WesternHorseComponent* WesternGameModeComponent::findMountedHorse() const
    {
        const PawnComponent*  pRiderPawn = findPlayerPawn();
        VehicleSeatComponent* pSeat      = pRiderPawn != nullptr ? VehicleSeatComponent::findSeatOf( *pRiderPawn ) : nullptr;
        return pSeat != nullptr && pSeat->isDriverSeat() ? pSeat->getOwner().getComponent<WesternHorseComponent>() : nullptr;
    }

    const PawnComponent* WesternGameModeComponent::findControlledPawn( const WesternHorseComponent* pMount ) const
    {
        const PawnComponent* pHorsePawn = pMount != nullptr ? pMount->getOwner().getComponent<PawnComponent>() : nullptr;
        return pHorsePawn != nullptr ? pHorsePawn : findPlayerPawn();
    }

    void WesternGameModeComponent::applyOutlawToWorld()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const WesternOutlaw& outlaw    = requireOutlaw();
        const float32        timeScale = outlaw.getSurvival().getTimeScale();
        if ( pManager->getTimeClocks().setScale( SceneTimeClocks::kWorldClock, timeScale ) == false )
            SW_LOG_ERROR_ID( "WesternGameMode.SlowAimTimeScale", "[Western] 데드아이 시간 배율 %# 을 월드가 거절했다", timeScale );
        for ( WesternHorseComponent* pHorse : pManager->getComponentRegistry().getAll<WesternHorseComponent>() )
        {
            pHorse->addGameHours( outlaw.getFrameGameHours() ); // 말도 월드 시계로 산다
        }
        for ( DamageMarkComponent* pTrace : pManager->getComponentRegistry().getAll<DamageMarkComponent>() )
        {
            pTrace->advanceHours( outlaw.getFrameGameHours() );
        }
        for ( WesternCarcassComponent* pBody : pManager->getComponentRegistry().getAll<WesternCarcassComponent>() )
        {
            pBody->addGameHours( outlaw.getFrameGameHours() ); // 땅에 누운 사체도 실은 사체와 같은 시계로 썩는다
        }
        updateStore();
        moveLawmen();
        updateEncounter();
        if ( outlaw.getFrameMountDamage() <= 0.0f )
            return; // 총상이 없는 프레임(거의 전부)은 탄 말을 찾지 않는다
        WesternHorseComponent* pMount = findMountedHorse();
        if ( pMount != nullptr )
            (void)pMount->applyDamage( outlaw.getFrameMountDamage() ); // 쓰러지면 말이 기수를 떨어뜨리는 일은 말 컴포넌트가 한다
    }

    void WesternGameModeComponent::moveLawmen()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const bool             bAlerted = requireOutlaw().getWantedLevel() > 0 && _bPositionKnown == SW_TRUE;
        const optional<float3> incident = bAlerted ? optional<float3>{ pManager->getWorldOrigin().toLocal( _lastKnownPosition ) } : optional<float3>{};
        for ( LawResponderComponent* pResponder : pManager->getComponentRegistry().getAll<LawResponderComponent>() )
        {
            pResponder->advance( incident, _frameSeconds );
        }
    }

    void WesternGameModeComponent::recordSighting( const GameObjectManager& manager )
    {
        const optional<float3> sighting = requireOutlaw().takeSighting();
        if ( sighting.has_value() == false )
            return;
        _lastKnownPosition = manager.getWorldOrigin().toAbsolute( *sighting );
        _bPositionKnown    = SW_TRUE;
    }

    void WesternGameModeComponent::raiseSlowAimLevel()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        WesternSurvival& survival = requireOutlaw().getMutableSurvival();
        const int32      level    = _pWesternCatalog->findSlowAimLevelForHuntCount( WesternInteractionComponent::countUses( *pManager, WesternInteractionType::Hunt ) );
        if ( level <= survival.getSlowAimLevel() )
            return;
        survival.setSlowAimLevel( level );
        SW_LOG_INFO_ID( "WesternGameMode.SlowAimLevelUp", "[Western] 데드아이 %# 단계가 열렸다", level );
    }

    void WesternGameModeComponent::whistleHorses()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const int32 calledCount = FollowOwnerAIControllerComponent::recallFollowers( *pManager, findPlayerHandle() );
        SW_LOG_INFO_ID( "WesternGameMode.WhistleHorseComing", "[Western] whistle - %# horse(s) coming", calledCount );
    }

    void WesternGameModeComponent::mountNearestHorse()
    {
        PawnComponent*           pPawn    = findOn<PawnComponent>( findPlayerHandle() );
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager ) == false )
            return; // 탑승은 서버가 정해 복제하는 상태라 접속한 클라이언트의 월드는 바꾸지 않는다
        if ( pPawn == nullptr || VehicleSeatComponent::findSeatOf( *pPawn ) != nullptr )
            return;
        VehicleSeatComponent* pSeat = VehicleSeatComponent::findNearestFreeSeat( *pPawn );
        if ( pSeat == nullptr )
        {
            SW_LOG_WARNING_ID( "WesternGameMode.AutoPlayNoHorse", "[Western] auto play: no horse within reach of the rider" );
            return;
        }
        const MountResult result = VehicleSeatComponent::mount( *pPawn, *pSeat );
        if ( result != MountResult::Mounted )
            SW_LOG_WARNING_ID( "WesternGameMode.AutoPlayRiderCould", "[Western] auto play: the rider could not mount '%#' (result %#)", pSeat->getOwner().getName().c_str(), static_cast<int32>( result ) );
    }

    void WesternGameModeComponent::useInteraction()
    {
        GameObjectManager*    pManager = findMutableManager();
        const SceneComponent* pRoot    = findPlayerScene();
        if ( pManager == nullptr || pRoot == nullptr )
            return;
        WesternOutlaw& outlaw = requireOutlaw();
        if ( outlaw.getSurvival().isSlowAimActive() )
        {
            const WesternInteractionComponent* pMarked = WesternInteractionComponent::markNearest( *pManager, pRoot->getWorldPosition(), outlaw.getMutableSurvival() );
            if ( pMarked != nullptr )
                SW_LOG_INFO_ID( "WesternGameMode.SlowAimMarked", "[Western] dead eye marked '%#' (%# of %#)", pMarked->getOwner().getName().c_str(), static_cast<int32>( outlaw.getSurvival().getMarks().size() ), outlaw.getSurvival().getMarkLimit() );
            return;
        }
        // 든 사체와 곁의 매복은 행동 자리보다 먼저다 — 말 곁에서 든 사체는 싣는 것이고, 총을 맞는 중에는 곁의 가게보다 습격자가 먼저다.
        if ( stowHeldCarcass() || fightEncounter() )
            return;
        // 짐은 걸어서 싣는다 — 탄 채로는 말의 짐 자리가 늘 가장 가까워 다른 행동을 가린다.
        const bool bCanLoad   = _store.has_value() && _store->canToggleCargo();
        const bool bSkipCargo = bCanLoad == false || findMountedHorse() != nullptr;
        if ( _store.has_value() )
            _store->setServing( isShopkeeperServing() );
        const WesternInteractionComponent* pUsed = WesternInteractionComponent::useNearest( *pManager, pRoot->getWorldPosition(), outlaw, _store.findValue(), bSkipCargo );
        if ( pUsed == nullptr )
            return;
        recordSighting( *pManager );
        _bGoodsDirty = SW_TRUE;
        SW_LOG_INFO_ID( "WesternGameMode.DeedDone", "[Western] did the deed at '%#'", pUsed->getOwner().getName().c_str() );
        frightenHorses( *pUsed );
        raiseSlowAimLevel(); // 사냥 수가 찼으면 다음 데드아이 단계가 열린다
    }

    void WesternGameModeComponent::talkToNearest()
    {
        GameObjectManager*       pManager = findMutableManager();
        const SceneComponent*    pRoot    = findPlayerScene();
        const vector<SocialVerb> listVerb = std::move( _listRequestedVerb );
        _listRequestedVerb.clear();
        if ( pManager == nullptr || pRoot == nullptr )
            return;
        NearestReachPicker<SocialResponseComponent> picker;
        for ( SocialResponseComponent* pPerson : pManager->getComponentRegistry().getAll<SocialResponseComponent>() )
        {
            const SceneComponent* pScene = pPerson->findOwnerScene();
            if ( pScene != nullptr )
                picker.add( *pPerson, pScene->getWorldPosition(), pPerson->getOwner().getObjectID(), pPerson->getReach() );
        }
        SocialResponseComponent* pNearest = picker.pick( pRoot->getWorldPosition() );
        if ( pNearest == nullptr )
            return;
        for ( const SocialVerb verb : listVerb )
        {
            pNearest->respond( verb );
            SW_LOG_INFO_ID( "WesternGameMode.Talked", "[Western] '%#' 에게 말을 걸었다 - 기분 %#", pNearest->getOwner().getName().c_str(), pNearest->getMood() );
        }
    }

    bool WesternGameModeComponent::isShopkeeperServing() const
    {
        const SocialResponseComponent* pPerson = findOn<SocialResponseComponent>( _shopkeeper );
        return pPerson == nullptr || pPerson->getMoodState() != SocialMood::Angry;
    }

    void WesternGameModeComponent::toggleSlowAim()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        WesternOutlaw&   outlaw   = requireOutlaw();
        WesternSurvival& survival = outlaw.getMutableSurvival();
        if ( survival.isSlowAimActive() == false )
        {
            if ( survival.activateSlowAim() == false )
                SW_LOG_INFO_ID( "WesternGameMode.SlowAimTooLow", "[Western] dead eye is too low to turn on" );
            return;
        }
        // shortcut: 게이지가 바닥나 저절로 꺼지면 `WesternSurvival::update` 가 표시를 지워 쏘지 않고 버린다, 바닥날 때 쏘게 하려면 `update` 앞뒤로 표시를 읽는다.
        const vector<uint64> listMark = survival.getMarks();
        survival.deactivateSlowAim();
        vector<const WesternInteractionComponent*> listUsed;
        WesternInteractionComponent::fireMarked( *pManager, listMark, outlaw, listUsed );
        recordSighting( *pManager );
        for ( const WesternInteractionComponent* pUsed : listUsed )
        {
            SW_LOG_INFO_ID( "WesternGameMode.SlowAimFired", "[Western] dead eye fired at '%#'", pUsed->getOwner().getName().c_str() );
            frightenHorses( *pUsed );
        }
        raiseSlowAimLevel(); // 쏜 사냥감이 사냥 수를 채웠으면 다음 단계가 열린다
    }

    void WesternGameModeComponent::careForHorse()
    {
        WesternHorseComponent* pHorse = findMountedHorse();
        if ( pHorse == nullptr )
            pHorse = findNearestHorse();
        if ( pHorse == nullptr )
            return;
        const hashed_string done = pHorse->care( _horseFood.key() );
        if ( done.empty() )
            SW_LOG_INFO_ID( "WesternGameMode.HorseCareNothing", "[Western] 말 '%#' 에게 지금 해 줄 것이 없다", pHorse->getOwner().getName().c_str() );
        else
            SW_LOG_INFO_ID( "WesternGameMode.HorseCared", "[Western] 말 '%#' 돌봄: %#", pHorse->getOwner().getName().c_str(), done.c_str() );
    }

    void WesternGameModeComponent::breedHorse()
    {
        WesternHorseComponent* pHorse = findMountedHorse();
        if ( pHorse == nullptr )
            pHorse = findNearestHorse();
        GameObjectManager*          pManager    = findMutableManager();
        const SceneComponent* const pHorseScene = pHorse != nullptr ? pHorse->findOwnerScene() : nullptr;
        if ( pManager == nullptr || pHorseScene == nullptr )
            return;
        NearestReachPicker<WesternHorseComponent> picker;
        for ( WesternHorseComponent* pOther : pManager->getComponentRegistry().getAll<WesternHorseComponent>() )
        {
            const SceneComponent* pOtherScene = pOther->findOwnerScene();
            if ( pOther == pHorse || pOtherScene == nullptr )
                continue;
            picker.add( *pOther, pOtherScene->getWorldPosition(), pOther->getOwner().getObjectID(), _careRange );
        }
        WesternHorseComponent* const pPartner   = picker.pick( pHorseScene->getWorldPosition() );
        const bool                   bSucceeded = pPartner != nullptr && pHorse->breedWith( *pPartner );
        SW_LOG_INFO_ID( "WesternGameMode.HorseBred", "[Western] 말 '%#' 교배: %#", pHorse->getOwner().getName().c_str(), bSucceeded ? "새끼를 얻었다" : "조건이 맞지 않는다" );
    }

    WesternHorseComponent* WesternGameModeComponent::findNearestHorse()
    {
        GameObjectManager*    pManager = findMutableManager();
        const SceneComponent* pRoot    = findPlayerScene();
        if ( pManager == nullptr || pRoot == nullptr )
            return nullptr;
        // 곁의 말 고르기는 행동 자리와 같은 계산(`NearestReachPicker`)이다.
        NearestReachPicker<WesternHorseComponent> picker;
        for ( WesternHorseComponent* pHorse : pManager->getComponentRegistry().getAll<WesternHorseComponent>() )
        {
            const SceneComponent* pHorseScene = pHorse->findOwnerScene();
            if ( pHorseScene == nullptr )
                continue;
            picker.add( *pHorse, pHorseScene->getWorldPosition(), pHorse->getOwner().getObjectID(), _careRange );
        }
        return picker.pick( pRoot->getWorldPosition() );
    }

    void WesternGameModeComponent::frightenHorses( const WesternInteractionComponent& deed )
    {
        GameObjectManager*    pManager   = findMutableManager();
        const SceneComponent* pDeedScene = deed.findOwnerScene();
        const bool            bHasFright = deed.getFright() > 0.0f;
        const bool            bPlaced    = pManager != nullptr && pDeedScene != nullptr;
        if ( bHasFright == false || bPlaced == false )
            return;
        const float3 center = pDeedScene->getWorldPosition();
        for ( WesternHorseComponent* pHorse : pManager->getComponentRegistry().getAll<WesternHorseComponent>() )
        {
            const SceneComponent* pHorseScene = pHorse->findOwnerScene();
            if ( pHorseScene != nullptr && float3::getDistance( center, pHorseScene->getWorldPosition() ) <= deed.getFrightRange() )
                (void)pHorse->frighten( deed.getFright() );
        }
    }

    void WesternGameModeComponent::reportEvents()
    {
        _listLawEvent.clear();
        requireOutlaw().pollLawEvents( _listLawEvent );
        for ( const LawEvent& event : _listLawEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._type] );
        }
        ReputationComponent* const pReputation = findOnPlayerState<ReputationComponent>();
        if ( pReputation == nullptr )
            return; // 판을 열 때 있었다 — 플레이어 상태가 사라지는 중이다
        _listHonorEvent.clear();
        pReputation->requireReputation().pollEvents( _listHonorEvent );
        for ( const ReputationEvent& event : _listHonorEvent )
        {
            getSoundQueue().queueEvent( _honorTierSound );
            SW_LOG_INFO_ID( "WesternGameMode.HonorTier", "[Western] honor is '%#' now (was '%#', %#)", event._newTier.c_str(), event._oldTier.c_str(), event._value );
        }
    }

    void WesternGameModeComponent::updateLawSight()
    {
        GameObjectManager*    pManager      = findMutableManager();
        const SceneComponent* pRoot         = findPlayerScene();
        const bool            bPlayerPlaced = pManager != nullptr && pRoot != nullptr;
        WesternOutlaw&        outlaw        = requireOutlaw();
        if ( bPlayerPlaced == false || outlaw.getWantedLevel() <= 0 )
            return;
        if ( TargetFilter::isSelectable( pRoot->getOwner() ) == false ) // 숨었거나 쓰러진 사람은 보이지 않는다(AI 시각 · 포탑과 같은 판정)
            _listWitness.clear();
        else
            LawWitnessComponent::collect( *pManager, _listWitness ); // 수집이 먼저 비운다 — 멤버는 용량만 넘긴다(수배 중 프레임마다 힙 할당을 하지 않는다)
        outlaw.updateSeenByLaw( pRoot->getWorldPosition(), _listWitness );
        recordSighting( *pManager );
    }
} // namespace sw
