#include "pch.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Wind/WindComponent.h"
#include "Engine/Presentation/ISoundPlayer.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Visual/Component/DirectionalLightComponent.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/World/Environment/WeatherSceneWriter.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

using namespace sw;

namespace
{
    struct WeatherStateTestUtil
    {
        static inline const hashed_string kSpring{ "Spring" };
        static inline const hashed_string kSummer{ "Summer" };
        static inline const hashed_string kWetness{ "wetness" };

        /** @brief 맑음은 어느 계절에나, 비는 여름에만 옵니다. 전환 10 초, 길이는 고정입니다. */
        static void loadTwoWeathers( WeatherCatalog& outCatalog )
        {
            SW_REQUIRE_TRUE( outCatalog.loadFromDetachedText( R"(<WeatherCatalog transitionSeconds="10">
                <Weather id="Clear" minDurationSeconds="100" maxDurationSeconds="100"><Values wetness="0"/></Weather>
                <Weather id="Rain" seasons="Summer:1" minDurationSeconds="50" maxDurationSeconds="50"><Values wetness="1"/></Weather>
            </WeatherCatalog>)",
                                                              "weather" ) );
        }

        /** @brief 셋이 고르게 나오는 표입니다. 순서가 시드에 따라 달라집니다. */
        static void loadThreeWeathers( WeatherCatalog& outCatalog )
        {
            SW_REQUIRE_TRUE( outCatalog.loadFromDetachedText( R"(<WeatherCatalog transitionSeconds="1">
                <Weather id="A" minDurationSeconds="10" maxDurationSeconds="20"/>
                <Weather id="B" minDurationSeconds="10" maxDurationSeconds="20"/>
                <Weather id="C" minDurationSeconds="10" maxDurationSeconds="20"/>
            </WeatherCatalog>)",
                                                              "weather" ) );
        }

        /** @brief 지금 날씨가 끝날 때까지 흘려 다음 날씨로 넘깁니다. */
        static bool finishCurrent( WeatherState& weather, const hashed_string& season )
        {
            return weather.update( weather.getRemaining() + 0.5f, season );
        }
    };
} // namespace

SW_TEST_CASE( WeatherStateTest, SeasonWeightsDecideWhatIsPossible )
{
    WeatherCatalog catalog;
    WeatherStateTestUtil::loadTwoWeathers( catalog );
    const WeatherDef* pRain = catalog.find( hashed_string( "Rain" ) );
    SW_REQUIRE_NOT_NULL( pRain );
    SW_EXPECT_EQUAL( 0.0f, pRain->computeWeight( WeatherStateTestUtil::kSpring ) );
    SW_EXPECT_EQUAL( 1.0f, pRain->computeWeight( WeatherStateTestUtil::kSummer ) );
    const WeatherDef* pClear = catalog.find( hashed_string( "Clear" ) );
    SW_REQUIRE_NOT_NULL( pClear );
    SW_EXPECT_EQUAL( 1.0f, pClear->computeWeight( WeatherStateTestUtil::kSpring ) );
}

SW_TEST_CASE( WeatherStateTest, InvalidSeasonWeightSkipsTheWeather )
{
    SW_EXPECT_LOG( "WeatherState.WeatherInvalidSeasonWeight" );
    SW_EXPECT_LOG( "WeatherState.WeatherInvalidFieldsSkipped" );
    WeatherCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<WeatherCatalog>
        <Weather id="Good"/>
        <Weather id="Bad" seasons="Spring:-1"/>
    </WeatherCatalog>)",
                                                   "weather" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() ); // 전부 아니면 없음: 맞는 날씨(Good)도 들어가지 않는다
}

// 시작 계절에 올 날씨가 없어도 올 수 있는 계절이 되면 날씨가 시작된다.
SW_TEST_CASE( WeatherStateTest, StartsOnceASeasonAllowsAWeather )
{
    WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog><Weather id="Rain" seasons="Summer:1"/></WeatherCatalog>)", "weather" ) );
    WeatherState weather;
    weather.initialize( &catalog, 7, WeatherStateTestUtil::kSpring );
    SW_EXPECT_TRUE( weather.getCurrent().empty() );
    SW_EXPECT_FALSE( weather.update( 1.0f, WeatherStateTestUtil::kSpring ) );
    SW_EXPECT_TRUE( weather.update( 1.0f, WeatherStateTestUtil::kSummer ) );
    SW_EXPECT_TRUE( weather.getCurrent() == hashed_string( "Rain" ) );
    SW_EXPECT_TRUE( weather.getRemaining() > 0.0f );
    SW_EXPECT_EQUAL( 1.0f, weather.getBlend() );
}

