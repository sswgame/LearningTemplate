// WeatherGameActionsTest — `weather.force` 동작이 판 상태의 날씨를 정하는지(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Base/Trigger/TriggerComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestWeatherGameActions )

using namespace sw;

/** @brief [WeatherGameActionsTest] 이름 · 길이 · 바로 바꾸기 칸대로 날씨가 바뀐다. 클라이언트 월드는 바꾸지 않고, 카탈로그에 없는 날씨는 오류다 */
SW_TEST_CASE( WeatherGameActionsTest, ForceActionSetsTheSessionWeather )
{
    SW_EXPECT_LOG( "WeatherActions.UnknownWeather" );
    const shared_ptr<WeatherCatalog> pCatalog = make_shared<WeatherCatalog>();
    SW_REQUIRE_TRUE( pCatalog->loadFromDetachedText( R"(<WeatherCatalog transition="10">
        <Weather id="Clear" minDuration="100" maxDuration="100"/>
        <Weather id="Storm" weight="0" minDuration="50" maxDuration="50"/>
    </WeatherCatalog>)",
                                                     "weather" ) );
    GameObjectManager         manager;
    GameStateComponent* const pState  = manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    TriggerComponent* const   pSwitch = manager.createGameObject( hashed_string( "Switch" ) )->addComponent<TriggerComponent>();
    GameObject* const         pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    SW_REQUIRE_NOT_NULL( pState );
    SW_REQUIRE_NOT_NULL( pSwitch );
    GameStateDesc settings{};
    settings._pWeatherCatalog = pCatalog;
    SW_REQUIRE_TRUE( pState->initialize( settings ) == GameStateInitResult::Fresh );
    SW_REQUIRE_TRUE( pState->getWeather().getCurrent() == hashed_string( "Clear" ) );

    TriggerComponentTestAccess::setOnce( *pSwitch, false );
    SW_REQUIRE_TRUE( pSwitch->setEnterActions( "weather.force(Storm, 7, true)" ) );
    {
        SceneNetLinkTestBinding client( manager, NetPeerRole::Client );
        SW_EXPECT_FALSE( pSwitch->activate( pPlayer ) );
        SW_EXPECT_TRUE( pState->getWeather().getCurrent() == hashed_string( "Clear" ) );
    }
    SceneNetLinkTestBinding server( manager, NetPeerRole::Server ); // 클라이언트였던 월드는 링크가 비어도 정하지 않는다
    SW_EXPECT_TRUE( pSwitch->activate( pPlayer ) );
    SW_EXPECT_TRUE( pState->getWeather().getCurrent() == hashed_string( "Storm" ) );
    SW_EXPECT_EQUAL( 7.0f, pState->getWeather().getRemaining() );
    SW_EXPECT_EQUAL( 1.0f, pState->getWeather().getBlend() );

    SW_REQUIRE_TRUE( pSwitch->setEnterActions( "weather.force(NoSuchWeather)" ) );
    SW_EXPECT_FALSE( pSwitch->activate( pPlayer ) );
    SW_EXPECT_TRUE( pState->getWeather().getCurrent() == hashed_string( "Storm" ) );
}

SW_TEST_FILE_END()
