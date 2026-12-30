/**
 * @file TestGPUPixelInspectorSubsystem.cpp
 * @brief 픽셀 검사기(`GPUPixelInspectorSubsystem`)의 선택을 한 벌로 읽는지 확인하는 테스트입니다(GPU 없음).
 */
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"

#include "Dev/Tools/Client/Render/GPUPixelInspectorSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestGPUPixelInspectorSubsystem )

using namespace sw;

/**
 * @brief [GPUPixelInspectorTest] 픽셀 검사기의 선택은 한 벌로 읽힌다. 게임 스레드가 (n, n) 을 바꿔 쓰는 동안 렌더 스레드가 읽어도 x · y 가 어긋나지 않는다
 */
SW_TEST_CASE( GPUPixelInspectorTest, PixelSelectionReadsAsOneValue )
{
    GPUPixelInspectorSubsystem inspector;
    inspector.requestPixelInspection( 3u, 4u, "" );
    inspector.selectThread( 5u );
    inspector.selectVertex( 6u );
    inspector.selectPrimitive( 7u );
    const GPUMessageSelection picked = inspector.getSelection();
    SW_EXPECT_EQUAL( 3u, picked._pixelX );
    SW_EXPECT_EQUAL( 4u, picked._pixelY );
    SW_EXPECT_EQUAL( 5u, picked._thread );
    SW_EXPECT_EQUAL( 6u, picked._vertex );
    SW_EXPECT_EQUAL( 7u, picked._primitive );

    // 위의 (3, 4) 를 그대로 두면 쓰는 스레드가 뜨기 전의 읽기가 모두 어긋남으로 세어진다. 같은 값으로 두고 첫 쓰기 뒤에 읽기 시작한다.
    inspector.requestPixelInspection( 0u, 0u, "" );
    atomic<bool> bStarted{ false };
    atomic<bool> bStop{ false };
    thread       writer( ThreadTestAccess::getKey(), "TestWorker", [&inspector, &bStarted, &bStop]()
    {
        for ( uint32 value = 0; bStop.load() == false; ++value )
        {
            inspector.requestPixelInspection( value, value, "" );
            bStarted.store( true );
        }
    } );
    while ( bStarted.load() == false )
    {
        ThreadUtil::yield();
    }
    uint32 tornCount = 0;
    for ( uint32 read = 0; read < 20000u; ++read )
    {
        const GPUMessageSelection selection = inspector.getSelection();
        tornCount += selection._pixelX != selection._pixelY ? 1u : 0u;
    }
    bStop.store( true );
    writer.join();
    SW_EXPECT_EQUAL( 0u, tornCount );

    inspector.clearSelection();
    SW_EXPECT_EQUAL( SW_GPU_MESSAGE_NO_COORD, inspector.getSelection()._thread );
}

SW_TEST_FILE_END()
