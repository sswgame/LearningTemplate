#include "pch.h"

#include "Engine/Diagnostics/Automation/AutomationReadiness.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"
#include "Engine/Rendering/Renderer/Frame/View/TemporalJitterSequence.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestFrameViewTarget )

// 뷰의 시간 누적 기록 — 매 프레임 그리지 않는 뷰(갱신 주기를 낮춘 CCTV)는 그리는 프레임마다 기록을 버린다. 지난 뷰-투영은 몇 프레임 전인데 물체의 지난 행렬은 한 프레임 전이다.

using namespace sw;

/** @brief [FrameViewTargetTest] 이어 그리는 뷰는 첫 프레임만 기록을 버리고, 건너뛴 프레임 뒤에 그리는 프레임은 다시 버린다 */
SW_TEST_CASE( FrameViewTargetTest, SkippedFrameResetsHistory )
{
    FrameViewTarget view;
    view._listAttachmentHistory.emplace_back()._attachment = hashed_string( "TAAColor" );
    FrameViewHistory& taaHistory                           = *view.findAttachmentHistory( hashed_string( "TAAColor" ) );
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._bHistoryReset == SW_TRUE ); // 처음 그린다
    taaHistory.markWritten();
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._bHistoryReset == SW_FALSE );
    SW_EXPECT_FALSE( taaHistory.isReset() );

    view.markFrameSkipped(); // 10 Hz 뷰 — 다음 몇 프레임은 그리지 않는다
    view.markFrameSkipped();
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._bHistoryReset == SW_TRUE );
    SW_EXPECT_TRUE( taaHistory.isReset() );

    view.beginViewHistory(); // 다시 이어 그리면 기록을 쓴다
    SW_EXPECT_TRUE( view._bHistoryReset == SW_FALSE );
}

/**
 * @brief [FrameViewTargetTest] 사진 앞 정착은 한 번 건너뛰고 다시 매 프레임 그리는 뷰는 기다리고, 그릴 때마다 건너뛴 프레임 뒤인 뷰(갱신 주기를 낮춘 CCTV)는 기다리지 않는다
 * @details 갱신 주기를 낮춘 뷰는 그릴 때마다 기록을 버려 정지 프레임이 늘 0 이다. 기다리면 정착이 서지 않는다.
 *          변이: 건너뛴 프레임 뒤를 한 번만 보고 빼면 둘째 단언(렌더 텍스처를 한 프레임 기다린 뷰)이 진다. 빼지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( FrameViewTargetTest, IntermittentViewIsNotWaitedFor )
{
    FrameViewTarget view;
    view._bRenderThisFrame                                 = SW_TRUE;
    view._listAttachmentHistory.emplace_back()._attachment = hashed_string( "TAAColor" );
    FrameViewHistory& taaHistory                           = *view.findAttachmentHistory( hashed_string( "TAAColor" ) );
    view.beginViewHistory();
    taaHistory.markWritten();
    SW_EXPECT_TRUE( view.hasTemporalAccumulation() ); // 처음 그린 프레임(정지 프레임 0 — 기다린다)

    view.markFrameSkipped(); // 렌더 텍스처를 한 프레임 기다렸다
    view.beginViewHistory();
    taaHistory.markWritten();
    SW_EXPECT_TRUE( view.hasTemporalAccumulation() );
    view.beginViewHistory();
    taaHistory.markWritten();
    SW_EXPECT_TRUE( view.hasTemporalAccumulation() );

    view.markFrameSkipped(); // 이제부터 두 프레임에 한 번 그린다
    view.beginViewHistory();
    taaHistory.markWritten();
    view.markFrameSkipped();
    view.beginViewHistory();
    taaHistory.markWritten();
    SW_EXPECT_FALSE( view.hasTemporalAccumulation() );
}

/** @brief [FrameViewTargetTest] 볼륨 구름 기록은 지난 프레임이 구름을 그렸을 때만 잇는다 — 다시 켠 첫 프레임 · 건너뛴 프레임 뒤는 버린다 */
SW_TEST_CASE( FrameViewTargetTest, SkyCloudHistoryResetsWhenCloudsDidNotRun )
{
    FrameViewTarget view;
    view._listAttachmentHistory.emplace_back()._attachment = hashed_string( "SkyCloudColor" );
    FrameViewHistory& cloudHistory                         = *view.findAttachmentHistory( hashed_string( "SkyCloudColor" ) );
    view.beginViewHistory();
    SW_EXPECT_TRUE( cloudHistory.isReset() ); // 처음 그린다
    cloudHistory.markWritten();
    view.beginViewHistory();
    SW_EXPECT_FALSE( cloudHistory.isReset() ); // 이번 프레임은 구름이 없다(쓰지 않는다)
    view.beginViewHistory();
    SW_EXPECT_TRUE( cloudHistory.isReset() );
    cloudHistory.markWritten();
    view.markFrameSkipped();
    view.beginViewHistory();
    SW_EXPECT_TRUE( cloudHistory.isReset() );
}

