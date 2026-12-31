#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestOffscreenSceneRenderers )

using namespace sw;

/** @brief [OffscreenSceneRenderersTest] 함께 열린 미리보기 둘은 프레임마다 한 걸음만 나아가고, 이미 그리는 렌더러는 걸음을 쓰지 않는다 */
SW_TEST_CASE( OffscreenSceneRenderersTest, NewPreviewsStartOneStepPerFrame )
{
    using Stage = OffscreenSceneRenderers::StartStage;

    Stage  first      = Stage::NotCreated;
    Stage  second     = Stage::NotCreated;
    uint32 frameCount = 0;
    while ( second != Stage::Running && frameCount < 16u )
    {
        const Stage firstBefore  = first;
        const Stage secondBefore = second;
        uint32      stepCount    = 1;
        first                    = OffscreenSceneRenderers::advanceStart( first, stepCount );
        second                   = OffscreenSceneRenderers::advanceStart( second, stepCount );
        SW_EXPECT_EQUAL( stepCount, 0u );
        SW_EXPECT_TRUE( ( first != firstBefore ) != ( second != secondBefore ) ); // 한 프레임에 하나만
        ++frameCount;
    }
    SW_EXPECT_TRUE( first == Stage::Running );
    SW_EXPECT_EQUAL( frameCount, 8u ); // 세우기 · 업로드 · 첨부 · 그리기 × 둘
}

/** @brief [OffscreenSceneRenderersTest] 상한이 없으면(결정적 실행) 새 렌더러를 만든 프레임에 바로 그린다 */
SW_TEST_CASE( OffscreenSceneRenderersTest, UnlimitedStartDrawsAtOnce )
{
    using Stage = OffscreenSceneRenderers::StartStage;

    uint32 stepCount = UINT32_MAX;
    SW_EXPECT_TRUE( OffscreenSceneRenderers::advanceStart( Stage::NotCreated, stepCount ) == Stage::Running );
    SW_EXPECT_TRUE( OffscreenSceneRenderers::advanceStart( Stage::Uploaded, stepCount ) == Stage::Running );
    SW_EXPECT_EQUAL( stepCount, UINT32_MAX );
}

SW_TEST_FILE_END()
