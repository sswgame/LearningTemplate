// CanvasQuadBufferTest: 내용 번호가 바뀐 목록의 구간만 다시 올린다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Renderer/Canvas/CanvasQuadBuffer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestCanvasQuadBuffer )

using namespace sw;

/**
 * @brief [CanvasQuadBufferTest] 바뀐 구간(내용 번호 · 자리 · 수)만 올리고, 새 버퍼 · 못 올린 구간 · 내용 번호를 모르는(0) 구간은 다시 올린다
 * @details 변이: 서명을 목록 하나로 합치기, 자리 비교 · 수 비교 · 새 버퍼에서 구간 기록 지우기 · `Busy` 때 서명 0 가운데 하나를 빼면 갱신 수가 달라진다.
 *          가짜 장치는 `Busy` 로 거절한 호출도 센다.
 */
SW_TEST_CASE( CanvasQuadBufferTest, UploadsOnlyTheChangedList )
{
    const auto makeList = []( size_t quadCount )
    {
        shared_ptr<CanvasDrawList> pList = sw::make_shared<CanvasDrawList>();
        pList->_listQuad.resize( quadCount );
        return pList;
    };
    CanvasFrameData frame;
    frame._pMainOutput        = makeList( 2 );
    frame._contentRevision    = 1;
    frame._pDevOverlay        = makeList( 1 );
    frame._devOverlayRevision = 1;
    CanvasTargetDrawList target{};
    target._targetPath      = hashed_string( "rendertarget/test" );
    target._pList           = makeList( 2 );
    target._contentRevision = 1;
    frame._listTarget.push_back( target );

    test::FakeRHIDevice device;
    CanvasQuadBuffer    buffer;
    const auto          upload = [&]
    {
        const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );
        buffer.upload( phase, frame, false );
    };
    upload();
    SW_EXPECT_EQUAL( 3u, device._bufferUpdateCount );
    upload();
    SW_EXPECT_EQUAL( 3u, device._bufferUpdateCount );
    frame._contentRevision = 2;
    upload();
    SW_EXPECT_EQUAL( 4u, device._bufferUpdateCount );

    // 주 출력 수를 줄이면 겹치기 · 대상은 번호가 같아도 자리가 당겨져 셋 다 올린다(늘리면 버퍼를 다시 만들어 자리 비교가 가려진다)
    frame._pMainOutput     = makeList( 1 );
    frame._contentRevision = 3;
    upload();
    SW_EXPECT_EQUAL( 7u, device._bufferUpdateCount );
    // 마지막 대상의 수만 줄이면 그 구간 하나
    frame._listTarget[0]._pList = makeList( 1 );
    upload();
    SW_EXPECT_EQUAL( 8u, device._bufferUpdateCount );
    // 용량을 넘기면 새 버퍼라 번호 · 자리가 같은 주 출력 · 겹치기도 올린다
    frame._listTarget[0]._pList = makeList( 8 );
    upload();
    SW_EXPECT_EQUAL( 11u, device._bufferUpdateCount );
    // `Busy` 로 못 올린 구간은 같은 번호로 다시 불러도 올린다
    device._bufferUpdateResult = RHISubmitResult::Busy;
    frame._contentRevision     = 4;
    upload();
    SW_EXPECT_EQUAL( 12u, device._bufferUpdateCount );
    device._bufferUpdateResult = RHISubmitResult::Accepted;
    upload();
    upload();
    SW_EXPECT_EQUAL( 13u, device._bufferUpdateCount );

    frame._devOverlayRevision = 0;
    upload();
    upload();
    SW_EXPECT_EQUAL( 15u, device._bufferUpdateCount );
    buffer.release( &device );
}

SW_TEST_FILE_END()
