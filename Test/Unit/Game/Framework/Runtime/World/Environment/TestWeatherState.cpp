#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Field/WindComponent.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/World/Environment/WeatherSceneWriter.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Environment/Sky/SkyComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestWeatherState )

using namespace sw;

namespace
{
    /** @struct WeatherMaterialWriterTestAccess @brief `WeatherMaterialWriter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WeatherMaterialWriterTestAccess
    {
        static constexpr const utf8* kComputeValue = "computeValue";

        static float4 computeValue( const WeatherMaterialBinding& binding, const float4& fileValue, const WeatherState* pWeather ) { return test::ReflectedMethod<float4( const WeatherMaterialBinding&, const float4&, const WeatherState* )>::callStatic<WeatherMaterialWriter>( kComputeValue, binding, fileValue, pWeather ); }
    };

    /** @struct WeatherSceneWriterTestAccess @brief `WeatherSceneWriter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WeatherSceneWriterTestAccess
    {
        static constexpr const utf8* kComputeScale = "computeScale";

        static float32 computeScale( const WeatherCatalog& catalog, const WeatherState& weather, WeatherSceneTarget target ) { return test::ReflectedMethod<float32( const WeatherCatalog&, const WeatherState&, WeatherSceneTarget )>::callStatic<WeatherSceneWriter>( kComputeScale, catalog, weather, target ); }
    };

    /** @struct WindComponentTestAccess @brief `WindComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WindComponentTestAccess
    {
        static constexpr const utf8* kMakeSettings = "makeSettings";

        static WindSettings makeSettings( const WindComponent& self ) { return test::ReflectedMethod<WindSettings()>::call( self, kMakeSettings ); }
    };

    struct WeatherStateTestUtil
    {
        static inline const hashed_string kSpring{ "Spring" };
        static inline const hashed_string kSummer{ "Summer" };
        static inline const hashed_string kWetness{ "wetness" };

        /** @brief 맑음은 어느 계절에나, 비는 여름에만 옵니다. 전환 10 초, 길이는 고정입니다. */
        static void loadTwoWeathers( WeatherCatalog& outCatalog )
        {
            SW_REQUIRE_TRUE( outCatalog.loadFromDetachedText( R"(<WeatherCatalog transition="10">
                <Weather id="Clear" minDuration="100" maxDuration="100"><Values wetness="0"/></Weather>
                <Weather id="Rain" minDuration="50" maxDuration="50"><Season season="Summer" weight="1"/><Values wetness="1"/></Weather>
            </WeatherCatalog>)",
                                                              "weather" ) );
        }

        /** @brief 셋이 고르게 나오는 표입니다. 순서가 시드에 따라 달라집니다. */
        static void loadThreeWeathers( WeatherCatalog& outCatalog )
        {
            SW_REQUIRE_TRUE( outCatalog.loadFromDetachedText( R"(<WeatherCatalog transition="1">
                <Weather id="A" minDuration="10" maxDuration="20"/>
                <Weather id="B" minDuration="10" maxDuration="20"/>
                <Weather id="C" minDuration="10" maxDuration="20"/>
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
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "WeatherState.WeatherInvalidFieldsSkipped" );
    WeatherCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<WeatherCatalog>
        <Weather id="Good"/>
        <Weather id="Bad"><Season season="Spring" weight="-1"/></Weather>
    </WeatherCatalog>)",
                                                   "weather" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() ); // 전부 아니면 없음: 맞는 날씨(Good)도 들어가지 않는다
}

