#include "pch.h"

#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/RenderThread.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/RenderThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestRenderFramePacketDeltas )

// 패킷 차분 — 렌더 스레드는 패킷을 받는 즉시 차분 묶음(`RenderFramePacketDeltas`)을 통째로 옮겨 쌓는다(`RenderThread::executePacket` 첫 줄).
// 그리지 않고 끝난 패킷의 차분도 대기 묶음에 남아 다음 패킷의 것과 이어진다. 칸을 더하고 옮기기를 빠뜨리면 크기 검사(static_assert)가 컴파일에서 멈춘다(nogpu).

using namespace sw;

/**
 * @brief [RenderFramePacketDeltasTest] 그리지 않은 패킷의 차분은 대기 묶음에 남아 다음 패킷의 차분과 순서대로 이어지고, 옮긴 패킷의 차분은 비어 다시 쓰여도 두 번 받지 않는다
 * @details 변이: `appendFrom` 이 칸 하나(사라진 씬 키 · 글리프 업로드)를 빠뜨리면 그 칸의 개수 단언이 진다. 옮긴 뒤 원본을 비우지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderFramePacketDeltasTest, DeltasMoveWholeAndSurviveUndrawnPackets )
{
    RenderFramePacketDeltas pending;

    RenderFramePacket first; // 그리지 않고 끝나는 패킷(시점 없음)
    first._deltas._listRetiredSceneKey.push_back( SceneKey::makePreview( 7u ) );
    first._deltas._listAtlasUpload.emplace_back()._sequence = 1;
    pending.appendFrom( first._deltas );
    SW_EXPECT_TRUE( first._deltas._listRetiredSceneKey.empty() );
    SW_EXPECT_TRUE( first._deltas._listAtlasUpload.empty() );

    RenderFramePacket second;
    second._deltas._listRetiredSceneKey.push_back( SceneKey::makePreview( 9u ) );
    second._deltas._listAtlasUpload.emplace_back()._sequence = 2;
    pending.appendFrom( second._deltas );

    SW_REQUIRE_EQUAL( size_t{ 2 }, pending._listRetiredSceneKey.size() );
    SW_EXPECT_EQUAL( 7u, pending._listRetiredSceneKey[0].getPreviewKey() );
    SW_EXPECT_EQUAL( 9u, pending._listRetiredSceneKey[1].getPreviewKey() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pending._listAtlasUpload.size() );
    SW_EXPECT_EQUAL( uint64{ 1 }, pending._listAtlasUpload[0]._sequence ); // 묶음 번호 순서가 남는다(거울이 이어진 묶음으로 받는다)
    SW_EXPECT_EQUAL( uint64{ 2 }, pending._listAtlasUpload[1]._sequence );

    pending.appendFrom( first._deltas ); // 이미 옮긴 패킷을 다시 받아도 늘지 않는다
    SW_EXPECT_EQUAL( size_t{ 2 }, pending._listRetiredSceneKey.size() );
}

/**
 * @brief [RenderFramePacketDeltasTest] 그리지 못하고 끝난 패킷의 사진도 처리 수를 올린다 — 장치 없는 렌더 스레드의 실행 · 제출 전에 다시 채운 패킷
 * @details 출구마다 손으로 알리던 때는 이 두 길이 알리지 않아 시나리오 `<Screenshot>` 이 시간 초과까지 기다렸다. 지금은 사진이 끝 알림 의무(`PacketScreenshotClaim`)라 어느 출구든 알린다.
 */
SW_TEST_CASE( RenderFramePacketDeltasTest, UndrawnPacketScreenshotStillCompletes )
{
    SW_EXPECT_LOG( "PacketScreenshotClaim.NotWritten" );
    ScreenshotRequestQueueSubsystem queue;
    const AbsolutePath              shotPath = test::TestRunner::makeScratchPath( "undrawn.png" );

    RenderThread      unbound; // 장치가 붙지 않았다 — `executePacket` 이 그리기 전에 나간다
    RenderFramePacket packet;
    packet._bValid = SW_TRUE;
    SW_REQUIRE_TRUE( queue.requestForNextPacket( PacketScreenshotRequest{ shotPath, PacketScreenshotExposure::AsDrawn } ) );
    packet._screenshot = queue.takeForPacket();
    RenderThreadTestAccess::executeInline( unbound, packet );
    SW_EXPECT_EQUAL( 1u, queue.getCompletedPacketCount() );

    SW_REQUIRE_TRUE( queue.requestForNextPacket( PacketScreenshotRequest{ shotPath, PacketScreenshotExposure::AsDrawn } ) );
    packet._screenshot = queue.takeForPacket(); // 제출하지 못한 채(장치 없는 submit) 다음 프레임이 패킷을 다시 채운다
    packet.resetForFrame();
    SW_EXPECT_EQUAL( 2u, queue.getCompletedPacketCount() );
}

SW_TEST_FILE_END()