SW_TEST_CASE( WeatherStateTest, ChangeBlendsOverTheTransition )
{
    WeatherCatalog catalog;
    WeatherStateTestUtil::loadTwoWeathers( catalog );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    SW_EXPECT_TRUE( weather.getCurrent() == hashed_string( "Clear" ) );
    SW_EXPECT_EQUAL( 1.0f, weather.getBlend() );

    SW_EXPECT_TRUE( WeatherStateTestUtil::finishCurrent( weather, WeatherStateTestUtil::kSummer ) );
    SW_EXPECT_TRUE( weather.getCurrent() == hashed_string( "Rain" ) );
    SW_EXPECT_TRUE( weather.getPrevious() == hashed_string( "Clear" ) );
    SW_EXPECT_EQUAL( 0.0f, weather.computeValue( WeatherStateTestUtil::kWetness ) );

    SW_EXPECT_FALSE( weather.update( 5.0f, WeatherStateTestUtil::kSummer ) );
    SW_EXPECT_NEAR( 0.5f, weather.getBlend(), 1e-4f );
    SW_EXPECT_NEAR( 0.5f, weather.computeValue( WeatherStateTestUtil::kWetness ), 1e-4f );

    SW_EXPECT_FALSE( weather.update( 50.0f - 5.0f - 1.0f, WeatherStateTestUtil::kSummer ) );
    SW_EXPECT_EQUAL( 1.0f, weather.getBlend() );
    SW_EXPECT_NEAR( 1.0f, weather.computeValue( WeatherStateTestUtil::kWetness ), 1e-4f );
}

// 다른 날씨가 없으면 그대로 이어가고 바뀌었다고 하지 않는다.
SW_TEST_CASE( WeatherStateTest, StaysWhenThereIsNoOtherWeather )
{
    WeatherCatalog catalog;
    WeatherStateTestUtil::loadTwoWeathers( catalog );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    SW_EXPECT_FALSE( WeatherStateTestUtil::finishCurrent( weather, WeatherStateTestUtil::kSpring ) );
    SW_EXPECT_TRUE( weather.getCurrent() == hashed_string( "Clear" ) );
    SW_EXPECT_NEAR( 100.0f, weather.getRemaining(), 1e-2f );
}

SW_TEST_CASE( WeatherStateTest, NothingFlowsWithoutTimeOrCatalog )
{
    WeatherState empty;
    empty.initialize( nullptr, 1, WeatherStateTestUtil::kSpring );
    SW_EXPECT_FALSE( empty.update( 10.0f, WeatherStateTestUtil::kSpring ) );
    SW_EXPECT_TRUE( empty.getCurrent().empty() );
    SW_EXPECT_EQUAL( 0.0f, empty.computeValue( WeatherStateTestUtil::kWetness ) );

    WeatherCatalog catalog;
    WeatherStateTestUtil::loadTwoWeathers( catalog );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    const float32 remaining = weather.getRemaining();
    SW_EXPECT_FALSE( weather.update( 0.0f, WeatherStateTestUtil::kSpring ) );
    SW_EXPECT_FALSE( weather.update( -5.0f, WeatherStateTestUtil::kSpring ) );
    // 무한대 · NaN 걸음은 남은 시간을 NaN 으로 만들어 비가 올 수 있는 여름이면 날씨를 바꿨다 — 흘리지 않는다.
    SW_EXPECT_FALSE( weather.update( std::numeric_limits<float32>::quiet_NaN(), WeatherStateTestUtil::kSummer ) );
    SW_EXPECT_FALSE( weather.update( std::numeric_limits<float32>::infinity(), WeatherStateTestUtil::kSummer ) );
    SW_EXPECT_EQUAL( remaining, weather.getRemaining() );
    SW_EXPECT_TRUE( weather.getCurrent() == hashed_string( "Clear" ) );
}

