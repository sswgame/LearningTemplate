#include "pch.h"

#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestScreenshotRequestQueueSubsystem )

// ScreenshotRequestQueueTest — 스크린샷 우편함: 요청은 받은 차례의 줄이고 표마다 제 결과를 읽는다. 처리하면 끝나지 않은 요청이 없다. 패킷 칸은 하나다.
// 경로는 `AbsolutePath` 라 빈 경로 요청은 형식으로 만들 수 없다(빈 칸이 "요청 없음" 이다)(nogpu).

using namespace sw;

namespace
{
    /** @struct ScreenshotRequestQueueSubsystemTestAccess @brief `ScreenshotRequestQueueSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScreenshotRequestQueueSubsystemTestAccess
    {
        static constexpr const utf8* kRequestFile = "requestFile";
        static constexpr const utf8* kRequestPNGBytes = "requestPNGBytes";
        static constexpr const utf8* kFindResult = "findResult";
        static constexpr const utf8* kTakePNGBytes = "takePNGBytes";

        static uint32                requestFile( ScreenshotRequestQueueSubsystem& self, const AbsolutePath& filePath, RHITextureHandle sourceTexture, RHIFormat sourceFormat ) { return test::ReflectedMethod<uint32( const AbsolutePath&, RHITextureHandle, RHIFormat )>::call( self, kRequestFile, filePath, sourceTexture, sourceFormat ); }
        static uint32                requestPNGBytes( ScreenshotRequestQueueSubsystem& self, string_view requestName, RHITextureHandle sourceTexture, RHIFormat sourceFormat ) { return test::ReflectedMethod<uint32( string_view, RHITextureHandle, RHIFormat )>::call( self, kRequestPNGBytes, requestName, sourceTexture, sourceFormat ); }
        static ScreenshotTicketState findResult( const ScreenshotRequestQueueSubsystem& self, uint32 ticket ) { return test::ReflectedMethod<ScreenshotTicketState( uint32 )>::call( self, kFindResult, ticket ); }
        static bool                  takePNGBytes( ScreenshotRequestQueueSubsystem& self, uint32 ticket, vector<uint8>& outPNGBytes ) { return test::ReflectedMethod<bool( uint32, vector<uint8>& )>::call( self, kTakePNGBytes, ticket, outPNGBytes ); }
    };

    /** @brief 케이스 폴더 아래 사진 경로입니다(케이스 폴더는 늘 절대 경로다). */
    AbsolutePath makeShotPath( string_view name )
    {
        return test::TestRunner::makeScratchPath( name );
    }
} // namespace

/** @brief [ScreenshotRequestQueueTest] 요청은 받은 차례로 꺼내고, 표마다 제 결과를 읽는다 — 두 쪽이 함께 요청해도 남의 결과를 제 것으로 읽지 않는다 */
SW_TEST_CASE( ScreenshotRequestQueueTest, EachTicketReadsItsOwnResult )
{
    ScreenshotRequestQueueSubsystem queue;
    SW_EXPECT_FALSE( queue.hasUnfinishedRequest() );
    const AbsolutePath first   = makeShotPath( "a.png" );
    const AbsolutePath second  = makeShotPath( "b.png" );
    const uint32       ticketA = ScreenshotRequestQueueSubsystemTestAccess::requestFile( queue, first, RHITextureHandle{}, RHIFormat::R8G8B8A8_UNORM );
    const uint32       ticketB = ScreenshotRequestQueueSubsystemTestAccess::requestFile( queue, second, RHITextureHandle{}, RHIFormat::R8G8B8A8_UNORM );
    SW_EXPECT_NOT_EQUAL( ticketA, ticketB );
    SW_EXPECT_TRUE( queue.hasUnfinishedRequest() );
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, ticketA ) == ScreenshotTicketState::Pending );

    ScreenshotRequest request;
    SW_REQUIRE_TRUE( queue.take( request ) );
    SW_EXPECT_TRUE( first == request._path ); // 덮어쓰지 않고 받은 차례다
    SW_EXPECT_EQUAL( ticketA, request._ticket );
    queue.reportCompleted( request._ticket, false );
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, ticketA ) == ScreenshotTicketState::Failed );
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, ticketB ) == ScreenshotTicketState::Pending );

    SW_REQUIRE_TRUE( queue.take( request ) );
    queue.reportCompleted( ticketB, true );
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, ticketB ) == ScreenshotTicketState::Written );
    SW_EXPECT_FALSE( queue.hasUnfinishedRequest() );
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, 0 ) == ScreenshotTicketState::Unknown );
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, ticketB + 1 ) == ScreenshotTicketState::Unknown ); // 내준 적 없는 표
}

