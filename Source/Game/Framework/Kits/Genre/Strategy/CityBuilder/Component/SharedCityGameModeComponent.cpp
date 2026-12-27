#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/SharedCityGameModeComponent.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"

namespace sw
{
    SharedCityGameModeComponent::SharedCityGameModeComponent( GameObject& owner )
        : CityBuilderGameModeComponent{ owner }
        , _bLaidOut{ SW_FALSE }
        , _bFastForward{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SharedCityGameModeComponent::~SharedCityGameModeComponent() = default;

    void SharedCityGameModeComponent::serializeGameState( StateIO& io )
    {
        const bool          bReading     = io.isReading();
        GameStateComponent* pState       = bReading ? GameStateComponent::findOnOwner( *this ) : nullptr;
        WalletComponent*    pWallet      = bReading ? findOnPlayerState<WalletComponent>() : nullptr;
        const bool          bStatesFound = pState != nullptr && pWallet != nullptr;
        if ( bReading && bStatesFound == false )
        {
            io.fail();
            return;
        }
        io.header( kStateFormat ); // 배치를 마쳤는지는 상태 칸이다(`GameModeComponent::serializeState`)
        if ( io.isOk() == false )
            return;
        // 열린 판(`hasCity`)만 쓰고 읽는다. 열리지 않은 판은 규칙 상태도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( io.validate( hasCity() ) == false )
            return;
        io.section( CitySimulation::kStateFormat, [&]( StateIO& bodyIO )
        {
            if ( bReading == false ) // 본문 입구는 바깥과 같은 방향이다 — 위에서 찾은 상태는 읽을 때만 있다
            {
                bodyIO.value( getMutableCity() );
                return;
            }
            optional<CitySimulation> restored = makeCity( *pState, *pWallet );
            if ( bodyIO.validate( restored.has_value() ) == false )
                return; // 실패는 아카이브에 남는다
            bodyIO.value( *restored );
            if ( bodyIO.isOk() == false )
                return;
            getMutableCity() = std::move( *restored ); // 열린 도시 자리에 옮겨 받아, 알림 소비자 표를 그대로 둔다
        } );
        io.end();
        if ( io.isReading() && io.isOk() )
            markLayoutChanged();
    }

    optional<CitySimulation> SharedCityGameModeComponent::makeCity( GameStateComponent& state, WalletComponent& wallet ) const
    {
        optional<CitySimulation> city = CitySimulation::make( *findCatalog(), _landSize, _landSize, wallet.getWallet() );
        if ( city.has_value() == false )
            return nullopt;
        // 땅은 놓기 전에 빌린다 — 이미 놓인 도로 · 건물은 땅을 얻지 않는다(CitySimulation::claimLand).
        city->claimLand( state.getLand(), int2{ 0, 0 } );
        return city;
    }

    bool SharedCityGameModeComponent::startGame()
    {
        if ( acquireCatalog() == false )
            return false;
        // 이 오브젝트의 첫 디렉터가 판을 연다. 시작 돈은 새 판일 때만(복원한 판 위에 덧쌓이지 않게).
        GameStateDesc settings;
        settings._clock._dayLength = _dayLength;
        settings._clock._startHour = _startHour;
        settings._landWidth        = _landSize;
        settings._landHeight       = _landSize;
        GameStateComponent* pState = GameStateComponent::openOnOwner( *this, settings );
        if ( pState == nullptr )
            return false;
        const GameObject* const pPlayerState = requirePlayerState();
        WalletComponent* const  pWallet      = pPlayerState != nullptr ? PlayerComponentUtil::requireOn<WalletComponent>( *pPlayerState ) : nullptr;
        if ( pWallet == nullptr )
            return false; // 까닭은 찾기가 남겼다
        if ( pWallet->isFreshGame() )
            pWallet->getWallet().add( findCatalog()->getRules()._currency, getStartingMoney() );
        optional<CitySimulation> city = makeCity( *pState, *pWallet );
        if ( city.has_value() == false )
            return false; // 범위 밖 도시 설정은 도시가 오류를 남겼다
        _bFastForward = SW_FALSE;
        return beginCity( std::move( *city ) );
    }

    void SharedCityGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "City.TownOpen", "[City] the town is open - hold fast forward to speed up the clock; the city shares one land and one clock with the other game modes on this object, and the player's wallet" );
    }

    bool SharedCityGameModeComponent::submitFastForward( bool bHeld )
    {
        if ( isStarted() == false )
            return false;
        _bFastForward = bHeld ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool SharedCityGameModeComponent::submitTimeInput( GameSpeedCommand /*command*/ )
    {
        return false;
    }

    const Wallet* SharedCityGameModeComponent::findCityWallet() const
    {
        const GameObject* const      pPlayerState = findPlayerState();
        const WalletComponent* const pWallet      = pPlayerState != nullptr ? pPlayerState->getComponent<WalletComponent>() : nullptr;
        return pWallet != nullptr ? &pWallet->getWallet() : nullptr;
    }

    void SharedCityGameModeComponent::layOutTown()
    {
        _bLaidOut                    = SW_TRUE;
        const CityPlaceResult result = getMutableCity().placeBuilding( _landmarkBuilding.key(), _landmarkX, _landmarkY );
        if ( result != CityPlaceResult::Ok )
        {
            SW_LOG_ERROR_ID( "City.LandmarkRefused", "[City] landmark '%#' at (%#, %#) was refused (%#) - check the scene layout and the city catalog", _landmarkBuilding.c_str(), _landmarkX, _landmarkY,
                             static_cast<int32>( result ) );
        }
        const int32 roadCount = getMutableCity().placeRoadLine( int2{ _roadFromX, _roadFromY }, int2{ _roadToX, _roadToY } );
        if ( roadCount == 0 )
            SW_LOG_ERROR_ID( "City.RoadLaidNoTile", "[City] the road (%#, %#) -> (%#, %#) laid no tile - check the scene layout", _roadFromX, _roadFromY, _roadToX, _roadToY );
        markLayoutChanged();
    }

    void SharedCityGameModeComponent::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        const Wallet* const pCityWallet = findCityWallet();
        if ( pCityWallet != nullptr )
            MinigameResultValue::addMoney( outListValue, pCityWallet->getBalance( getCity().getCurrency() ) - getStartingMoney() );
    }

    void SharedCityGameModeComponent::updateGame( GameSeconds frameTime )
    {
        GameStateComponent* pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr )
            return;
        // 첫 틱에 놓는다 — 땅을 나누는 다른 디렉터는 시작할 때 땅을 칠했으므로 땅 리비전으로 다시 칠해야 보인다(RTSSimulation::claimLand).
        if ( _bLaidOut == SW_FALSE )
            layOutTown();
        const bool bFastForward = isAutoPlayOn() || _bFastForward == SW_TRUE;
        if ( getMutableSpeed().setTimeScale( bFastForward ? _fastTimeScale : 1.0f ) == false || pState->getClock().setTimeScale( getSpeed().getTimeScale() ) == false )
            return;
        (void)getMutableCity().update( frameTime, getSpeed().getTimeScale() ); // 시계와 같은 배율 — 시계만 밀면 빨리 감는 동안 결산만 잦고 생산 · 일꾼은 1 배속이다(감사 K-2 · K-10, 유니티 Time.timeScale 자리)
        settleMonths( getMutableCity(), pState->getClockEvents() );
        collectStepEvents();
    }
} // namespace sw
