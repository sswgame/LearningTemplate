/**
 * @file TestEditorUICommandQueueSubsystem.cpp
 * @brief UI 출력 계약(`EditorUICommandQueueSubsystem`)을 봅니다 — UI 프레임 N 에 넣은 명령은 게임 틱 N+1 시작(`takeDue`)에 넣은 순서대로 나오고(예전 직접 변경과 같은 지연), 뒤 프레임 번호 칸은 그 프레임까지 남는다.
 * @details 큐는 지역 객체로 만든다. 에디터 범위의 큐(`EditorUICommands::post`)에 넣으면 실제 다음 프레임이 플레이 세션을 바꾼다.
 */
#include "pch.h"

#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorUICommandQueueSubsystem )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorUICommandQueueSubsystemTestAccess @brief `EditorUICommandQueueSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorUICommandQueueSubsystemTestAccess
    {
        static constexpr const utf8* kDroppedCountField = "_droppedCount";
        static constexpr const utf8* kPost = "post";
        static constexpr const utf8* kPostAt = "postAt";
        static constexpr const utf8* kGetCollectingFrame = "getCollectingFrame";
        static constexpr const utf8* kTakeDue = "takeDue";

        static uint32 getDroppedCount( const EditorUICommandQueueSubsystem& self ) { return test::ReflectedFieldRead::readReference<atomic<uint32>>( self, kDroppedCountField ).load( std::memory_order_relaxed ); }
        static bool   post( EditorUICommandQueueSubsystem& self, const EditorUICommand& command ) { return test::ReflectedMethod<bool( const EditorUICommand& )>::call( self, kPost, command ); }
        static bool   postAt( EditorUICommandQueueSubsystem& self, const EditorUICommand& command, uint32 frame ) { return test::ReflectedMethod<bool( const EditorUICommand&, uint32 )>::call( self, kPostAt, command, frame ); }
        static uint32 getCollectingFrame( const EditorUICommandQueueSubsystem& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetCollectingFrame ); }
        static void   takeDue( EditorUICommandQueueSubsystem& self, vector<EditorUICommand>& outList ) { test::ReflectedMethod<void( vector<EditorUICommand>& )>::call( self, kTakeDue, outList ); }
    };
} // namespace

/**
 * @brief [EditorUICommandQueueSubsystemTest] UI 프레임 N 이 넣은 명령은 바로 뒤의 게임 틱 N+1 시작에 처음 나온다. 이미 꺼낸 틱 뒤에 넣은 명령은 다음 틱으로 간다
 */
SW_TEST_CASE( EditorUICommandQueueSubsystemTest, PostedCommandAppearsNextFrame )
{
    EditorUICommandQueueSubsystem queue;
    vector<EditorUICommand>       listDue;
    const uint32                  firstFrame = EditorUICommandQueueSubsystemTestAccess::getCollectingFrame( queue );

    // 게임 틱 1 시작 — 앞 UI 프레임이 없어 아무것도 없다.
    EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue );
    SW_EXPECT_TRUE( listDue.empty() );
    SW_EXPECT_EQUAL( firstFrame + 1, EditorUICommandQueueSubsystemTestAccess::getCollectingFrame( queue ) );

    // UI 프레임 1 이 Pause 를 넣는다 — 바로 뒤의 게임 틱 2 시작에 나온다(그 틱이 멈춤을 본다).
    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::make( EditorUICommandType::Pause ) ) );
    EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listDue.size() );
    SW_EXPECT_TRUE( listDue[0]._type == EditorUICommandType::Pause );

    // 한 번 꺼낸 명령은 다시 나오지 않는다.
    EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue );
    SW_EXPECT_TRUE( listDue.empty() );
}

/**
 * @brief [EditorUICommandQueueSubsystemTest] 한 프레임에 넣은 명령은 넣은 순서대로 값째 나온다(뷰 크기 · Step 수 · 카메라에서 시작)
 */