SW_TEST_CASE( WeatherStateTest, ForceWeatherHonoursDurationAndImmediate )
{
    WeatherCatalog catalog;
    WeatherStateTestUtil::loadTwoWeathers( catalog );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );

    weather.forceWeather( hashed_string( "NoSuchWeather" ), Duration::fromSeconds( 5.0 ) );
    SW_EXPECT_TRUE( weather.getCurrent() == hashed_string( "Clear" ) );

    weather.forceWeather( hashed_string( "Rain" ), Duration::fromSeconds( 7.0 ) );
    SW_EXPECT_TRUE( weather.getCurrent() == hashed_string( "Rain" ) );
    SW_EXPECT_EQUAL( 7.0f, weather.getRemaining() );
    SW_EXPECT_EQUAL( 0.0f, weather.getBlend() );

    weather.forceWeather( hashed_string( "Clear" ), Duration::fromSeconds( 0.0 ), true );
    SW_EXPECT_EQUAL( 1.0f, weather.getBlend() );
    SW_EXPECT_NEAR( 100.0f, weather.getRemaining(), 1e-2f );

    // 같은 날씨를 다시 정하면 전환을 처음부터 하지 않고 길이만 바꾼다.
    weather.forceWeather( hashed_string( "Clear" ), Duration::fromSeconds( 3.0 ) );
    SW_EXPECT_EQUAL( 1.0f, weather.getBlend() );
    SW_EXPECT_EQUAL( 3.0f, weather.getRemaining() );
}

// 예보는 상태를 바꾸지 않고, 실제로 흘렀을 때와 같은 날씨를 말한다.
SW_TEST_CASE( WeatherStateTest, ForecastMatchesWhatActuallyHappens )
{
    WeatherCatalog catalog;
    WeatherStateTestUtil::loadThreeWeathers( catalog );
    WeatherState weather;
    weather.initialize( &catalog, 12345, WeatherStateTestUtil::kSpring );
    const hashed_string current   = weather.getCurrent();
    const float32       remaining = weather.getRemaining();

    vector<hashed_string> listForecast;
    weather.forecast( WeatherStateTestUtil::kSpring, 8, listForecast );
    SW_REQUIRE_EQUAL( size_t{ 8 }, listForecast.size() );
    SW_EXPECT_TRUE( weather.getCurrent() == current );
    SW_EXPECT_EQUAL( remaining, weather.getRemaining() );

    for ( const hashed_string& expected : listForecast )
    {
        SW_EXPECT_TRUE( WeatherStateTestUtil::finishCurrent( weather, WeatherStateTestUtil::kSpring ) );
        SW_EXPECT_TRUE( weather.getCurrent() == expected );
    }
}

SW_TEST_CASE( WeatherStateTest, SameSeedSameWeather )
{
    WeatherCatalog catalog;
    WeatherStateTestUtil::loadThreeWeathers( catalog );
    WeatherState first;
    WeatherState second;
    first.initialize( &catalog, 99, WeatherStateTestUtil::kSpring );
    second.initialize( &catalog, 99, WeatherStateTestUtil::kSpring );
    for ( uint32 step = 0; step < 16; ++step )
    {
        SW_EXPECT_TRUE( first.getCurrent() == second.getCurrent() );
        SW_EXPECT_EQUAL( first.getRemaining(), second.getRemaining() );
        (void)WeatherStateTestUtil::finishCurrent( first, WeatherStateTestUtil::kSpring );
        (void)WeatherStateTestUtil::finishCurrent( second, WeatherStateTestUtil::kSpring );
    }
}