// 시작 계절에 올 날씨가 없어도 올 수 있는 계절이 되면 날씨가 시작된다.
SW_TEST_CASE( WeatherStateTest, StartsOnceASeasonAllowsAWeather )
{
    WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog><Weather id="Rain"><Season season="Summer" weight="1"/></Weather></WeatherCatalog>)", "weather" ) );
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
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog transition="10" materialCollection="engine/materials/nature/weather.matparams.xml">
        <MaterialBinding parameter="Weather" valueX="wetness" valueY="puddle"/>
        <Weather id="Rain" minDuration="50" maxDuration="50"><Values wetness="1" puddle="0.5"/></Weather>
    </WeatherCatalog>)",
                                                   "weather" ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( catalog.getMaterialBindings().size() ) );
    SW_EXPECT_TRUE( catalog.getMaterialCollection() == "engine/materials/nature/weather.matparams.xml" );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    const float4 fileValue{ 0.25f, 0.5f, 0.75f, 18.0f };
    const float4 rain = WeatherMaterialWriterTestAccess::computeValue( catalog.getMaterialBindings().front(), fileValue, &weather );
    SW_EXPECT_NEAR( 1.0f, rain._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, rain._y, 1.0e-6f );
    SW_EXPECT_NEAR( 0.75f, rain._z, 1.0e-6f );
    SW_EXPECT_NEAR( 18.0f, rain._w, 1.0e-6f );
    const float4 none = WeatherMaterialWriterTestAccess::computeValue( catalog.getMaterialBindings().front(), fileValue, nullptr );
    SW_EXPECT_NEAR( 0.0f, none._x, 1.0e-6f );

    WeatherCatalog broken;
    SW_EXPECT_LOG( "WeatherState.MaterialBindingNoCollection" );
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<WeatherCatalog><MaterialBinding parameter="Weather" valueX="wetness"/><Weather id="Clear" minDuration="100" maxDuration="100"/></WeatherCatalog>)", "weather" ) );
    SW_EXPECT_TRUE( broken.getMaterialBindings().empty() );
    SW_EXPECT_TRUE( broken.isEmpty() );
}

/** @brief [WeatherStateTest] `<SceneBinding>` 은 날씨 값을 배율로 옮긴다 — 0 은 atZero, 1 은 atOne, 같은 대상은 곱하고, 바인딩이 없는 대상은 1 이다 */
SW_TEST_CASE( WeatherStateTest, SceneBindingsScaleSceneValues )
{
    WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog transition="10">
        <SceneBinding target="SunIntensity" value="skyLight" atZero="0.2" atOne="1"/>
        <SceneBinding target="WindSpeed" value="wind" atZero="1" atOne="4"/>
        <SceneBinding target="WindSpeed" value="gale" atZero="1" atOne="2"/>
        <SoundBinding event="Weather.Rain" value="rain" parameter="WeatherRain" opennessParameter="WeatherOpenness"/>
        <Weather id="Storm" minDuration="50" maxDuration="50"><Values skyLight="0" wind="0.5" gale="1" rain="1"/></Weather>
    </WeatherCatalog>)",
                                                   "weather" ) );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( catalog.getSceneBindings().size() ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( catalog.getSoundBindings().size() ) );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    SW_EXPECT_NEAR( 0.2f, WeatherSceneWriterTestAccess::computeScale( catalog, weather, WeatherSceneTarget::SunIntensity ), 1.0e-6f );
    SW_EXPECT_NEAR( 5.0f, WeatherSceneWriterTestAccess::computeScale( catalog, weather, WeatherSceneTarget::WindSpeed ), 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, WeatherSceneWriterTestAccess::computeScale( catalog, weather, WeatherSceneTarget::FogDensity ), 1.0e-6f );
}

/** @brief [WeatherStateTest] 쓰개는 씬의 빛 · 바람에 배율을 쓰고, 값이 0 보다 큰 소리를 내며, 닫으면 배율을 1 로 되돌린다 */
SW_TEST_CASE( WeatherStateTest, SceneWriterScalesAndRestoresTheScene )
{
    WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog transition="10">
        <SceneBinding target="SunIntensity" value="skyLight" atZero="0.25" atOne="1"/>
        <SceneBinding target="WindSpeed" value="wind" atZero="1" atOne="3"/>
        <SoundBinding event="Weather.Rain" value="rain" parameter="WeatherRain"/>
        <Weather id="Storm" minDuration="50" maxDuration="50"><Values skyLight="0" wind="1" rain="1"/></Weather>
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
    if ( GameInstanceSubsystem::findSubsystem<ISoundPlayer>() != nullptr )
        SW_EXPECT_LOG( "AudioEngine.UnknownAudioEvent" ); // 소리를 내려 한다 — 이벤트 라이브러리는 게임이 설 때 싣는다
    writer.apply( manager, weather, 12.0f );
    SW_EXPECT_NEAR( 0.5f, pSun->getIntensity(), 1.0e-6f );
    SW_EXPECT_NEAR( 12.0f, WindComponentTestAccess::makeSettings( *pWind )._speed, 1.0e-5f );
    SW_EXPECT_TRUE( writer.isSoundPlaying( hashed_string( "Weather.Rain" ) ) );
    writer.close( &manager );
    SW_EXPECT_NEAR( 2.0f, pSun->getIntensity(), 1.0e-6f );
    SW_EXPECT_NEAR( 4.0f, WindComponentTestAccess::makeSettings( *pWind )._speed, 1.0e-6f );
    SW_EXPECT_FALSE( writer.isSoundPlaying( hashed_string( "Weather.Rain" ) ) );
}