/**
 * @brief [FrameViewTargetTest] 볼륨 구름의 시간 표본은 렌더러의 지터 위상에서 얻는다 — 늦게 생긴 추가 뷰도 주 시점과 같은 표본을 쓰고, 정착은 두 뷰가 함께 바퀴 처음에 닿을 때 선다
 * @details TAA 없이 구름 기록만 쌓는 주 시점(Forward)이다. 프레임 흐름은 `FrameRenderer` 를 따른다: 프레임마다 `advanceFrame`, 셋업의 `beginViewHistory` · 쓰기 표시,
 *          주 시점의 `hasRestartedAttachmentHistory` 면 `restart`, 패스는 `computeHistorySample( getSampleIndex )`, 정착은 `getConvergenceSample` 처럼 두 뷰를 더한다.
 *          앞 씬이 흘린 프레임(kPreviousSceneFrames)이 있어도 같은 프레임에 서야 한다.
 *          변이: 주 시점의 원점 옮기기를 TAA 기록에만 두면 위상이 앞 씬 프레임 수를 따라가 서는 프레임이 24 가 아니다. 표본 번호를 기록마다 세면 추가 뷰의 표본이 주 시점과 다르다.
 */
SW_TEST_CASE( FrameViewTargetTest, LateViewCloudSampleFollowsTheRendererPhase )
{
    constexpr uint32       kMinStillFrames      = 16;
    constexpr uint32       kExtraViewFrame      = 5;
    constexpr uint32       kPreviousSceneFrames = 3;
    TemporalJitterSequence jitter;
    for ( uint32 frame = 0; frame < kPreviousSceneFrames; ++frame )
    {
        jitter.advanceFrame();
    }
    const hashed_string cloud( "SkyCloudColor" );
    FrameViewTarget     mainView;
    FrameViewTarget     extraView;
    mainView._listAttachmentHistory.emplace_back()._attachment  = cloud;
    extraView._listAttachmentHistory.emplace_back()._attachment = cloud;
    extraView._bRenderThisFrame                                 = SW_TRUE;
    uint32 readyFrame                                           = 0;
    for ( uint32 frame = 0; frame < 64u && readyFrame == 0; ++frame )
    {
        jitter.advanceFrame();
        const bool bExtra = frame >= kExtraViewFrame;
        mainView.beginViewHistory();
        mainView.findAttachmentHistory( cloud )->markWritten();
        if ( bExtra )
        {
            extraView.beginViewHistory();
            extraView.findAttachmentHistory( cloud )->markWritten();
        }
        if ( mainView.hasRestartedAttachmentHistory() )
            jitter.restart();
        mainView._cameraStillFrameCount = RenderConvergenceSample::advanceStillFrames( mainView._cameraStillFrameCount, mainView.hasRestartedAttachmentHistory(), true, false );
        RenderConvergenceSample sample{};
        sample.addTemporalView( mainView._cameraStillFrameCount, jitter.getNextSampleIndex( mainView.computeTemporalJitterPhaseCount() ) );
        if ( bExtra )
        {
            const float3 mainSample  = TemporalJitterSequence::computeHistorySample( jitter.getSampleIndex( mainView.computeTemporalJitterPhaseCount() ) );
            const float3 extraSample = TemporalJitterSequence::computeHistorySample( jitter.getSampleIndex( extraView.computeTemporalJitterPhaseCount() ) );
            SW_EXPECT_NEAR( mainSample._x, extraSample._x, 0.0f );
            SW_EXPECT_NEAR( mainSample._y, extraSample._y, 0.0f );
            SW_EXPECT_NEAR( mainSample._z, extraSample._z, 0.0f );
            extraView._cameraStillFrameCount = RenderConvergenceSample::advanceStillFrames( extraView._cameraStillFrameCount, extraView.hasRestartedAttachmentHistory(), true, false );
            SW_EXPECT_TRUE( extraView.hasTemporalAccumulation() );
            sample.addTemporalView( extraView._cameraStillFrameCount, jitter.getNextSampleIndex( extraView.computeTemporalJitterPhaseCount() ) );
        }
        if ( sample._cameraStillFrameCount >= kMinStillFrames && sample._temporalJitterPhase == 0 ) // 개발 도구의 정착 조건 `RenderTemporalAccumulation` 과 같은 판정이다
            readyFrame = frame;
    }
    SW_EXPECT_EQUAL( 24u, readyFrame );
    SW_EXPECT_EQUAL( 0u, jitter.getNextSampleIndex( extraView.computeTemporalJitterPhaseCount() ) ); // 다음 프레임(사진)이 두 뷰 모두 표본 0 이다
}

