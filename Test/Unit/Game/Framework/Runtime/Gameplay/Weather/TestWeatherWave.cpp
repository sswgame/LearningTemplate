#include "pch.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Weather/WeatherWaveComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestWeatherWave )

// WeatherWaveTest — 날씨 값 → 파도 진폭 배율(잔잔 1 · 폭풍 stormScale), 날씨가 없는 씬은 배율 1. 폭풍 속 배의 롤 · 피치는 시나리오 game.simulation.boat 가 본다.

using namespace sw;

namespace
{
    /** @struct WeatherWaveComponentTestAccess @brief `WeatherWaveComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WeatherWaveComponentTestAccess
    {
        static constexpr const utf8* kComputeAmplitudeScale = "computeAmplitudeScale";

        static float32 computeAmplitudeScale( float32 weatherValue, float32 stormScale ) { return test::ReflectedMethod<float32( float32, float32 )>::callStatic<WeatherWaveComponent>( kComputeAmplitudeScale, weatherValue, stormScale ); }
    };

    // 칸 이름은 여기 한 곳에만 적는다. 이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다(컴파일 오류가 아니다).
    constexpr const utf8* kWaveAmplitudeScaleField = "_waveAmplitudeScale";
} // namespace

/** @brief [WeatherWaveTest] 날씨 값 0 이면 1, 1 이면 폭풍 배율, 그 사이는 직선이고 음수는 0 으로 본다 */
SW_TEST_CASE( WeatherWaveTest, WeatherValueMapsToAmplitudeScale )
{
    SW_EXPECT_NEAR( 1.0f, WeatherWaveComponentTestAccess::computeAmplitudeScale( 0.0f, 4.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 4.0f, WeatherWaveComponentTestAccess::computeAmplitudeScale( 1.0f, 4.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 2.5f, WeatherWaveComponentTestAccess::computeAmplitudeScale( 0.5f, 4.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, WeatherWaveComponentTestAccess::computeAmplitudeScale( -2.0f, 4.0f ), 1.0e-6f );
}

/** @brief [WeatherWaveTest] 판 상태가 없는 씬에서는 틱이 물의 배율을 1 로 둔다(앞서 바꿔 둔 값을 되돌린다) */
SW_TEST_CASE( WeatherWaveTest, NoWeatherKeepsTheWrittenWaves )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Sea" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    WaterBodyComponent*   pWater = pObject->addComponent<WaterBodyComponent>();
    WeatherWaveComponent* pWaves = pObject->addComponent<WeatherWaveComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    SW_REQUIRE_NOT_NULL( pWaves );
    test::ReflectedFieldRead::edit<hashed_string>( *pWaves, "_weatherValue" ) = hashed_string( "wind" ); // 데이터가 적는 필수 칸이다
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    pWater->setWaveAmplitudeScale( 3.0f );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_NEAR( 1.0f, test::ReflectedFieldRead::read<float32>( *pWater, kWaveAmplitudeScaleField ), 1.0e-6f );
}

SW_TEST_FILE_END()
