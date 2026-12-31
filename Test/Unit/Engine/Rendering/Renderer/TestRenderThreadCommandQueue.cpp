// RenderThreadCommandQueueTest: 렌더 스레드를 멈추면 맡긴 명령(`enqueueCommand`)을 버려, 명령이 잡은 객체가 렌더 스레드보다 오래 남지 않는다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Renderer/RenderThread.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Renderer/RenderThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestRenderThreadCommandQueue )

using namespace sw;

/**
 * @brief [RenderThreadCommandQueueTest] 멈춘 렌더 스레드는 맡긴 명령과 그 캡처를 놓는다
 * @details 변이: `stop` 이 큐를 비우지 않으면 캡처한 토큰의 참조가 남아 use_count 가 2 다. 그 명령은 다음 시작에 이미 내려간 서브시스템의 `this` 로 돈다.
 */
SW_TEST_CASE( RenderThreadCommandQueueTest, StopDropsQueuedCommands )
{
    const shared_ptr<int32> pToken = make_shared<int32>( 0 );
    RenderThread            renderThread;
    renderThread.enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pToken]( IRHIDevice& ) { ++*pToken; } ) );
    SW_REQUIRE_TRUE( pToken.use_count() == 2 );

    renderThread.stop();
    SW_EXPECT_TRUE( pToken.use_count() == 1 );
    SW_EXPECT_TRUE( *pToken == 0 );
}

/**
 * @brief [RenderThreadCommandQueueTest] `flushCommands` 는 패킷 없이도 맡긴 명령을 맡긴 차례로 렌더 스레드에서 끝내고 돌아온다. 붙은 장치가 없으면 아무것도 하지 않는다
 * @details 에디터 렌더러가 내려가기 전에 부른다 — 남은 명령이 내린 DLL 의 코드와 부순 스왑체인을 다음 패킷에서 만지지 않게 한다.
 */
SW_TEST_CASE( RenderThreadCommandQueueTest, FlushRunsQueuedCommandsWithoutAPacket )
{
    test::FakeRHIDevice device;
    RenderThread        renderThread;
    vector<int32>       listOrder;
    thread::id          runner{};
    renderThread.flushCommands(); // 붙은 장치가 없다

    SW_REQUIRE_TRUE( RenderThreadTestAccess::start( renderThread, RenderThread::Bindings{ &device, nullptr, nullptr } ) );
    renderThread.enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [&listOrder]( IRHIDevice& ) { listOrder.push_back( 1 ); } ) );
    renderThread.enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [&listOrder, &runner]( IRHIDevice& )
    {
        listOrder.push_back( 2 );
        runner = ThreadUtil::getCurrentThreadID();
    } ) );
    renderThread.flushCommands();
    SW_REQUIRE_EQUAL( size_t( 2 ), listOrder.size() );
    SW_EXPECT_EQUAL( 1, listOrder[0] );
    SW_EXPECT_EQUAL( 2, listOrder[1] );
    SW_EXPECT_TRUE( runner != ThreadUtil::getCurrentThreadID() );
    renderThread.flushCommands(); // 다 비웠다 — 다시 실행하지 않는다
    SW_EXPECT_EQUAL( size_t( 2 ), listOrder.size() );
    renderThread.stop();
}

SW_TEST_FILE_END()