/** @brief [ScreenshotRequestQueueTest] 줄이 차면 새 요청은 받지 않고 그 표는 곧바로 실패다 */
SW_TEST_CASE( ScreenshotRequestQueueTest, FullQueueFailsTheNewTicket )
{
    SW_EXPECT_LOG( "Screenshot.QueueFull" );
    ScreenshotRequestQueueSubsystem queue;
    const AbsolutePath              path = makeShotPath( "full.png" );
    for ( uint32 index = 0; index < ScreenshotRequestQueueSubsystem::kMaxPendingCount; ++index )
    {
        (void)ScreenshotRequestQueueSubsystemTestAccess::requestFile( queue, path, RHITextureHandle{}, RHIFormat::R8G8B8A8_UNORM );
    }
    const uint32 overflow = ScreenshotRequestQueueSubsystemTestAccess::requestFile( queue, path, RHITextureHandle{}, RHIFormat::R8G8B8A8_UNORM );
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, overflow ) == ScreenshotTicketState::Failed );
}

/** @brief [ScreenshotRequestQueueTest] 빈 경로는 요청 경로 형식(`AbsolutePath`)이 되지 못한다 — 우편함에 "요청 없음" 과 같은 빈 요청이 들어갈 길이 없다 */
SW_TEST_CASE( ScreenshotRequestQueueTest, EmptyPathCannotBecomeARequest )
{
    SW_EXPECT_FALSE( AbsolutePath::tryMake( "" ).has_value() );
    SW_EXPECT_FALSE( AbsolutePath::tryMake( "shot.png" ).has_value() ); // 작업 폴더 기준 상대 경로도 아니다
}

/** @brief [ScreenshotRequestQueueTest] 패킷 사진 칸은 하나다 — 차 있으면 다음 요청을 거절하고, 꺼내면 빈다. 맡긴 노출(렌더 정착 사진)은 의무가 그대로 나른다 */
SW_TEST_CASE( ScreenshotRequestQueueTest, PacketSlotHoldsOne )
{
    ScreenshotRequestQueueSubsystem queue;
    SW_EXPECT_TRUE( queue.isPacketSlotFree() );
    const AbsolutePath first = makeShotPath( "p.png" );
    SW_EXPECT_TRUE( queue.requestForNextPacket( PacketScreenshotRequest{ first, PacketScreenshotExposure::Instant } ) );
    SW_EXPECT_FALSE( queue.requestForNextPacket( PacketScreenshotRequest{ makeShotPath( "q.png" ), PacketScreenshotExposure::AsDrawn } ) );
    SW_EXPECT_TRUE( queue.hasUnfinishedRequest() );
    PacketScreenshotClaim claim = queue.takeForPacket();
    SW_REQUIRE_FALSE( claim.empty() );
    SW_EXPECT_TRUE( first == claim.getPath() );
    SW_EXPECT_TRUE( claim.getExposure() == PacketScreenshotExposure::Instant );
    SW_EXPECT_TRUE( queue.isPacketSlotFree() );
    SW_EXPECT_TRUE( queue.takeForPacket().empty() );
    claim.complete( true );
    SW_EXPECT_EQUAL( 1u, queue.getCompletedPacketCount() );
}

/**
 * @brief [ScreenshotRequestQueueTest] 패킷 사진 의무는 끝내지 않고 사라지거나 덮여도 한 번만 처리 수를 올린다
 * @details 그리지 않고 끝나는 렌더 스레드 출구(컨텍스트 실패 · 프레임 스트림 없음 · 장치 없는 제출)가 알림을 빠뜨리면 시나리오가 시간 초과까지 기다렸다.
 */
SW_TEST_CASE( ScreenshotRequestQueueTest, PacketClaimReportsOnEveryExit )
{
    SW_EXPECT_LOG( "PacketScreenshotClaim.NotWritten" );
    ScreenshotRequestQueueSubsystem queue;
    SW_REQUIRE_TRUE( queue.requestForNextPacket( PacketScreenshotRequest{ makeShotPath( "drop.png" ), PacketScreenshotExposure::AsDrawn } ) );
    {
        const PacketScreenshotClaim dropped = queue.takeForPacket();
    }
    SW_EXPECT_EQUAL( 1u, queue.getCompletedPacketCount() ); // 사라질 때 "쓰지 못함"

    SW_REQUIRE_TRUE( queue.requestForNextPacket( PacketScreenshotRequest{ makeShotPath( "over.png" ), PacketScreenshotExposure::AsDrawn } ) );
    PacketScreenshotClaim held = queue.takeForPacket();
    held                       = PacketScreenshotClaim{}; // 패킷을 다시 채울 때(`RenderFramePacket::resetForFrame`) 덮인다
    SW_EXPECT_EQUAL( 2u, queue.getCompletedPacketCount() );
    SW_EXPECT_TRUE( held.empty() );

    SW_REQUIRE_TRUE( queue.requestForNextPacket( PacketScreenshotRequest{ makeShotPath( "moved.png" ), PacketScreenshotExposure::AsDrawn } ) );
    PacketScreenshotClaim source = queue.takeForPacket();
    PacketScreenshotClaim target = std::move( source ); // 워커에 넘긴다 — 옮긴 쪽은 알리지 않는다
    SW_EXPECT_TRUE( source.empty() );
    SW_EXPECT_EQUAL( 2u, queue.getCompletedPacketCount() );
    target.complete( true );
    target.complete( true ); // 두 번 세지 않는다
    SW_EXPECT_EQUAL( 3u, queue.getCompletedPacketCount() );
}

