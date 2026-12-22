#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFramePassRecorderGPUCommands )

// GPU 가 간접 인자 개수를 맡을지 — 주 시점을 컬링할 수 없는 프레임은 업로드 앞에서 CPU 개수 길로 보낸다(지난 프레임의 GPU 개수로 그리지 않는다).

using namespace sw;

namespace
{
    /** @brief 컬링 상수 버퍼를 만든 것처럼 핸들 · 인덱스를 채웁니다(디바이스 없이 `isReadyForCulling` 만 본다). */
    void markCullConstantReady( RenderView& view )
    {
        view._cullCb._buffer = RHIBufferHandle{ 1u };
        view._cullCb._index  = RHIBufferSRVIndex{ 1u };
    }
} // namespace

/**
 * @brief [FramePassRecorderGPUCommandsTest] 설정 · PSO · 주 시점의 시점과 그림자 컬링 상수 버퍼가 모두 있어야 GPU 가 개수를 맡는다
 * @details 변이: 주 시점 조건을 빼면 상수 버퍼가 없는 프레임도 GPU 길이 되어 둘째 · 셋째 기대가 진다.
 */
SW_TEST_CASE( FramePassRecorderGPUCommandsTest, MainViewWithoutCullConstantsKeepsCPUCounts )
{
    FrameViewTarget mainView;
    SW_EXPECT_FALSE( FramePassRecorder::canGenerateCommandsOnGPU( true, true, mainView ) ); // 상수 버퍼를 아직 못 만들었다

    markCullConstantReady( mainView._cullInput );
    SW_EXPECT_FALSE( FramePassRecorder::canGenerateCommandsOnGPU( true, true, mainView ) ); // 그림자 슬롯은 돌 수 없다

    markCullConstantReady( mainView._shadowCullInput );
    SW_EXPECT_TRUE( FramePassRecorder::canGenerateCommandsOnGPU( true, true, mainView ) );
    SW_EXPECT_FALSE( FramePassRecorder::canGenerateCommandsOnGPU( false, true, mainView ) );
    SW_EXPECT_FALSE( FramePassRecorder::canGenerateCommandsOnGPU( true, false, mainView ) );
}

SW_TEST_FILE_END()
