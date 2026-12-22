#include "pch.h"

#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/OcclusionCullingSettings.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestOcclusionCullingSettings )

using namespace sw;

// HZB 가림 판정 설정 — 문턱이 범위 밖이면 칸 이름과 함께 읽기가 진다(엔진 설정 읽기가 그 이유로 멈춘다). 커밋한 값은 ConfigFileSchemaTest 가 엔진 설정으로 읽는다.

/** @brief [OcclusionCullingSettingsTest] 발자국은 1 ~ 4, 깊이 치우침은 0 이상이다 — 밖이면 읽기가 진다(`PROPERTY( Min/Max )`). */
SW_TEST_CASE( OcclusionCullingSettingsTest, ReadRejectsOutOfRange )
{
    OcclusionCullingSettings config;
    SW_EXPECT_TRUE( ConfigSubsystem::readConfigJSON( config, R"({ "_bTwoPhase": true, "_footprintTexels": 2, "_depthBias": 0.0 })", "inside" ) );
    SW_EXPECT_EQUAL( 2u, config._footprintTexels );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( ConfigSubsystem::readConfigJSON( config, R"({ "_bTwoPhase": true, "_footprintTexels": 0, "_depthBias": 0.0 })", "below" ) );
    SW_EXPECT_FALSE( ConfigSubsystem::readConfigJSON( config, R"({ "_bTwoPhase": true, "_footprintTexels": 5, "_depthBias": 0.0 })", "above" ) );
    SW_EXPECT_FALSE( ConfigSubsystem::readConfigJSON( config, R"({ "_bTwoPhase": true, "_footprintTexels": 2, "_depthBias": -0.001 })", "negative bias" ) );
    SW_EXPECT_EQUAL( 2u, config._footprintTexels ); // 진 읽기는 앞 값을 지킨다(`StagedRead`)
}

SW_TEST_FILE_END()