/** @brief [ScreenshotRequestQueueTest] 앞 요청의 결과는 뒤 요청이 끝난 뒤에도 제 표로 읽힌다 — 에디터 버튼과 시작 인자 사진이 겹쳐도 남의 경로를 제 결과로 읽지 않는다 */
SW_TEST_CASE( ScreenshotRequestQueueTest, EarlierTicketSurvivesLaterResults )
{
    ScreenshotRequestQueueSubsystem queue;
    const uint32                    editorTicket  = ScreenshotRequestQueueSubsystemTestAccess::requestFile( queue, makeShotPath( "editor.png" ), RHITextureHandle{}, RHIFormat::R8G8B8A8_UNORM );
    const uint32                    startupTicket = ScreenshotRequestQueueSubsystemTestAccess::requestFile( queue, makeShotPath( "startup.png" ), RHITextureHandle{}, RHIFormat::R8G8B8A8_UNORM );
    ScreenshotRequest               request;
    SW_REQUIRE_TRUE( queue.take( request ) );
    queue.reportCompleted( request._ticket, true );
    SW_REQUIRE_TRUE( queue.take( request ) );
    queue.reportCompleted( request._ticket, false ); // 뒤 요청은 실패했다
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, editorTicket ) == ScreenshotTicketState::Written );
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, startupTicket ) == ScreenshotTicketState::Failed );
}

/** @brief [ScreenshotRequestQueueTest] 바이트 요청은 이름이 있어야 하고, 결과는 제 표로 한 번만 받는다 — 뒤에 끝난 다른 요청(파일 · 바이트)이 앞 표의 결과를 덮지 않는다 */
SW_TEST_CASE( ScreenshotRequestQueueTest, PNGBytesAreTakenOnceByTicket )
{
    ScreenshotRequestQueueSubsystem queue;
    SW_EXPECT_LOG( "ScreenshotRequestQueueSubsystem.EmptyByteRequestName" ); // 이름 없는 요청은 오류로 거절한다
    SW_EXPECT_EQUAL( 0u, ScreenshotRequestQueueSubsystemTestAccess::requestPNGBytes( queue, "", RHITextureHandle{ 7 }, RHIFormat::R8G8B8A8_UNORM ) );
    SW_EXPECT_FALSE( queue.hasUnfinishedRequest() );

    const uint32 ticketA = ScreenshotRequestQueueSubsystemTestAccess::requestPNGBytes( queue, "thumb.a", RHITextureHandle{ 7 }, RHIFormat::R8G8B8A8_UNORM );
    const uint32 ticketB = ScreenshotRequestQueueSubsystemTestAccess::requestPNGBytes( queue, "thumb.b", RHITextureHandle{ 7 }, RHIFormat::R8G8B8A8_UNORM );
    const uint32 ticketC = ScreenshotRequestQueueSubsystemTestAccess::requestFile( queue, makeShotPath( "c.png" ), RHITextureHandle{}, RHIFormat::R8G8B8A8_UNORM );
    SW_REQUIRE_TRUE( ticketA != 0 && ticketB != 0 );
    ScreenshotRequest request;
    SW_REQUIRE_TRUE( queue.take( request ) );
    SW_EXPECT_TRUE( request._output == ScreenshotOutput::PNGBytes );
    SW_EXPECT_EQUAL( string{ "thumb.a" }, request._name );
    SW_EXPECT_TRUE( request._path.empty() );
    SW_EXPECT_EQUAL( ticketA, request._ticket );
    queue.reportCompleted(request._ticket, true, vector<uint8>{ 1, 2, 3 } );
    SW_REQUIRE_TRUE( queue.take( request ) );
    queue.reportCompleted(request._ticket, true, vector<uint8>{ 4 } );
    SW_REQUIRE_TRUE( queue.take( request ) );
    SW_EXPECT_TRUE( request._output == ScreenshotOutput::File );
    queue.reportCompleted( request._ticket, true );

    vector<uint8> bytes;
    SW_EXPECT_FALSE( ScreenshotRequestQueueSubsystemTestAccess::takePNGBytes( queue, ticketC, bytes ) ); // 파일 요청 표에는 바이트가 없다
    SW_REQUIRE_TRUE( ScreenshotRequestQueueSubsystemTestAccess::takePNGBytes( queue, ticketA, bytes ) ); // 뒤 요청이 끝났어도 제 표로 받는다
    SW_EXPECT_TRUE( bytes.size() == 3 );
    SW_EXPECT_FALSE( ScreenshotRequestQueueSubsystemTestAccess::takePNGBytes( queue, ticketA, bytes ) ); // 한 번만
    SW_REQUIRE_TRUE( ScreenshotRequestQueueSubsystemTestAccess::takePNGBytes( queue, ticketB, bytes ) );
    SW_EXPECT_TRUE( bytes.size() == 1 );
    SW_EXPECT_TRUE( ScreenshotRequestQueueSubsystemTestAccess::findResult( queue, ticketA ) == ScreenshotTicketState::Written );
}

SW_TEST_FILE_END()
