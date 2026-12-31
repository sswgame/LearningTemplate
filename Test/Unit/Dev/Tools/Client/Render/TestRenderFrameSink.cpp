/**
 * @file TestRenderFrameSink.cpp
 * @brief 렌더러의 개발 창구 둘(`DevCallTable::_renderFrame` · `IRenderFrameValidator`)에 개발 도구의 구현이 걸려 있고, 프레임 기록이 켠 것만 렌더러에 시키는지 확인하는 테스트입니다(GPU 없음).
 */
#include "pch.h"

#include "Dev/Tools/Client/Render/GPUPixelInspectorSubsystem.h"
#include "Dev/Tools/Client/Render/RenderDebugRegistrySubsystem.h"
#include "Dev/Tools/Client/Render/RenderTargetRegistrySubsystem.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameSink.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameValidator.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRenderFrameSink )

using namespace sw;

/** @brief [RenderFrameSinkTest] 개발 도구가 프레임 기록과 렌더 검사를 걸었다. 변이: 어느 쪽이든 등록 줄을 빼면 빈다 */
SW_TEST_CASE( RenderFrameSinkTest, DevToolsBindTheRendererTargets )
{
    SW_EXPECT_NOT_NULL( DevCallTable::s_table._renderFrame.get() );
    SW_EXPECT_TRUE( IRenderFrameValidator::create() != nullptr );
}

/** @brief [RenderFrameSinkTest] 드로우 기록은 프레임 디버거나 통계를 켠 프레임만 청한다. 변이: 늘 켜면 렌더러가 드로우마다 구현을 부른다 */
SW_TEST_CASE( RenderFrameSinkTest, DrawRecordingFollowsTheFrameDebugger )
{
    RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
    SW_REQUIRE_NOT_NULL( pRegistry );
    const RenderGraph viewGraph;
    const RenderGraph frameGraph;
    pRegistry->resetToolState();
    // 다른 케이스가 원한 통계가 남았으면 그 프레임 수만큼 지나야 꺼진다.
    for ( uint32 frame = 0; frame < RenderDebugRegistrySubsystem::kStatsWantedFrames; ++frame )
    {
        RenderFrameDevSettings settings{};
        SW_DEV_CALL( _renderFrame, onGraphsReady( viewGraph, frameGraph, settings ) );
        SW_DEV_CALL( _renderFrame, onFrameEnd() );
    }
    RenderFrameDevSettings idleSettings{};
    SW_DEV_CALL( _renderFrame, onGraphsReady( viewGraph, frameGraph, idleSettings ) );
    SW_EXPECT_TRUE( idleSettings._bRecordDraws == SW_FALSE );
    SW_DEV_CALL( _renderFrame, onFrameEnd() );

    FrameDebuggerSettings debugger{};
    debugger._bEnabled = SW_TRUE;
    pRegistry->setFrameDebugger( debugger );
    RenderFrameDevSettings recordingSettings{};
    SW_DEV_CALL( _renderFrame, onGraphsReady( viewGraph, frameGraph, recordingSettings ) );
    SW_EXPECT_TRUE( recordingSettings._bRecordDraws != SW_FALSE );
    SW_DEV_CALL( _renderFrame, onFrameEnd() );
    pRegistry->resetToolState();
}

/** @brief [RenderFrameSinkTest] 멈춤 지점 뒤의 드로우 묶음은 내지 말라고 답한다. 변이: 답을 out 인자에 쓰지 않으면 프레임 디버거가 멈추지 않는다 */
SW_TEST_CASE( RenderFrameSinkTest, DrawPastTheStopIsNotIssued )
{
    RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
    SW_REQUIRE_NOT_NULL( pRegistry );
    const hashed_string   prepass( "DepthPrepass" );
    const hashed_string   gbuffer( "GBuffer" );
    FrameDebuggerSettings debugger{};
    debugger._stopPass = "DepthPrepass";
    debugger._bEnabled = SW_TRUE;
    pRegistry->setFrameDebugger( debugger );
    pRegistry->beginFrame( { prepass, gbuffer } );

    const GPUScene             scene;
    const GPUMeshBatchPSO      pso{};
    const vector<GPUMeshBatch> listBatch( 2 );
    bool                       bIssueDraw = true;
    SW_DEV_CALL( _renderFrame, onDrawGroup( RenderDrawGroupParams{ scene, gbuffer, pso, listBatch, DrawGroupBreak::None }, bIssueDraw ) );
    SW_EXPECT_FALSE( bIssueDraw );
    pRegistry->endFrame();
    pRegistry->resetToolState();
}

/** @brief [RenderFrameSinkTest] 고른 픽셀과 보여 줄 첨부가 프레임 앞에서 렌더러의 값으로 간다. 고르지 않았으면 기본값 그대로다 */
SW_TEST_CASE( RenderFrameSinkTest, PixelInspectorChoicesReachTheFrame )
{
    GPUPixelInspectorSubsystem* const pInspector = engine::EngineScopeUtil::findSubsystem<GPUPixelInspectorSubsystem>();
    SW_REQUIRE_NOT_NULL( pInspector );
    pInspector->selectThread( 5u );
    pInspector->setVisualizedAttachment( "SceneDepth" );
    RenderFrameDevSettings settings{};
    SW_DEV_CALL( _renderFrame, onFrameBegin( settings ) );
    SW_EXPECT_EQUAL( 5u, settings._messageSelection._thread );
    SW_EXPECT_TRUE( settings._visualizedAttachment == hashed_string( "SceneDepth" ) );

    pInspector->clearSelection();
    pInspector->setVisualizedAttachment( "" );
    RenderFrameDevSettings defaultSettings{};
    SW_DEV_CALL( _renderFrame, onFrameBegin( defaultSettings ) );
    SW_EXPECT_EQUAL( SW_GPU_MESSAGE_NO_COORD, defaultSettings._messageSelection._thread );
    SW_EXPECT_TRUE( defaultSettings._visualizedAttachment.empty() );
}

/** @brief [RenderFrameSinkTest] 창이 고른 패스가 프레임 앞에서 렌더러의 값으로 가고, 창이 알리기를 멈추면 풀린다. 변이: 풀리지 않으면 닫은 창 때문에 프레임마다 사본을 뜬다 */
SW_TEST_CASE( RenderFrameSinkTest, CapturedPassReachesTheFrameAndExpires )
{
    RenderTargetRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderTargetRegistrySubsystem>();
    SW_REQUIRE_NOT_NULL( pRegistry );
    pRegistry->setCapturedPass( "GBuffer" );
    RenderFrameDevSettings settings{};
    SW_DEV_CALL( _renderFrame, onFrameBegin( settings ) );
    SW_EXPECT_TRUE( settings._capturedPass == hashed_string( "GBuffer" ) );
    for ( uint32 frame = 0; frame < RenderTargetRegistrySubsystem::kExtractedTargetFrames; ++frame )
    {
        settings = RenderFrameDevSettings{};
        SW_DEV_CALL( _renderFrame, onFrameBegin( settings ) );
    }
    SW_EXPECT_TRUE( settings._capturedPass.empty() );
}

SW_TEST_FILE_END()