/** @brief [WeatherStateTest] 색조는 이웃한 두 키를 시각으로 섞고 자정을 넘어 이어지며, 제 키가 있는 날씨는 공통 키를 보지 않고, 날씨가 넘어가는 동안은 두 날씨의 색을 섞는다 */
SW_TEST_CASE( WeatherStateTest, ColorKeysBlendAcrossHoursAndWeathers )
{
    WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog transition="10">
        <ColorKey hour="6" fogTint="1,0.6,0.2,1" saturation="1"/>
        <ColorKey hour="18" fogTint="0.2,0.4,1,1" gain="1,1,2" saturation="0.5"/>
        <ColorKey hour="12" weather="Rain" fogTint="0.4,0.4,0.4,1" saturation="0"/>
        <Weather id="Clear" minDuration="100" maxDuration="100"/>
        <Weather id="Rain" weight="0" minDuration="100" maxDuration="100"/>
    </WeatherCatalog>)",
                                                   "weather" ) );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    SW_REQUIRE_TRUE( weather.getCurrent() == hashed_string( "Clear" ) );
    SW_EXPECT_NEAR( 1.0f, WeatherSceneWriter::computeColor( catalog, weather, 6.0f )._fogTint._r, 1.0e-5f );
    SW_EXPECT_NEAR( 0.6f, WeatherSceneWriter::computeColor( catalog, weather, 12.0f )._fogTint._r, 1.0e-5f );
    SW_EXPECT_NEAR( 1.5f, WeatherSceneWriter::computeColor( catalog, weather, 12.0f )._gain._z, 1.0e-5f );
    // 18 시에서 다음 날 6 시까지 12 시간의 4 분의 1 과 4 분의 3
    SW_EXPECT_NEAR( 0.4f, WeatherSceneWriter::computeColor( catalog, weather, 21.0f )._fogTint._r, 1.0e-5f );
    SW_EXPECT_NEAR( 0.8f, WeatherSceneWriter::computeColor( catalog, weather, 3.0f )._fogTint._r, 1.0e-5f );

    weather.forceWeather( hashed_string( "Rain" ), Duration::fromSeconds( 100.0 ) );
    SW_EXPECT_FALSE( weather.update( 5.0f, WeatherStateTestUtil::kSpring ) );
    SW_EXPECT_NEAR( 0.7f, WeatherSceneWriter::computeColor( catalog, weather, 6.0f )._fogTint._r, 1.0e-5f );
    SW_EXPECT_NEAR( 0.5f, WeatherSceneWriter::computeColor( catalog, weather, 6.0f )._saturation, 1.0e-5f );
    SW_EXPECT_FALSE( weather.update( 5.0f, WeatherStateTestUtil::kSpring ) );
    SW_EXPECT_NEAR( 0.4f, WeatherSceneWriter::computeColor( catalog, weather, 6.0f )._fogTint._r, 1.0e-5f );
}

