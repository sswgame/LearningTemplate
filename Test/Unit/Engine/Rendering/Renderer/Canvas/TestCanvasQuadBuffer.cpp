// CanvasQuadBufferTest: 내용 번호가 바뀐 목록의 구간만 다시 올린다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Rendering/Renderer/Canvas/CanvasQuadBuffer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestCanvasQuadBuffer )

using namespace sw;

/**
 * @brief [CanvasQuadBufferTest] 주 출력만 바뀌면 주 출력 구간 하나만 올리고, 내용 번호를 모르는(0) 구간은 늘 올린다
 * @details 변이: 내용 서명을 목록 하나로 합치면 겹치기 · 대상까지 다시 올려 갱신 수가 는다.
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
    target._pList           = makeList( 1 );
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
    frame._devOverlayRevision = 0;
    upload();
    upload();
    SW_EXPECT_EQUAL( 6u, device._bufferUpdateCount );
    buffer.release( &device );
}

SW_TEST_FILE_END()