/** @brief [FrameViewTargetTest] 쉰 프레임 뒤에도 잇는 기록(자동 노출)은 컷 · 새 텍스처에서만 버리고, 번갈아 쓰는 두 칸은 쓴 프레임마다 바뀐다 */
SW_TEST_CASE( FrameViewTargetTest, KeptHistoryAlternatesAndSurvivesIdleFrames )
{
    FrameViewTarget view;
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._exposure._history.isReset() ); // 쓴 적이 없다
    const RHITextureSlot* pFirst = &view._exposure._history.getCurrent();
    view._exposure._history.markWritten();
    SW_EXPECT_TRUE( &view._exposure._history.getCurrent() != pFirst );
    SW_EXPECT_TRUE( &view._exposure._history.getPrevious() == pFirst );

    view.beginViewHistory(); // 재지 않은 프레임
    view.beginViewHistory();
    SW_EXPECT_FALSE( view._exposure._history.isReset() );
    SW_EXPECT_FALSE( view._exposure._history.isWritten() );
    view._settings._bCut = SW_TRUE;
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._exposure._history.isReset() );

    view._settings._bCut = SW_FALSE;
    view._exposure._history.markWritten();
    view._exposure._history.release( nullptr ); // 텍스처를 다시 만든다 — 새 텍스처의 값은 읽지 않는다
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._exposure._history.isReset() );
}

/**
 * @brief [FrameViewTargetTest] 컷이 든 프레임은 뷰 기록과 기록 첨부(XML 이 더한 것도)를 모두 버리고, 다음 프레임부터 다시 잇는다
 * @details 변이: `beginViewHistory` 가 기록 첨부에 뷰의 버림을 넘기지 않으면 지난 프레임에 쓴 첨부가 컷 프레임에 지난 그림을 읽어 둘째 단언이 진다.
 */
SW_TEST_CASE( FrameViewTargetTest, CutResetsHistory )
{
    FrameViewTarget view;
    view._listAttachmentHistory.emplace_back()._attachment = hashed_string( "TrailColor" );
    FrameViewHistory& trailHistory                         = *view.findAttachmentHistory( hashed_string( "TrailColor" ) );
    view.beginViewHistory();
    trailHistory.markWritten();
    view._settings._bCut = SW_TRUE;
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._bHistoryReset == SW_TRUE );
    SW_EXPECT_TRUE( trailHistory.isReset() );
    trailHistory.markWritten();
    view._settings._bCut = SW_FALSE;
    view.beginViewHistory();
    SW_EXPECT_FALSE( trailHistory.isReset() );
}

/**
 * @brief [FrameViewTargetTest] 렌더 정착 사진의 프레임(`RenderViewSettings::_bInstantExposure`)은 노출 기록만 버리고 TAA 기록은 잇는다
 * @details 사진 노출이 그 프레임의 측정값이어야 앞서 적응해 온 길(에셋 도착 시점)이 사진에 남지 않는다. TAA 를 버리면 사진이 지터 한 장이 된다.
 *          변이: `beginViewHistory` 가 노출 기록에 이 표시를 넘기지 않으면 첫 단언이 지고, 뷰 전체를 버리면 둘째 · 셋째 단언이 진다.
 */