/** @brief [WeatherStateTest] 색조 키가 모르는 날씨를 가리키거나, 같은 시각을 두 번 적거나, 키 없는 날씨가 남으면 표를 읽지 않는다 */
SW_TEST_CASE( WeatherStateTest, IncompleteColorKeysAreRefused )
{
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    WeatherCatalog unknown;
    SW_EXPECT_FALSE( unknown.loadFromDetachedText( R"(<WeatherCatalog><ColorKey hour="6"/><ColorKey hour="6" weather="Fog"/><Weather id="Clear"/></WeatherCatalog>)", "weather" ) );
    SW_EXPECT_LOG( "WeatherState.ColorKeyDuplicate" );
    WeatherCatalog duplicate;
    SW_EXPECT_FALSE( duplicate.loadFromDetachedText( R"(<WeatherCatalog><ColorKey hour="6"/><ColorKey hour="6"/><Weather id="Clear"/></WeatherCatalog>)", "weather" ) );
    SW_EXPECT_LOG( "WeatherState.ColorKeyMissing" );
    WeatherCatalog missing;
    SW_EXPECT_FALSE( missing.loadFromDetachedText( R"(<WeatherCatalog><ColorKey hour="6" weather="Clear"/><Weather id="Clear"/><Weather id="Rain"/></WeatherCatalog>)", "weather" ) );
}

/** @brief [WeatherStateTest] 쓰개는 바인딩 없이 색조 키만 있어도 열려 안개 · 하늘 · 색 보정 볼륨을 물들이고, 닫으면 적은 색으로 되돌린다 */
SW_TEST_CASE( WeatherStateTest, SceneWriterTintsAndRestoresTheScene )
{
    WeatherCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WeatherCatalog>
        <ColorKey hour="0" fogTint="1,1,0,1" ambientTint="0,1,1,1" gain="1,0.5,2" saturation="0.5"/>
        <Weather id="Clear"/>
    </WeatherCatalog>)",
                                                   "weather" ) );
    WeatherState weather;
    weather.initialize( &catalog, 1, WeatherStateTestUtil::kSpring );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Sky" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    FogComponent*               pFog    = pObject->addComponent<FogComponent>();
    SkyComponent*               pSky    = pObject->addComponent<SkyComponent>();
    PostProcessVolumeComponent* pVolume = pObject->addComponent<PostProcessVolumeComponent>();
    SW_REQUIRE_NOT_NULL( pFog );
    SW_REQUIRE_NOT_NULL( pSky );
    SW_REQUIRE_NOT_NULL( pVolume );
    PostProcessOverrides overrides;
    overrides._bColorGain  = SW_TRUE;
    overrides._bSaturation = SW_TRUE;
    pVolume->setSettings( PostProcessSettings{}, overrides );
    pVolume->setVolume( VolumeShape::makeUnbound(), 0.0f, 1.0f, 0.0f );
    const float3 fogColor = pFog->makeSettings()._color;
    const float3 zenith   = SkyComponentTestAccess::makeGradient( *pSky )._zenithColor;

    WeatherSceneWriter writer;
    writer.open( &catalog );
    SW_REQUIRE_TRUE( writer.isOpen() );
    writer.apply( manager, weather, 9.0f );
    SW_EXPECT_NEAR( fogColor._x, pFog->makeSettings()._color._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, pFog->makeSettings()._color._z, 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, SkyComponentTestAccess::makeGradient( *pSky )._zenithColor._x, 1.0e-6f );
    SW_EXPECT_NEAR( zenith._z, SkyComponentTestAccess::makeGradient( *pSky )._zenithColor._z, 1.0e-6f );
    const PostProcessSettings resolved = PostProcessVolumeComponent::resolveAt( manager.getComponentRegistry(), float3{}, PostProcessSettings{} );
    SW_EXPECT_NEAR( 0.5f, resolved._colorGain._y, 1.0e-6f );
    SW_EXPECT_NEAR( 2.0f, resolved._colorGain._z, 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, resolved._saturation, 1.0e-6f );

    writer.close( &manager );
    SW_EXPECT_NEAR( fogColor._z, pFog->makeSettings()._color._z, 1.0e-6f );
    SW_EXPECT_NEAR( zenith._x, SkyComponentTestAccess::makeGradient( *pSky )._zenithColor._x, 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, PostProcessVolumeComponent::resolveAt( manager.getComponentRegistry(), float3{}, PostProcessSettings{} )._saturation, 1.0e-6f );
}

SW_TEST_FILE_END()