// 저장한 상태로 돌아오면 앞으로의 날씨까지 같다.
SW_TEST_CASE( WeatherStateTest, StateRoundTripKeepsTheFuture )
{
    WeatherCatalog catalog;
    WeatherStateTestUtil::loadThreeWeathers( catalog );
    WeatherState weather;
    weather.initialize( &catalog, 5, WeatherStateTestUtil::kSpring );
    (void)WeatherStateTestUtil::finishCurrent( weather, WeatherStateTestUtil::kSpring );
    Archive written;
    weather.writeState( written );

    WeatherState loaded;
    loaded.initialize( &catalog, 1000, WeatherStateTestUtil::kSpring );
    Archive reader( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( loaded.readState( reader ) );
    SW_EXPECT_TRUE( loaded.getCurrent() == weather.getCurrent() );
    SW_EXPECT_TRUE( loaded.getPrevious() == weather.getPrevious() );
    SW_EXPECT_EQUAL( weather.getRemaining(), loaded.getRemaining() );
    SW_EXPECT_EQUAL( weather.getBlend(), loaded.getBlend() );

    vector<hashed_string> listExpected;
    vector<hashed_string> listLoaded;
    weather.forecast( WeatherStateTestUtil::kSpring, 6, listExpected );
    loaded.forecast( WeatherStateTestUtil::kSpring, 6, listLoaded );
    SW_EXPECT_TRUE( listExpected == listLoaded );
}

// 지금 표에 없는 날씨의 상태나 깨진 바이트는 거절하고 상태를 그대로 둔다.
SW_TEST_CASE( WeatherStateTest, RefusedStateLeavesTheSystemAlone )
{
    WeatherCatalog catalog;
    WeatherStateTestUtil::loadTwoWeathers( catalog );
    WeatherState saved;
    saved.initialize( &catalog, 3, WeatherStateTestUtil::kSpring );
    Archive written;
    saved.writeState( written );

    WeatherCatalog otherCatalog;
    SW_REQUIRE_TRUE( otherCatalog.loadFromDetachedText( R"(<WeatherCatalog><Weather id="Snow"/></WeatherCatalog>)", "weather" ) );
    WeatherState other;
    other.initialize( &otherCatalog, 3, WeatherStateTestUtil::kSpring );
    const float32 remaining = other.getRemaining();
    Archive       unknown( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( other.readState( unknown ) );
    SW_EXPECT_TRUE( other.getCurrent() == hashed_string( "Snow" ) );
    SW_EXPECT_EQUAL( remaining, other.getRemaining() );

    Archive truncated( written.getData(), written.getSize() - 2 );
    SW_EXPECT_FALSE( saved.readState( truncated ) );
    SW_EXPECT_TRUE( saved.getCurrent() == hashed_string( "Clear" ) );
}

/**
 * @brief [WeatherStateTest] 카탈로그의 `<MaterialBinding>` 은 날씨 값을 묶음 칸 채널에 잇는다 — 적은 채널은 날씨 값(날씨가 없으면 0), 빈 채널은 파일 값.
 *        묶음 없는 바인딩은 읽기 오류다
 */
SW_TEST_CASE( WeatherStateTest, MaterialBindingsMapWeatherValuesToChannels )
{
    WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog transitionSeconds="10" materialCollection="engine/materials/weather.matparams.xml">
        <MaterialBinding parameter="Weather" valueX="wetness" valueY="puddle"/>
        <Weather id="Rain" minDurationSeconds="50" maxDurationSeconds="50"><Values wetness="1" puddle="0.5"/></Weather>
    </WeatherCatalog>)",
                                                   "weather" ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( catalog.getMaterialBindings().size() ) );
    SW_EXPECT_TRUE( catalog.getMaterialCollection() == "engine/materials/weather.matparams.xml" );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    const float4 fileValue{ 0.25f, 0.5f, 0.75f, 18.0f };
    const float4 rain = WeatherMaterialWriter::computeValue( catalog.getMaterialBindings().front(), fileValue, &weather );
    SW_EXPECT_NEAR( 1.0f, rain._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, rain._y, 1.0e-6f );
    SW_EXPECT_NEAR( 0.75f, rain._z, 1.0e-6f );
    SW_EXPECT_NEAR( 18.0f, rain._w, 1.0e-6f );
    const float4 none = WeatherMaterialWriter::computeValue( catalog.getMaterialBindings().front(), fileValue, nullptr );
    SW_EXPECT_NEAR( 0.0f, none._x, 1.0e-6f );

    WeatherCatalog broken;
    SW_EXPECT_LOG( "WeatherState.MaterialBindingNoCollection" );
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<WeatherCatalog><MaterialBinding parameter="Weather" valueX="wetness"/><Weather id="Clear" minDurationSeconds="100" maxDurationSeconds="100"/></WeatherCatalog>)", "weather" ) );
    SW_EXPECT_TRUE( broken.getMaterialBindings().empty() );
    SW_EXPECT_TRUE( broken.isEmpty() );
}

