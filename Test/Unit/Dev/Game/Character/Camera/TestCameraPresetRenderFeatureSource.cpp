#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Cook/Interface/SceneCookProcessor.h"

#include "Engine/System/Config/Pack/PackEngineSettings.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCameraPresetRenderFeatureSource )

// 카메라 프리셋 렌즈의 렌더 기능 출처: 조리개를 연 원근 프리셋이 있는 카탈로그는 피사계 심도를 쓴다(쿠킹의 패스 대조가 본다).

using namespace sw;

/**
 * @brief [CameraPresetRenderFeaturesTest] 슈터 카탈로그(돌리 · 킬캠 렌즈 f/2.8 · f/2)는 피사계 심도를 쓰고, 렌즈를 적지 않은 엔진 기본 카탈로그는 쓰지 않는다
 * @details 변이: 출처가 등록되지 않거나 프리셋 렌즈를 보지 않으면 첫 기대가 진다. 조리개를 보지 않으면(모든 원근 프리셋을 셈) 둘째 기대가 진다.
 */
SW_TEST_CASE( CameraPresetRenderFeaturesTest, OpenApertureLensUsesDepthOfField )
{
    const RenderFeatureSource* pSource = NamedEntryRegistry<RenderFeatureSource>::find( "CameraPresetLens" );
    SW_REQUIRE_NOT_NULL( pSource );

    vector<RenderPipelineFeature> listFeature;
    SW_REQUIRE_TRUE( pSource->_pCollect( "game/cameras/shooter_3d/shooter.cameras.xml", listFeature ) );
    SW_EXPECT_TRUE( listFeature.size() == 1 && listFeature.front() == RenderPipelineFeature::DepthOfField );

    listFeature.clear();
    SW_REQUIRE_TRUE( pSource->_pCollect( "engine/cameras/default.cameras.xml", listFeature ) );
    SW_EXPECT_TRUE( listFeature.empty() );
}

SW_TEST_FILE_END()
