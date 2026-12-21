#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternDeedComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternHorseComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

namespace sw
{
    WesternGameModeComponent::WesternGameModeComponent()
        : _outlaw{}
        , _pWesternCatalog{}
        , _pItemCatalog{}
        , _listLawEvent{}
        , _listHonorEvent{}
        , _listWitness{}
        , _bAutoMountRequested{ SW_FALSE }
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
            if ( io.check( _pWesternCatalog->findRegion( _regionID.key() ) != nullptr ) == false )
                return;
            _outlaw->relinkCatalog( *_pWesternCatalog, *_pItemCatalog ); // 다시 읽힌 카탈로그면 새 판으로 읽는다
        }
        io.value( *_outlaw );
        io.end();
    }

    bool WesternGameModeComponent::startGame()
    {
        _outlaw.reset();
        if ( acquireRequired( _westernDataPath, _pWesternCatalog ) == false || acquireBoundCatalog( _pItemCatalog ) == false )
            return false;
        const PawnComponent* pPlayerPawn = findPlayerPawn();
        if ( pPlayerPawn == nullptr )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.PlayerDoesNotPoint", "[Western] Player does not point at an object with a pawn - the game cannot open" );
            return false;
        }
        if ( pPlayerPawn->findButton( _whistleButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoWhistle", "[Western] the rider pawn has no whistle button '%#' - the game cannot open", _whistleButton.c_str() );
            return false;
        }
        if ( pPlayerPawn->findButton( _useButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoUse", "[Western] the rider pawn has no use button '%#' - the game cannot open", _useButton.c_str() );
            return false;
        }
        if ( pPlayerPawn->findButton( _deadEyeButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoDeadEye", "[Western] the rider pawn has no dead eye button '%#' - the game cannot open", _deadEyeButton.c_str() );
            return false;
        }
        if ( pPlayerPawn->findButton( _careButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.RiderPawnNoCare", "[Western] 기수 폰에 돌봄 버튼 '%#' 이 없다 - 판을 열 수 없다", _careButton.c_str() );
            return false;
        }
        // 탄 동안 조종자가 말 폰에 빙의하므로 돌봄은 말 폰의 버튼으로 읽는다 — 버튼이 없는 말은 타면 돌볼 수 없다.
        const GameObjectManager* pHorseManager = findManager();
        if ( pHorseManager == nullptr )
            return false;
        for ( const WesternHorseComponent* pHorse : pHorseManager->getComponentRegistry().getAll<WesternHorseComponent>() )
        {
            const PawnComponent* pHorsePawn = pHorse->getOwner()->getComponent<PawnComponent>();
            if ( pHorsePawn == nullptr || pHorsePawn->findButton( _careButton ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "WesternGameMode.HorsePawnNoCare", "[Western] 말 '%#' 의 폰에 돌봄 버튼 '%#' 이 없다 - 판을 열 수 없다", pHorse->getOwner()->getName().c_str(), _careButton.c_str() );
                return false;
            }
        }
        if ( _pItemCatalog->findFragment<WesternFoodFragment>( _horseFood.key() ) == nullptr )
        {
            SW_LOG_ERROR_ID( "WesternGameMode.HorseFoodNotFood", "[Western] 말 먹이 '%#' 은 아이템 카탈로그에 없거나 서부극 음식 조각이 없다 - 판을 열 수 없다", _horseFood.key().c_str() );
            return false;
        }
        shared_ptr<const WeatherCatalog> pWeatherCatalog; // 판 상태가 연 때의 판을 쥔다 — 디렉터가 따라가지 않는다
        if ( acquireRequiredSnapshot( _weatherDataPath, pWeatherCatalog ) == false )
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
        InventoryComponent* const pBag = pPlayerState->getComponent<InventoryComponent>(); // 가방은 선택이다 — 프레리 씬은 붙이지 않는다
        AIPerceptionSettings      sight{};
        sight._sightRange = _witnessSightRange;
        // 전리품 카탈로그는 없다 — 프레리 동물은 전리품 테이블을 적지 않는다(적으면 손질이 오류를 낸다).
        _outlaw = WesternOutlaw::make( *_pWesternCatalog, *_pItemCatalog, nullptr, pWallet->getWallet(), pReputation->requireReputation(), pState->getClock(), pState->getFlags(), pState->getWeather(),
                                       pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr, _regionID.key(), _regionBaseTemperature, sight );
        if ( _outlaw.has_value() == false )
            return false; // 까닭은 무법자가 남겼다
        if ( pWallet->isFreshGame() && _startingMoney > 0 )
            pWallet->getWallet().add( _pWesternCatalog->getCurrency(), _startingMoney );
        return true;
    }

    void WesternGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "WesternGameMode.Opened", "[Western] the western is open - walk with WASD, E to mount or dismount, hold Shift to gallop, F to whistle, G to act" );
    }

    void WesternGameModeComponent::onEndPlay()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            (void)pManager->setTimeDilation( 1.0f ); // 1 은 범위 안이라 거절되지 않는다
        GameModeComponent::onEndPlay();
    }

    void WesternGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const WesternHorseComponent* pMount = findMountedHorse();
        requireOutlaw().update( frameTime, pMount != nullptr );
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
        const bool bDeadEye = pPlayerPawn->wasButtonTriggered( pPlayerPawn->findButton( _deadEyeButton ) );
        if ( bDeadEye )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.toggleDeadEye(); } );
        }
        const PawnComponent* pControlledPawn = findControlledPawn( pMount ); // 탄 동안은 말 폰이 의도를 받는다
        const bool           bCare           = pControlledPawn != nullptr && pControlledPawn->wasButtonTriggered( pControlledPawn->findButton( _careButton ) );
        if ( bCare )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.careForHorse(); } );
        }
        const bool bUse = pPlayerPawn->wasButtonTriggered( pPlayerPawn->findButton( _useButton ) );
        if ( bUse )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.useDeed(); } );
        }
        const bool bAutoMount = isAutoPlayOn() && _bAutoMountRequested == SW_FALSE;
        if ( bAutoMount )
        {
            _bAutoMountRequested = SW_TRUE;
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.mountNearestHorse(); } );
        }
        // 수배가 아닌 프레임(거의 전부)은 일감을 올리지 않는다. 수배 단계를 올리는 길은 앞에서 올린 행동 · 데드아이 발사뿐이라(같은 큐에서 이 일감보다 먼저 돈다) 그 프레임은 올려 막 수배된 프레임에도 시야를 판정한다.
        const bool bMayRaiseWanted = bUse || bDeadEye;
        if ( bMayRaiseWanted || requireOutlaw().getWantedLevel() > 0 )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternGameModeComponent& gameMode )
            { gameMode.updateLawSight(); } );
        }
    }

    const PawnComponent* WesternGameModeComponent::findPlayerPawn() const
    {
        return findOn<PawnComponent>( _player );
    }

    WesternHorseComponent* WesternGameModeComponent::findMountedHorse() const
    {
        const PawnComponent*  pRiderPawn = findPlayerPawn();
        VehicleSeatComponent* pSeat      = pRiderPawn != nullptr ? VehicleSeatComponent::findSeatOf( *pRiderPawn ) : nullptr;
        return pSeat != nullptr && pSeat->isDriverSeat() ? pSeat->getOwner()->getComponent<WesternHorseComponent>() : nullptr;
    }

    const PawnComponent* WesternGameModeComponent::findControlledPawn( const WesternHorseComponent* pMount ) const
    {
        const PawnComponent* pHorsePawn = pMount != nullptr ? pMount->getOwner()->getComponent<PawnComponent>() : nullptr;
        return pHorsePawn != nullptr ? pHorsePawn : findPlayerPawn();
    }

    void WesternGameModeComponent::applyOutlawToWorld()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const WesternOutlaw& outlaw    = requireOutlaw();
        const float32        timeScale = outlaw.getSurvival().getTimeScale();
        if ( pManager->setTimeDilation( timeScale ) == false )
            SW_LOG_ERROR_ID( "WesternGameMode.DeadEyeTimeScale", "[Western] 데드아이 시간 배율 %# 을 월드가 거절했다", timeScale );
        for ( WesternHorseComponent* pHorse : pManager->getComponentRegistry().getAll<WesternHorseComponent>() )
        {
            pHorse->addGameHours( outlaw.getFrameGameHours() ); // 말도 월드 시계로 산다
        }
        if ( outlaw.getFrameMountDamage() <= 0.0f )
            return; // 총상이 없는 프레임(거의 전부)은 탄 말을 찾지 않는다
        WesternHorseComponent* pMount = findMountedHorse();
        if ( pMount != nullptr )
            (void)pMount->applyDamage( outlaw.getFrameMountDamage() ); // 쓰러지면 말이 기수를 떨어뜨리는 일은 말 컴포넌트가 한다
    }

    void WesternGameModeComponent::raiseDeadEyeLevel()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        WesternSurvival& survival = requireOutlaw().getMutableSurvival();
        const int32      level    = _pWesternCatalog->findDeadEyeLevelForHuntCount( WesternDeedComponent::countUses( *pManager, WesternDeedKind::Hunt ) );
        if ( level <= survival.getDeadEyeLevel() )
            return;
        survival.setDeadEyeLevel( level );
        SW_LOG_INFO_ID( "WesternGameMode.DeadEyeLevelUp", "[Western] 데드아이 %# 단계가 열렸다", level );
    }

    void WesternGameModeComponent::whistleHorses()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        int32 calledCount = 0;
        for ( FollowOwnerAIControllerComponent* pAI : pManager->getComponentRegistry().getAll<FollowOwnerAIControllerComponent>() )
        {
            if ( pAI->getOwnerObject() != _player )
                continue;
            pAI->recall();
            ++calledCount;
        }
        SW_LOG_INFO_ID( "WesternGameMode.WhistleHorseComing", "[Western] whistle - %# horse(s) coming", calledCount );
    }

    void WesternGameModeComponent::mountNearestHorse()
    {
        PawnComponent* pPawn = findOn<PawnComponent>( _player );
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
            SW_LOG_WARNING_ID( "WesternGameMode.AutoPlayRiderCould", "[Western] auto play: the rider could not mount '%#' (result %#)", pSeat->getOwner()->getName().c_str(), static_cast<int32>( result ) );
    }

    void WesternGameModeComponent::useDeed()
    {
        GameObjectManager*    pManager = findMutableManager();
        const PawnComponent*  pPawn    = findPlayerPawn();
        const SceneComponent* pRoot    = pPawn != nullptr ? pPawn->findOwnerScene() : nullptr;
        if ( pManager == nullptr || pRoot == nullptr )
            return;
        WesternOutlaw& outlaw = requireOutlaw();
        if ( outlaw.getSurvival().isDeadEyeActive() )
        {
            const WesternDeedComponent* pMarked = WesternDeedComponent::markNearest( *pManager, pRoot->getWorldPosition(), outlaw.getMutableSurvival() );
            if ( pMarked != nullptr )
                SW_LOG_INFO_ID( "WesternGameMode.DeadEyeMarked", "[Western] dead eye marked '%#' (%# of %#)", pMarked->getOwner()->getName().c_str(), static_cast<int32>( outlaw.getSurvival().getMarks().size() ), outlaw.getSurvival().getMarkLimit() );
            return;
        }
        const WesternDeedComponent* pUsed = WesternDeedComponent::useNearest( *pManager, pRoot->getWorldPosition(), outlaw );
        if ( pUsed == nullptr || pUsed->getOwner() == nullptr )
            return;
        SW_LOG_INFO_ID( "WesternGameMode.DeedDone", "[Western] did the deed at '%#'", pUsed->getOwner()->getName().c_str() );
        frightenHorses( *pUsed );
        raiseDeadEyeLevel(); // 사냥 수가 찼으면 다음 데드아이 단계가 열린다
    }

    void WesternGameModeComponent::toggleDeadEye()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        WesternOutlaw&   outlaw   = requireOutlaw();
        WesternSurvival& survival = outlaw.getMutableSurvival();
        if ( survival.isDeadEyeActive() == false )
        {
            if ( survival.activateDeadEye() == false )
                SW_LOG_INFO_ID( "WesternGameMode.DeadEyeTooLow", "[Western] dead eye is too low to turn on" );
            return;
        }
        // shortcut: 게이지가 바닥나 저절로 꺼지면 `WesternSurvival::update` 가 표시를 지워 쏘지 않고 버린다, 바닥날 때 쏘게 하려면 `update` 앞뒤로 표시를 읽는다.
        const vector<uint64> listMark = survival.getMarks();
        survival.deactivateDeadEye();
        vector<const WesternDeedComponent*> listUsed;
        WesternDeedComponent::fireMarked( *pManager, listMark, outlaw, listUsed );
        for ( const WesternDeedComponent* pUsed : listUsed )
        {
            SW_LOG_INFO_ID( "WesternGameMode.DeadEyeFired", "[Western] dead eye fired at '%#'", pUsed->getOwner()->getName().c_str() );
            frightenHorses( *pUsed );
        }
        raiseDeadEyeLevel(); // 쏜 사냥감이 사냥 수를 채웠으면 다음 단계가 열린다
    }

    void WesternGameModeComponent::careForHorse()
    {
        WesternHorseComponent* pHorse = findMountedHorse();
        if ( pHorse == nullptr )
            pHorse = findNearestHorse();
        if ( pHorse == nullptr )
            return;
        switch ( pHorse->care( _horseFood.key() ) )
        {
            case WesternHorseCare::None:
                SW_LOG_INFO_ID( "WesternGameMode.HorseCareNothing", "[Western] 말 '%#' 에게 지금 해 줄 것이 없다", pHorse->getOwner()->getName().c_str() );
                break;
            case WesternHorseCare::Calm:
                SW_LOG_INFO_ID( "WesternGameMode.HorseCalmed", "[Western] 말 '%#' 을 달랬다", pHorse->getOwner()->getName().c_str() );
                break;
            case WesternHorseCare::Brush:
                SW_LOG_INFO_ID( "WesternGameMode.HorseBrushed", "[Western] 말 '%#' 을 솔질했다", pHorse->getOwner()->getName().c_str() );
                break;
            case WesternHorseCare::Feed:
                SW_LOG_INFO_ID( "WesternGameMode.HorseFed", "[Western] 말 '%#' 에게 먹이를 주었다", pHorse->getOwner()->getName().c_str() );
                break;
        }
    }

    WesternHorseComponent* WesternGameModeComponent::findNearestHorse()
    {
        GameObjectManager*    pManager = findMutableManager();
        const PawnComponent*  pPawn    = findPlayerPawn();
        const SceneComponent* pRoot    = pPawn != nullptr ? pPawn->findOwnerScene() : nullptr;
        if ( pManager == nullptr || pRoot == nullptr )
            return nullptr;
        // 곁의 말 고르기는 행동 자리와 같은 계산(`InteractionView`)이다. 같은 거리의 말은 `selectBest` 가 오브젝트 id 로 가르므로 모으는 순서를 따로 정하지 않는다.
        vector<WesternHorseComponent*> listHorse;
        vector<InteractionCandidate>   listCandidate;
        for ( WesternHorseComponent* pHorse : pManager->getComponentRegistry().getAll<WesternHorseComponent>() )
        {
            const SceneComponent* pHorseScene = pHorse->findOwnerScene();
            if ( pHorseScene == nullptr )
                continue;
            InteractionCandidate candidate;
            candidate._position             = pHorseScene->getWorldPosition();
            candidate._objectID             = pHorse->getOwner()->getObjectID();
            candidate._maxDistance          = _careRange;
            candidate._bRequiresLineOfSight = SW_FALSE;
            listHorse.push_back( pHorse );
            listCandidate.push_back( candidate );
        }
        InteractionView viewer;
        viewer._position           = pRoot->getWorldPosition();
        const optional<int32> pick = InteractionView::selectBest( viewer, listCandidate, nullptr );
        return pick.has_value() ? listHorse[static_cast<size_t>( *pick )] : nullptr;
    }

    void WesternGameModeComponent::frightenHorses( const WesternDeedComponent& deed )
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
        for ( const WesternLawEvent& event : _listLawEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._kind] );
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
        const PawnComponent*  pPawn         = findPlayerPawn();
        const SceneComponent* pRoot         = pPawn != nullptr ? pPawn->findOwnerScene() : nullptr;
        const bool            bPlayerPlaced = pManager != nullptr && pRoot != nullptr;
        WesternOutlaw&        outlaw        = requireOutlaw();
        if ( bPlayerPlaced == false || outlaw.getWantedLevel() <= 0 )
            return;
        if ( TargetFilter::isSelectable( *pPawn->getOwner() ) == false ) // 숨었거나 쓰러진 사람은 보이지 않는다(AI 시각 · 포탑과 같은 판정)
            _listWitness.clear();
        else
            WesternWitnessComponent::collect( *pManager, _listWitness ); // 수집이 먼저 비운다 — 멤버는 용량만 넘긴다(수배 중 프레임마다 힙 할당을 하지 않는다)
        outlaw.updateSeenByLaw( pRoot->getWorldPosition(), _listWitness );
    }
} // namespace sw
