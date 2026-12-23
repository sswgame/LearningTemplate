/**
 * @file TestCanvasQuadBuffer.cpp
 * @brief `CanvasQuadBuffer` 가 목록마다 제 자리에 올린 버퍼 내용이 이어 붙인 것과 같은지, 못 올린 프레임을 다음에 다시 내는지입니다(nogpu).
 */
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Rendering/Renderer/Canvas/CanvasQuadBuffer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/ContentRecordingRHIDevice.h"

SW_TEST_FILE_BEGIN( TestCanvasQuadBuffer )

using namespace sw;

namespace
{
    /** @brief 사각형 x 가 @p firstX 부터 1 씩 느는 목록을 만듭니다(어느 목록의 몇째인지 x 로 가른다). */
    shared_ptr<const CanvasDrawList> makeDrawList( uint32 quadCount, float32 firstX )
    {
        shared_ptr<CanvasDrawList> list = make_shared<CanvasDrawList>();
        list->_listQuad.resize( quadCount );
        for ( uint32 index = 0; index < quadCount; ++index )
        {
            list->_listQuad[index]._rect._x = firstX + static_cast<float32>( index );
        }
        return list;
    }
} // namespace

/**
 * @brief [CanvasQuadBufferTest] 앵커 · 주 출력 · 개발 겹치기 · 대상 목록이 그 차례로 빈틈없이 놓이고, 못 올린 프레임은 같은 내용 번호라도 다시 올린다
 * @details 변이: 목록의 시작 위치를 어긋나게 올리면 x 차례가 깨지고, 실패한 올림 뒤에 서명을 남기면 둘째 프레임이 비어 있다.
 */
SW_TEST_CASE( CanvasQuadBufferTest, ListsLandAtTheirBasesAndRetryAfterBusy )
{
    test::ContentRecordingRHIDevice device;
    CanvasQuadBuffer                buffer;

    CanvasFrameData frame;
    frame._listAnchor.resize( 2 );
    frame._listAnchor[0]._position._x = 1.0f;
    frame._listAnchor[1]._position._x = 2.0f;
    frame._pMainOutput                = makeDrawList( 5u, 100.0f );
    frame._pDevOverlay                = makeDrawList( 3u, 200.0f );
    frame._devOverlayRevision         = 1;
    frame._contentRevision            = 1;
    frame._listTarget.resize( 2 );
    frame._listTarget[0]._pList           = makeDrawList( 4u, 300.0f );
    frame._listTarget[0]._contentRevision = 1;
    frame._listTarget[1]._pList           = makeDrawList( 6u, 400.0f );
    frame._listTarget[1]._contentRevision = 1;

    device._bufferUpdateResult = RHISubmitResult::Busy;
    {
        const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );
        buffer.upload( phase, frame, false );
    }
    const RHIBufferHandle handle = buffer.getSlot()._buffer;
    SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), device.getContentBytes( handle ) );

    device._bufferUpdateResult = RHISubmitResult::Accepted;
    {
        const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );
        buffer.upload( phase, frame, false );
    }

    const vector<float32> listExpectedX{ 1.0f, 2.0f, 100.0f, 101.0f, 102.0f, 103.0f, 104.0f, 200.0f, 201.0f, 202.0f,
                                         300.0f, 301.0f, 302.0f, 303.0f, 400.0f, 401.0f, 402.0f, 403.0f, 404.0f, 405.0f };
    SW_REQUIRE_EQUAL( listExpectedX.size() * sizeof( CanvasQuad ), device.getContentBytes( handle ) );
    for ( size_t index = 0; index < listExpectedX.size(); ++index )
    {
        SW_EXPECT_EQUAL( listExpectedX[index], device.read<CanvasQuad>( handle, index * sizeof( CanvasQuad ) )._rect._x );
    }
    SW_EXPECT_EQUAL( 2u, buffer.getMainQuadBase() );
    SW_EXPECT_EQUAL( 7u, buffer.getDevOverlayQuadBase() );
    SW_EXPECT_EQUAL( 10u, buffer.getTargetQuadBase( 0 ) );
    SW_EXPECT_EQUAL( 14u, buffer.getTargetQuadBase( 1 ) );
    buffer.release( &device );
}

/**
 * @brief [CanvasQuadBufferTest] 첫 목록만 못 올리면 나머지는 올라가고, 다음 프레임이 같은 내용 번호라도 다시 올린다
 * @details 변이: 마지막 목록의 결과만 남기면(`bUploaded = result`) 서명이 남아 둘째 프레임에 주 출력 칸이 비어 있고, `&&` 순서를 뒤집어 건너뛰면 첫 프레임의 뒤 목록이 비어 있다.
 */
SW_TEST_CASE( CanvasQuadBufferTest, PartialBusyKeepsOtherListsAndRetries )
{
    test::ContentRecordingRHIDevice device;
    CanvasQuadBuffer                buffer;

    CanvasFrameData frame;
    frame._pMainOutput        = makeDrawList( 2u, 100.0f );
    frame._pDevOverlay        = makeDrawList( 2u, 200.0f );
    frame._devOverlayRevision = 1;
    frame._contentRevision    = 1;
    frame._listTarget.resize( 1 );
    frame._listTarget[0]._pList           = makeDrawList( 2u, 300.0f );
    frame._listTarget[0]._contentRevision = 1;

    const auto uploadAndReadX = [&device, &buffer, &frame]()
    {
        {
            const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );
            buffer.upload( phase, frame, false );
        }
        const RHIBufferHandle handle = buffer.getSlot()._buffer;
        vector<float32>       listX;
        for ( size_t offset = 0; offset < device.getContentBytes( handle ); offset += sizeof( CanvasQuad ) )
        {
            listX.push_back( device.read<CanvasQuad>( handle, offset )._rect._x );
        }
        return listX;
    };

    device._busyUpdateIndex = 0; // 주 출력 — 앵커가 없으므로 첫 갱신이다
    const vector<float32> listFirstExpected{ 0.0f, 0.0f, 200.0f, 201.0f, 300.0f, 301.0f };
    SW_EXPECT_TRUE( uploadAndReadX() == listFirstExpected );
    const vector<float32> listSecondExpected{ 100.0f, 101.0f, 200.0f, 201.0f, 300.0f, 301.0f };
    SW_EXPECT_TRUE( uploadAndReadX() == listSecondExpected );
    buffer.release( &device );
}

SW_TEST_FILE_END()
