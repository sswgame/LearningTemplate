#include "pch.h"

#include "Engine/Config/OcclusionCullingSettings.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestOcclusionCullingSettings )

using namespace sw;

// HZB 가림 판정 설정 — 문턱이 범위 밖이면 이유를 돌려준다(엔진 설정 읽기가 그 이유로 멈춘다). 커밋한 값은 ConfigFileSchemaTest 가 엔진 설정으로 읽는다.

/** @brief [OcclusionCullingSettingsTest] 발자국은 1 ~ 4, 깊이 치우침은 0 이상이다 — 밖이면 이유가 있다. */
SW_TEST_CASE( OcclusionCullingSettingsTest, ValidateRejectsOutOfRange )
{
    OcclusionCullingSettings config;
    config._footprintTexels = 2;
    config._depthBias       = 0.0f;
    SW_EXPECT_TRUE( ValidationContext::validateToExpected( config, {} ).has_value() );
    config._footprintTexels = 0;
    SW_EXPECT_FALSE( ValidationContext::validateToExpected( config, {} ).has_value() );
    config._footprintTexels = OcclusionCullingSettings::kMaxFootprintTexels + 1u;
    SW_EXPECT_FALSE( ValidationContext::validateToExpected( config, {} ).has_value() );
    config._footprintTexels = 2;
    config._depthBias       = -0.001f;
    SW_EXPECT_FALSE( ValidationContext::validateToExpected( config, {} ).has_value() );
}

SW_TEST_FILE_END()