/** @brief [WeatherStateTest] `<SceneBinding>` 은 날씨 값을 배율로 옮긴다 — 0 은 atZero, 1 은 atOne, 같은 대상은 곱하고, 바인딩이 없는 대상은 1 이다 */
SW_TEST_CASE( WeatherStateTest, SceneBindingsScaleSceneValues )
{
    WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog transitionSeconds="10">
        <SceneBinding target="SunIntensity" value="skyLight" atZero="0.2" atOne="1"/>
        <SceneBinding target="WindSpeed" value="wind" atZero="1" atOne="4"/>
        <SceneBinding target="WindSpeed" value="gale" atZero="1" atOne="2"/>
        <SoundBinding event="Weather.Rain" value="rain" parameter="WeatherRain" opennessParameter="WeatherOpenness"/>
        <Weather id="Storm" minDurationSeconds="50" maxDurationSeconds="50"><Values skyLight="0" wind="0.5" gale="1" rain="1"/></Weather>
    </WeatherCatalog>)",
                                                   "weather" ) );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( catalog.getSceneBindings().size() ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( catalog.getSoundBindings().size() ) );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    SW_EXPECT_NEAR( 0.2f, WeatherSceneWriter::computeScale( catalog, weather, WeatherSceneTarget::SunIntensity ), 1.0e-6f );
    SW_EXPECT_NEAR( 5.0f, WeatherSceneWriter::computeScale( catalog, weather, WeatherSceneTarget::WindSpeed ), 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, WeatherSceneWriter::computeScale( catalog, weather, WeatherSceneTarget::FogDensity ), 1.0e-6f );
}

/** @brief [WeatherStateTest] 쓰개는 씬의 빛 · 바람에 배율을 쓰고, 값이 0 보다 큰 소리를 내며, 닫으면 배율을 1 로 되돌린다 */
SW_TEST_CASE( WeatherStateTest, SceneWriterScalesAndRestoresTheScene )
{
    WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog transitionSeconds="10">
        <SceneBinding target="SunIntensity" value="skyLight" atZero="0.25" atOne="1"/>
        <SceneBinding target="WindSpeed" value="wind" atZero="1" atOne="3"/>
        <SoundBinding event="Weather.Rain" value="rain" parameter="WeatherRain"/>
        <Weather id="Storm" minDurationSeconds="50" maxDurationSeconds="50"><Values skyLight="0" wind="1" rain="1"/></Weather>
    </WeatherCatalog>)",
                                                   "weather" ) );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Sky" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    DirectionalLightComponent* pSun  = pObject->addComponent<DirectionalLightComponent>();
    WindComponent*             pWind = pObject->addComponent<WindComponent>();
    SW_REQUIRE_NOT_NULL( pSun );
    SW_REQUIRE_NOT_NULL( pWind );
    pSun->setIntensity( 2.0f );
    pWind->setSpeed( 4.0f );
    WeatherSceneWriter writer;
    writer.open( &catalog );
    SW_EXPECT_TRUE( writer.isOpen() );
    if ( game::findSubsystem<ISoundPlayer>() != nullptr )
        SW_EXPECT_LOG( "AudioEngine.UnknownAudioEvent" ); // 소리를 내려 한다 — 이벤트 라이브러리는 게임이 설 때 싣는다
    writer.apply( manager, weather );
    SW_EXPECT_NEAR( 0.5f, pSun->getIntensity(), 1.0e-6f );
    SW_EXPECT_NEAR( 12.0f, pWind->makeSettings()._speed, 1.0e-5f );
    SW_EXPECT_TRUE( writer.isSoundPlaying( hashed_string( "Weather.Rain" ) ) );
    writer.close( &manager );
    SW_EXPECT_NEAR( 2.0f, pSun->getIntensity(), 1.0e-6f );
    SW_EXPECT_NEAR( 4.0f, pWind->makeSettings()._speed, 1.0e-6f );
    SW_EXPECT_FALSE( writer.isSoundPlaying( hashed_string( "Weather.Rain" ) ) );
}
