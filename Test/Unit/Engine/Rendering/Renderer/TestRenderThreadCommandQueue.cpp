// RenderThreadCommandQueueTest: 렌더 스레드를 멈추면 맡긴 명령(`enqueueCommand`)을 버려, 명령이 잡은 객체가 렌더 스레드보다 오래 남지 않는다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Renderer/RenderThread.h"

#include "Framework/TestCaseRegistration.h"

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

SW_TEST_FILE_END()