SW_TEST_CASE( FrameViewTargetTest, InstantExposureResetsOnlyExposureHistory )
{
    FrameViewTarget view;
    view._listAttachmentHistory.emplace_back()._attachment = hashed_string( "TAAColor" );
    FrameViewHistory& taaHistory                           = *view.findAttachmentHistory( hashed_string( "TAAColor" ) );
    view.beginViewHistory();
    taaHistory.markWritten();
    view._exposure._history.markWritten();
    view._settings._bInstantExposure = SW_TRUE;
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._exposure._history.isReset() );
    SW_EXPECT_TRUE( view._bHistoryReset == SW_FALSE );
    SW_EXPECT_FALSE( taaHistory.isReset() );

    view._exposure._history.markWritten();
    view._settings._bInstantExposure = SW_FALSE;
    view.beginViewHistory();
    SW_EXPECT_FALSE( view._exposure._history.isReset() );
}

/**
 * @brief [FrameViewTargetTest] 되읽은 노출 적응 차는 노출 기록을 버리면(컷 · 즉시 노출) 다시 잴 때까지 값이 없고, 기록을 잇는 프레임에는 남는다
 * @details 변이: 버릴 때 값을 남기면 컷 뒤의 `<WaitUntil watch="Render.ExposureAdaptation" atMost>` 가 버리기 전 값으로 바로 참이 된다.
 */
SW_TEST_CASE( FrameViewTargetTest, ExposureAdaptationHasNoValueAfterAHistoryReset )
{
    FrameViewTarget view;
    view.beginViewHistory();
    SW_EXPECT_FALSE( view._exposure._adaptationEv.has_value() ); // 아직 잰 적이 없다
    view._exposure._history.markWritten();
    view._exposure._adaptationEv = 0.0f; // 되읽었다
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._exposure._adaptationEv.has_value() );

    view._exposure._history.markWritten();
    view._settings._bCut = SW_TRUE;
    view.beginViewHistory();
    SW_EXPECT_FALSE( view._exposure._adaptationEv.has_value() );

    view._exposure._history.markWritten();
    view._settings._bCut             = SW_FALSE;
    view._exposure._adaptationEv     = 0.0f;
    view._settings._bInstantExposure = SW_TRUE; // 렌더 정착 사진의 패킷은 노출 기록만 버린다
    view.beginViewHistory();
    SW_EXPECT_FALSE( view._exposure._adaptationEv.has_value() );
}

/**
 * @brief [FrameViewTargetTest] 새로 세운 뷰 대상(시나리오 시작 프레임의 `FrameRenderer::resetViewTargets`)은 첫 프레임에 기록이 없고 정지 프레임도 0 부터 센다
 * @details 시작 전 프레임 수가 실행마다 달라도 사진이 같으려면 시작 프레임의 뷰 상태가 늘 같아야 한다. 변이: 새 뷰 대상의 `_bHasHistory` 를 세우면 첫 단언이 진다.
 */
SW_TEST_CASE( FrameViewTargetTest, FreshViewTargetStartsWithoutHistory )
{
    FrameViewTarget view;
    view._listAttachmentHistory.emplace_back()._attachment = hashed_string( "TrailColor" );
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._bHistoryReset == SW_TRUE );
    SW_EXPECT_TRUE( view.findAttachmentHistory( hashed_string( "TrailColor" ) )->isReset() );
    SW_EXPECT_TRUE( view._exposure._history.isReset() );
    SW_EXPECT_EQUAL( 0u, view._stillFrameCount );
    SW_EXPECT_EQUAL( 0u, view._cameraStillFrameCount );
}

/**
 * @brief [FrameViewTargetTest] 지난 기록은 버리지 않는 프레임이고 텍스처가 있을 때만 읽는다 — 텍스처 없이 쓰기 표시만 받은 기록은 버리지 않아도 읽지 않는다
 * @details 시간 누적 패스(볼륨 구름 · 볼륨 안개 · 이름 바인딩 패스)가 모두 `isReadable` 하나로 묻는다. 변이: `isReadable` 에서 `isValid` 를 빼면 둘째 단언이 진다.
 */