SW_TEST_CASE( EditorUICommandQueueSubsystemTest, KeepsOrderAndValues )
{
    EditorUICommandQueueSubsystem queue;
    vector<EditorUICommand>       listDue;

    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::makeFitViewTarget( EditorViewType::Game, 640, 360 ) ) );
    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::makeStart( EditorPlaySessionMode::Play, true ) ) );
    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::makeStep( 7 ) ) );
    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::makeStart( EditorPlaySessionMode::Simulate, false ) ) );
    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::make( EditorUICommandType::Stop ) ) );
    EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue );

    SW_REQUIRE_EQUAL( size_t{ 5 }, listDue.size() );
    SW_EXPECT_TRUE( listDue[0]._type == EditorUICommandType::FitViewTarget );
    SW_EXPECT_TRUE( listDue[0]._view == EditorViewType::Game );
    SW_EXPECT_EQUAL( 640u, listDue[0]._width );
    SW_EXPECT_EQUAL( 360u, listDue[0]._height );
    SW_EXPECT_TRUE( listDue[1]._type == EditorUICommandType::StartPlay );
    SW_EXPECT_TRUE( listDue[1]._bStartAtCamera == SW_TRUE );
    SW_EXPECT_TRUE( listDue[2]._type == EditorUICommandType::Step );
    SW_EXPECT_EQUAL( 7u, listDue[2]._stepFrameCount );
    SW_EXPECT_TRUE( listDue[3]._type == EditorUICommandType::StartSimulate );
    SW_EXPECT_TRUE( listDue[3]._bStartAtCamera == SW_FALSE );
    SW_EXPECT_TRUE( listDue[4]._type == EditorUICommandType::Stop );
}

/**
 * @brief [EditorUICommandQueueSubsystemTest] 뒤 프레임 번호로 넣은 명령은 그 프레임까지 남고(먼저 넣은 순서를 지킨다), 지난 번호로 넣은 명령은 다음 프레임에 나온다
 */
SW_TEST_CASE( EditorUICommandQueueSubsystemTest, FrameNumberedCommands )
{
    EditorUICommandQueueSubsystem queue;
    vector<EditorUICommand>       listDue;
    const uint32                  frame = EditorUICommandQueueSubsystemTestAccess::getCollectingFrame( queue );

    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::postAt( queue, EditorUICommand::makeStep( 1 ), frame + 1 ) );
    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::postAt( queue, EditorUICommand::makeStep( 2 ), frame ) );
    EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue ); // 프레임 frame
    SW_REQUIRE_EQUAL( size_t{ 1 }, listDue.size() );
    SW_EXPECT_EQUAL( 2u, listDue[0]._stepFrameCount );

    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::makeStep( 3 ) ) ); // 프레임 frame + 1 에 모은다 — 남은 칸 뒤에 선다
    EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue );                                        // 프레임 frame + 1
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDue.size() );
    SW_EXPECT_EQUAL( 1u, listDue[0]._stepFrameCount );
    SW_EXPECT_EQUAL( 3u, listDue[1]._stepFrameCount );

    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::postAt( queue, EditorUICommand::makeStep( 4 ), frame ) ); // 이미 지난 번호
    EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listDue.size() );
    SW_EXPECT_EQUAL( 4u, listDue[0]._stepFrameCount );
}

/**
 * @brief [EditorUICommandQueueSubsystemTest] 종료는 적용하지 않은 명령을 버린다(모듈 리로드 · 종료 뒤의 첫 프레임이 옛 명령을 적용하지 않는다)
 */
SW_TEST_CASE( EditorUICommandQueueSubsystemTest, ShutdownDropsPending )
{
    EditorUICommandQueueSubsystem queue;
    vector<EditorUICommand>       listDue;
    const uint32                  frame = EditorUICommandQueueSubsystemTestAccess::getCollectingFrame( queue );

    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::make( EditorUICommandType::Pause ) ) );
    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::postAt( queue, EditorUICommand::make( EditorUICommandType::Stop ), frame + 3 ) );
    EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue );
    SW_EXPECT_EQUAL( size_t{ 1 }, listDue.size() );
    queue.shutdownSubsystem();
    for ( uint32 index = 0; index < 4; ++index )
    {
        EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue );
        SW_EXPECT_TRUE( listDue.empty() );
    }
    SW_EXPECT_EQUAL( 0u, EditorUICommandQueueSubsystemTestAccess::getDroppedCount( queue ) );
}

/**
 * @brief [EditorUICommandQueueSubsystemTest] Eject/Possess 는 명령 하나로 건너간다 — 세션 칸과 패널 포커스를 한 적용이 함께 바꾸므로 그 사이 틱이 반쯤 바뀐 상태를 보지 않는다
 */
SW_TEST_CASE( EditorUICommandQueueSubsystemTest, EjectIsOneCommand )
{
    EditorUICommandQueueSubsystem queue;
    vector<EditorUICommand>       listDue;

    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::makeStart( EditorPlaySessionMode::Play, false ) ) );
    SW_REQUIRE_TRUE( EditorUICommandQueueSubsystemTestAccess::post( queue, EditorUICommand::make( EditorUICommandType::ToggleEject ) ) );
    EditorUICommandQueueSubsystemTestAccess::takeDue( queue, listDue );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDue.size() );
    SW_EXPECT_TRUE( listDue[0]._type == EditorUICommandType::StartPlay );
    SW_EXPECT_TRUE( listDue[1]._type == EditorUICommandType::ToggleEject );
}

SW_TEST_FILE_END()