SW_TEST_CASE( FrameViewTargetTest, HistoryWithoutTextureIsNotReadable )
{
    FrameViewHistory history{ FrameViewHistoryLayout::Copy, FrameViewHistoryIdleRule::Discard };
    history.beginFrame( false );
    history.markWritten();
    history.beginFrame( false );
    SW_EXPECT_FALSE( history.isReset() );
    SW_EXPECT_FALSE( history.isReadable() ); // 텍스처가 없다

    test::FakeRHIDevice device;
    device._nextTexture       = 1;
    const RHITextureDesc desc = RHITextureDesc::makeColorTarget( 16, 16, RHIFormat::R16G16B16A16_FLOAT );
    SW_REQUIRE_TRUE( history.ensure( device, desc, "History" ) );
    SW_EXPECT_FALSE( history.isReadable() ); // 새 텍스처는 내용이 없어 이번 프레임은 버린다
    history.markWritten();
    history.beginFrame( false );
    SW_EXPECT_TRUE( history.isReadable() );
    history.beginFrame( true ); // 컷
    SW_EXPECT_FALSE( history.isReadable() );
    history.release( &device );
}

/**
 * @brief [FrameViewTargetTest] 기록은 첨부 이름으로 찾고, 하나라도 쌓이면 시간 누적이다 — 패스 종류를 보지 않으므로 XML 이 더한 기록 첨부도 같은 길이다
 * @details 변이: 시간 누적 판정이 첫 칸만 보면 둘째 칸(사용자 기록)만 쌓인 프레임에서 마지막 단언이 진다.
 */
SW_TEST_CASE( FrameViewTargetTest, AttachmentHistoriesAreFoundByName )
{
    FrameViewTarget view;
    view._listAttachmentHistory.emplace_back()._attachment = hashed_string( "TAAColor" );
    view._listAttachmentHistory.emplace_back()._attachment = hashed_string( "UserTrail" );
    SW_EXPECT_TRUE( view.findAttachmentHistory( hashed_string( "SceneColor" ) ) == nullptr );
    SW_EXPECT_FALSE( view.hasWrittenAttachmentHistory() );
    view.findAttachmentHistory( hashed_string( "UserTrail" ) )->markWritten();
    SW_EXPECT_TRUE( view.hasWrittenAttachmentHistory() );
}

/**
 * @brief [FrameViewTargetTest] 그리라는 요청을 받고 그리지 못한 뷰(렌더 텍스처 대기)는 다음 주기까지 요청이 없어도 밀린 채 남고, 한 번 그리면 풀린다
 * @details 사진 앞 정착(`RenderExtraViewDraw`)이 이것을 기다린다. 변이: 요청이 없는 프레임에 밀림을 지우면 둘째 단언이 진다(사진에 버리기 전 그림이 남는다).
 */
SW_TEST_CASE( FrameViewTargetTest, FailedDrawRequestStaysPendingUntilDrawn )
{
    FrameViewTarget view;
    view.acceptDrawRequest( SW_TRUE ); // 갱신 주기가 됐다 — 렌더 텍스처가 아직 없어 그리지 못한다
    view._bRenderThisFrame = SW_FALSE;
    SW_EXPECT_TRUE( view.isDrawPending() );
    view.acceptDrawRequest( SW_FALSE ); // 다음 주기 전 — 요청이 없다
    view._bRenderThisFrame = SW_FALSE;
    SW_EXPECT_TRUE( view.isDrawPending() );
    view.acceptDrawRequest( SW_TRUE );
    view._bRenderThisFrame = SW_TRUE; // 이번에는 그렸다
    SW_EXPECT_FALSE( view.isDrawPending() );
    view.acceptDrawRequest( SW_FALSE );
    view._bRenderThisFrame = SW_FALSE;
    SW_EXPECT_FALSE( view.isDrawPending() );

    FrameViewTarget hidden; // 보이지 않아 요청을 받은 적이 없는 뷰는 기다리지 않는다
    hidden.acceptDrawRequest( SW_FALSE );
    SW_EXPECT_FALSE( hidden.isDrawPending() );
}

SW_TEST_FILE_END()
