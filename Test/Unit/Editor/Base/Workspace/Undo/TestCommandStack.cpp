/**
 * @file TestCommandStack.cpp
 * @brief 되돌리기 스택의 입구 판정(열린 편집 동안 거절, 감사 E-2)과 한도(명령 수 · 쥔 바이트, 감사 E-13)를 봅니다.
 */
#include "pch.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/UndoRecorder.h"
#include "Editor/Base/Workspace/Undo/UndoStep.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestCommandStack )
using namespace sw;

namespace
{
    /** @struct CommandStackTestAccess @brief `CommandStack` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CommandStackTestAccess
    {
        static constexpr const utf8* kTransactionDepthField = "_transactionDepth";
        static constexpr const utf8* kHistoryField = "_history";
        static constexpr const utf8* kEmptyField = "_empty";

        static bool isInsideTransaction( const CommandStack& self ) { return test::ReflectedFieldRead::read<uint32>( self, kTransactionDepthField ) != 0; }

        static const string& peekUndoLabel( const CommandStack& self )
        {
            if ( test::ReflectedFieldRead::readReference<CommandStack::History>( self, kHistoryField )._index == 0 ) // 이름은 열린 편집과 무관하다(메뉴 글이 끌기 동안 깜빡이지 않게)
                return test::ReflectedFieldRead::readReference<string>( self, kEmptyField );
            return test::ReflectedFieldRead::readReference<CommandStack::History>( self, kHistoryField )._listCommand[test::ReflectedFieldRead::readReference<CommandStack::History>( self, kHistoryField )._index - 1]._label;
        }

        static const string& peekRedoLabel( const CommandStack& self )
        {
            if ( test::ReflectedFieldRead::readReference<CommandStack::History>( self, kHistoryField )._index >= test::ReflectedFieldRead::readReference<CommandStack::History>( self, kHistoryField )._listCommand.size() )
                return test::ReflectedFieldRead::readReference<string>( self, kEmptyField );
            return test::ReflectedFieldRead::readReference<CommandStack::History>( self, kHistoryField )._listCommand[test::ReflectedFieldRead::readReference<CommandStack::History>( self, kHistoryField )._index]._label;
        }
    };

    struct CommandStackTestInternal
    {
        static bool applyAlways() { return true; }
        static void applyNothing( uint32 /*unused*/ ) {} ///< 데이터 단계의 처리기(인자 없는 단계는 쓰는 곳이 없어 인자 하나를 둔다)

        /** @brief 넉넉한 한도입니다 — 한도를 보지 않는 테스트가 쓴다. */
        static constexpr sw::UndoBufferLimit kRoomyLimit{ 128u, 1ull << 20 };

        /** @brief 이름 @p pLabel 의 데이터 명령입니다. 실행하면 아무것도 하지 않는다. */
        static sw::CommandStack::Command makeCommand( const char* pLabel )
        {
            sw::CommandStack::Command cmd;
            cmd._label = pLabel;
            cmd._undo  = SW_UNDO_STEP( CommandStackTestInternal::applyNothing, 0u );
            cmd._redo  = SW_UNDO_STEP( CommandStackTestInternal::applyNothing, 0u );
            return cmd;
        }

        /** @brief @p recorder 로 이름 @p pLabel 의 패널 명령을 올립니다. 두 단계가 함께 @p heldBytes 를 쥔다고 적는다. */
        static void pushRecorded( sw::editor::UndoRecorder& recorder, const char* pLabel, uint64 heldBytes = 0u )
        {
            const sw::Delegate<bool()> step = SW_DELEGATE_FUNCTION( sw::Delegate<bool()>, &CommandStackTestInternal::applyAlways );
            recorder.push( pLabel, step, step, heldBytes );
        }

        /** @brief 적용 결과를 @p bApplies 가 정하는 패널 명령을 올립니다. 적용할 때마다 @p outApplyCount 를 올린다(되돌리기 · 다시 하기 모두). */
        static void pushApplying( sw::editor::UndoRecorder& recorder, const char* pLabel, const bool& bApplies, uint32& outApplyCount )
        {
            const sw::Delegate<bool()> step = SW_DELEGATE_LAMBDA( sw::Delegate<bool()>, [&bApplies, &outApplyCount]()
            {
                if ( bApplies == false )
                    return false;
                ++outApplyCount;
                return true;
            } );
            recorder.push( pLabel, step, step, 0u );
        }

        /** @brief 맡길 수 있는 데이터 명령입니다. 실행하지 않으므로 해시에 처리기가 없어도 된다(`save` 는 해시가 0 이 아닌지만 본다). */
        static sw::CommandStack::Command makeDataCommand( const char* pLabel )
        {
            sw::CommandStack::Command cmd{};
            cmd._label              = pLabel;
            cmd._undo._functionHash = 0x7E57'0000'0000'00A1ull;
            cmd._redo._functionHash = 0x7E57'0000'0000'00A2ull;
            return cmd;
        }

        /** @brief @p source 의 기록을 맡겨 @p outReloaded 로 되찾습니다(모듈 리로드와 같은 길). */
        [[nodiscard]] static bool reload( const sw::CommandStack& source, sw::CommandStack& outReloaded )
        {
            sw::Archive written;
            source.save( written );
            sw::vector<uint8> bytes;
            written.writeData( bytes );
            sw::Archive readBack{ bytes.data(), static_cast<uint64>( bytes.size() ) };
            return outReloaded.load( readBack );
        }

        static constexpr uint64 kSharedHash = 0x7E57'0000'0000'0001ull; ///< 두 모듈이 같은 헤더 함수를 올린 것처럼 쓰는 해시
        static bool             invokeFromFirstModule( sw::Archive&, sw::editor::UndoStepContext& ) { return true; }
        static bool             invokeFromSecondModule( sw::Archive&, sw::editor::UndoStepContext& ) { return false; }
    };
} // namespace

/** @brief [CommandStackTest] 상호작용(기즈모 · 문서 위젯 끌기)이 열린 동안 undo · redo · jumpTo 는 위치를 움직이지 않고, 닫으면 다시 된다 */
SW_TEST_CASE( CommandStackTest, RefusesUndoWhileInteractionOpen )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    stack.push( Internal::makeCommand( "A" ) );
    stack.push( Internal::makeCommand( "B" ) );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, stack.getCurrentIndex() );

    sw::ScopedCommandStackInteraction interaction = stack.openInteraction();
    SW_EXPECT_TRUE( stack.isEditOpen() );
    SW_EXPECT_FALSE( stack.canUndo() );
    SW_EXPECT_FALSE( stack.canRedo() );
    SW_EXPECT_FALSE( stack.undo() );
    SW_EXPECT_FALSE( stack.redo() );
    stack.jumpTo( 0 );
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCurrentIndex() ); // 끄는 동안 되돌리면 끝의 단계가 낡은 "전" 으로 다시 하기를 잘랐다
    SW_EXPECT_TRUE( CommandStackTestAccess::peekRedoLabel( stack ) == "B" ); // 이름은 열린 편집과 무관하다

    interaction.reset();
    SW_EXPECT_TRUE( stack.redo() );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCurrentIndex() );
}

/** @brief [CommandStackTest] 거래가 열린 동안 되돌리기를 거절한다 — 언리얼 `UTransBuffer::CanUndo` 가 열린 트랜잭션에서 거절하는 것과 같다 */
SW_TEST_CASE( CommandStackTest, RefusesUndoWhileTransactionOpen )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    stack.push( Internal::makeCommand( "A" ) );

    SW_EXPECT_FALSE( CommandStackTestAccess::isInsideTransaction( stack ) );
    stack.beginTransaction( "Open" );
    SW_EXPECT_TRUE( CommandStackTestAccess::isInsideTransaction( stack ) );
    SW_EXPECT_FALSE( stack.undo() );
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCurrentIndex() );
    stack.endTransaction();
    SW_EXPECT_FALSE( CommandStackTestAccess::isInsideTransaction( stack ) );
    SW_EXPECT_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCurrentIndex() );
}

/** @brief [CommandStackTest] 겹쳐 연 거래는 가장 바깥이 닫혀야 끝나고, 취소는 깊이와 무관하게 거래 전체를 닫는다(언리얼 `GUndo` 가 열린 동안의 `IsTransactionActive`) */
SW_TEST_CASE( CommandStackTest, TransactionStaysOpenUntilTheOutermostCloses )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    stack.beginTransaction( "Outer" );
    stack.beginTransaction( "Inner" );
    stack.endTransaction();
    SW_EXPECT_TRUE( CommandStackTestAccess::isInsideTransaction( stack ) );
    stack.endTransaction();
    SW_EXPECT_FALSE( CommandStackTestAccess::isInsideTransaction( stack ) );

    stack.beginTransaction( "Outer" );
    stack.beginTransaction( "Inner" );
    stack.cancelTransaction();
    SW_EXPECT_FALSE( CommandStackTestAccess::isInsideTransaction( stack ) );
}

/** @brief [CommandStackTest] 쥔 바이트가 한도(설정의 Undo Buffer Size)를 넘으면 가장 오래된 명령부터 버리고 위치를 맞춘다 — 개수 상수만 있던 때는 문서 글을 쥔 단계가 끝없이 쌓였다(감사 E-13) */
SW_TEST_CASE( CommandStackTest, EvictsByByteBudget )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 100u, 1000u }
    };
    sw::editor::UndoRecorder recorder{ stack };
    Internal::pushRecorded( recorder, "A", 400u ); // 명령 하나가 이름 1 + 두 단계가 쥔 400 = 401 바이트
    Internal::pushRecorded( recorder, "B", 400u );
    SW_REQUIRE_EQUAL( size_t{ 2 }, stack.getCommandCount() );

    Internal::pushRecorded( recorder, "C", 400u ); // 1203 > 1000 — A 를 버린다
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCommandCount() );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCurrentIndex() );
    SW_EXPECT_TRUE( stack.getCommand( 0 )._label == "B" );

    Internal::pushRecorded( recorder, "Huge", 10000u ); // 혼자 한도보다 크다 — 앞을 모두 버리고 방금 한 편집은 남긴다
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCommandCount() );
    SW_EXPECT_TRUE( CommandStackTestAccess::peekUndoLabel( stack ) == "Huge" );
}

/** @brief [CommandStackTest] 명령 수가 한도를 넘으면 가장 오래된 것부터 버린다 */
SW_TEST_CASE( CommandStackTest, EvictsByCommandCount )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 2u, 1ull << 20 }
    };
    stack.push( Internal::makeCommand( "A" ) );
    stack.push( Internal::makeCommand( "B" ) );
    stack.push( Internal::makeCommand( "C" ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCommandCount() );
    SW_EXPECT_TRUE( stack.getCommand( 0 )._label == "B" );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCurrentIndex() );
}

/** @brief [CommandStackTest] 미저장은 판 번호로 판정한다. 저장 → 되돌리기 → 새 편집은 명령 수가 저장 때와 같아도 미저장이고, 저장한 상태로 돌아오면 저장 지점이다 */
SW_TEST_CASE( CommandStackTest, SavePointFollowsTheVersionNotTheCommandCount )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    SW_EXPECT_TRUE( stack.isAtSavePoint() ); // 빈 스택은 저장 지점에서 시작한다
    stack.push( Internal::makeCommand( "A" ) );
    stack.push( Internal::makeCommand( "B" ) );
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
    stack.markSavePoint();
    SW_EXPECT_TRUE( stack.isAtSavePoint() );

    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_TRUE( stack.isAtSavePoint() );

    const uint64 savedVersion = stack.getVersion();
    SW_REQUIRE_TRUE( stack.undo() );
    stack.push( Internal::makeCommand( "C" ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCommandCount() ); // 수는 저장 때와 같다
    SW_EXPECT_TRUE( stack.getVersion() != savedVersion );
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_FALSE( stack.isAtSavePoint() ); // A 뒤의 상태이지 저장한 B 뒤의 상태가 아니다

    stack.clear();
    SW_EXPECT_TRUE( stack.isAtSavePoint() ); // 비운 자리(문서를 새로 읽은 자리)가 저장 지점이다
}

/** @brief [CommandStackTest] 기록 없는 편집(`markUnsaved`) 뒤에는 되돌리기 · 다시 하기로 어느 판에 가도 미저장이고, 저장(`markSavePoint`)이나 비우기만 풀어 준다 */
SW_TEST_CASE( CommandStackTest, UnsavedWithoutHistoryStaysUntilSaved )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    stack.push( Internal::makeCommand( "A" ) );
    stack.markSavePoint();
    stack.markUnsaved();
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_FALSE( stack.isAtSavePoint() ); // 저장한 판이지만 그 뒤 기록 없이 바뀌었다
    stack.markSavePoint();
    SW_EXPECT_TRUE( stack.isAtSavePoint() );
    stack.markUnsaved();
    stack.clear();
    SW_EXPECT_TRUE( stack.isAtSavePoint() );
}

/** @brief [CommandStackTest] 한도로 밀리거나 주인이 사라져 명령이 빠져도 상태는 그대로라 저장 지점 판정도 그대로다 */
SW_TEST_CASE( CommandStackTest, SavePointSurvivesEvictionAndOwnerRelease )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 2u, 1ull << 20 }
    };
    stack.push( Internal::makeCommand( "A" ) );
    stack.push( Internal::makeCommand( "B" ) );
    stack.markSavePoint();
    stack.push( Internal::makeCommand( "C" ) ); // A 가 밀린다
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_TRUE( stack.isAtSavePoint() );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_FALSE( stack.isAtSavePoint() ); // 밀린 A 뒤의 상태다

    sw::CommandStack kept{ Internal::kRoomyLimit };
    kept.push( Internal::makeCommand( "Saved" ) );
    kept.markSavePoint();
    {
        sw::editor::UndoRecorder panelRecorder{ kept };
        Internal::pushRecorded( panelRecorder, "Later" );
        SW_EXPECT_FALSE( kept.isAtSavePoint() );
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, kept.getCommandCount() );
    SW_EXPECT_FALSE( kept.isAtSavePoint() ); // 빠진 명령의 편집은 남았다 — 저장한 명령이 맨 위가 됐다고 저장 지점이 아니다
}

/** @brief [CommandStackTest] 문서 밖 명령(`pushOutsideDocument`)은 올리고 되돌려도 저장 지점을 옮기지 않고, 문서 편집과 한 묶음이면 묶음이 미저장을 만든다 */
SW_TEST_CASE( CommandStackTest, OutsideDocumentCommandKeepsSavePoint )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    stack.push( Internal::makeCommand( "Scene" ) );
    stack.markSavePoint();
    stack.pushOutsideDocument( Internal::makeCommand( "Meta" ) );
    SW_EXPECT_TRUE( stack.isAtSavePoint() ); // 에셋 서술 편집은 씬을 바꾸지 않았다
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_TRUE( stack.isAtSavePoint() );
    SW_REQUIRE_TRUE( stack.redo() );

    stack.beginTransaction( "Mixed" );
    stack.pushOutsideDocument( Internal::makeCommand( "Meta 2" ) );
    stack.push( Internal::makeCommand( "Scene 2" ) );
    stack.endTransaction();
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_TRUE( stack.isAtSavePoint() );

    stack.beginTransaction( "Only outside" );
    stack.pushOutsideDocument( Internal::makeCommand( "Meta 3" ) );
    stack.endTransaction();
    SW_EXPECT_TRUE( stack.isAtSavePoint() );
}

/** @brief [CommandStackTest] 기록을 맡겼다 되찾아도(`save` → `load`, 모듈 리로드) 문서 밖 명령은 아래 번호를 잇는다. 리로드 뒤에 문서 편집으로 세면 저장한 문서가 미저장으로 보인다 */
SW_TEST_CASE( CommandStackTest, OutsideDocumentCommandKeepsSavePointAcrossReload )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    stack.pushOutsideDocument( Internal::makeDataCommand( "Meta" ) );
    stack.pushOutsideDocument( Internal::makeDataCommand( "Meta 2" ) );
    stack.push( Internal::makeDataCommand( "Scene" ) );
    sw::CommandStack reloaded{ Internal::kRoomyLimit };
    SW_REQUIRE_TRUE( Internal::reload( stack, reloaded ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, reloaded.getCommandCount() );
    SW_EXPECT_TRUE( reloaded.getCommand( 0 )._bOutsideDocument != 0u );
    SW_EXPECT_TRUE( reloaded.getCommand( 1 )._bOutsideDocument != 0u );
    SW_EXPECT_TRUE( reloaded.getCommand( 2 )._bOutsideDocument == 0u );
    SW_EXPECT_EQUAL( reloaded.getCommand( 0 )._version, reloaded.getCommand( 1 )._version );
    SW_EXPECT_TRUE( reloaded.getCommand( 1 )._version != reloaded.getCommand( 2 )._version );
    SW_EXPECT_FALSE( reloaded.isAtSavePoint() ); // 문서 편집 Scene 이 맨 위다

    sw::CommandStack onlyOutside{ Internal::kRoomyLimit };
    onlyOutside.pushOutsideDocument( Internal::makeDataCommand( "Meta" ) );
    sw::CommandStack reloadedOutside{ Internal::kRoomyLimit };
    SW_REQUIRE_TRUE( Internal::reload( onlyOutside, reloadedOutside ) );
    SW_EXPECT_TRUE( reloadedOutside.isAtSavePoint() ); // 문서 밖 편집만 있으면 문서는 기록 시작 그대로다
}

/** @brief [CommandStackTest] 내역을 맡긴 동안(Play) 저장 지점 판정 · 기록 없는 편집은 맡긴 내역의 것이고, 플레이 중 기록 · 비우기는 그것을 바꾸지 않는다 */
SW_TEST_CASE( CommandStackTest, SuspendedHistoryOwnsTheSavePoint )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    stack.push( Internal::makeCommand( "Edit" ) );
    stack.suspendHistory();
    SW_EXPECT_FALSE( stack.isAtSavePoint() ); // 맡긴 편집 씬은 저장하지 않았다
    stack.push( Internal::makeCommand( "Play edit" ) );
    stack.clear(); // 플레이 중 레벨 이동
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
    stack.resumeHistory();
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
    stack.markSavePoint();

    stack.suspendHistory();
    SW_EXPECT_TRUE( stack.isAtSavePoint() );
    stack.markUnsaved(); // 플레이 중 굽기 결과 경로 같은 기록 없는 편집
    stack.resumeHistory();
    SW_EXPECT_FALSE( stack.isAtSavePoint() );
}

/** @brief [CommandStackTest] 플레이 중 에셋 파일을 쓴 명령(`pushAssetEdit`)은 일시정지 · 레벨 이동 · 모듈 리로드 · Stop 을 지나도 남는다 — 파일은 Stop 이 되돌리지 않아 버리면 바뀐 채 물릴 수 없다 */
SW_TEST_CASE( CommandStackTest, AssetEditDuringPlaySurvivesStop )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    stack.push( Internal::makeDataCommand( "Edit" ) );
    stack.markSavePoint();
    stack.suspendHistory(); // Play
    stack.beginTransaction();
    stack.pushAssetEdit( Internal::makeCommand( "Asset" ) ); // 운영 코드는 늘 거래 구간 안에서 올린다
    stack.pushOutsideDocument( Internal::makeCommand( "Play value" ) );
    stack.endTransaction();
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCommandCount() ); // 플레이 기록에는 플레이 값만 있다
    stack.clear();                                           // 일시정지 · 플레이 중 레벨 이동
    stack.pushAssetEdit( Internal::makeCommand( "Asset 2" ) );

    sw::CommandStack reloaded{ Internal::kRoomyLimit };
    SW_REQUIRE_TRUE( Internal::reload( stack, reloaded ) );
    for ( sw::CommandStack* pStack : { &stack, &reloaded } )
    {
        pStack->resumeHistory(); // Stop
        SW_REQUIRE_EQUAL( size_t{ 3 }, pStack->getCommandCount() );
        SW_EXPECT_EQUAL( size_t{ 3 }, pStack->getCurrentIndex() );
        SW_EXPECT_TRUE( pStack->getCommand( 0 )._label == "Edit" );
        SW_EXPECT_TRUE( pStack->getCommand( 1 )._label == "Asset" );
        SW_EXPECT_TRUE( CommandStackTestAccess::peekUndoLabel( *pStack ) == "Asset 2" );
        SW_EXPECT_TRUE( pStack->undo() );
    }
    SW_EXPECT_TRUE( stack.isAtSavePoint() ); // 에셋 편집은 씬을 미저장으로 만들지 않는다
}

/** @brief [CommandStackTest] 플레이 중 에셋 편집도 보관한 내역의 다시 하기를 자르고 한도를 지킨다 */
SW_TEST_CASE( CommandStackTest, AssetEditDuringPlayFollowsTheHistoryRules )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 2u, 1ull << 20 }
    };
    stack.push( Internal::makeCommand( "A" ) );
    stack.push( Internal::makeCommand( "B" ) );
    SW_REQUIRE_TRUE( stack.undo() );
    stack.suspendHistory();
    stack.pushAssetEdit( Internal::makeCommand( "Asset" ) );
    stack.pushAssetEdit( Internal::makeCommand( "Asset 2" ) );
    stack.resumeHistory();
    SW_REQUIRE_EQUAL( size_t{ 2 }, stack.getCommandCount() );
    SW_EXPECT_TRUE( stack.getCommand( 0 )._label == "Asset" );
    SW_EXPECT_TRUE( stack.getCommand( 1 )._label == "Asset 2" );
    SW_EXPECT_FALSE( stack.canRedo() );
}

/** @brief [CommandStackTest] 상호작용 핸들은 사라질 때 닫는다(기즈모가 끌기 도중 사라져도 스택이 되돌리기를 영영 거절하지 않는다), 스택이 먼저 사라져도 핸들은 안전하다 */
SW_TEST_CASE( CommandStackTest, InteractionHandleClosesOnDestruction )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack stack{ Internal::kRoomyLimit };
    stack.push( Internal::makeCommand( "A" ) );
    {
        const sw::ScopedCommandStackInteraction interaction = stack.openInteraction();
        SW_EXPECT_TRUE( interaction.isOpen() );
        SW_EXPECT_FALSE( stack.canUndo() );
    }
    SW_EXPECT_FALSE( stack.isEditOpen() );
    SW_EXPECT_TRUE( stack.undo() );

    sw::ScopedCommandStackInteraction orphan;
    {
        sw::CommandStack shortLived{ Internal::kRoomyLimit };
        orphan = shortLived.openInteraction();
    }
    SW_EXPECT_FALSE( orphan.isOpen() );
    orphan.reset(); // 사라진 스택을 부르지 않는다 — 터지지 않으면 통과다
}

/** @brief [CommandStackTest] 적용하지 못한 단계는 되돌리기 · 다시 하기 · 건너뛰기가 위치와 판을 옮기지 않는다(언리얼 `UTransBuffer::Undo` 가 `CanUndo` 에서 거절하는 자리) */
SW_TEST_CASE( CommandStackTest, FailedStepKeepsThePosition )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack         stack{ Internal::kRoomyLimit };
    sw::editor::UndoRecorder recorder{ stack };
    bool                     bApplies   = true;
    uint32                   applyCount = 0;
    Internal::pushRecorded( recorder, "A" );
    Internal::pushApplying( recorder, "B", bApplies, applyCount );
    const uint64 versionAtB = stack.getVersion();

    bApplies = false; // 문서 글을 읽지 못하는 단계
    SW_EXPECT_LOG( "CommandStack.UndoNotApplied" );
    SW_EXPECT_LOG( "CommandStack.RedoNotApplied" );
    SW_EXPECT_FALSE( stack.undo() );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCurrentIndex() ); // 옮기면 다음 되돌리기가 B 를 건너뛴 문서에 A 를 붙인다
    SW_EXPECT_EQUAL( versionAtB, stack.getVersion() );
    SW_EXPECT_TRUE( CommandStackTestAccess::peekUndoLabel( stack ) == "B" );
    stack.jumpTo( 0 );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCurrentIndex() ); // 건너뛰기도 진 단계에서 멈춘다

    bApplies = true;
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCurrentIndex() );
    bApplies = false;
    SW_EXPECT_FALSE( stack.redo() );
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCurrentIndex() );
    SW_EXPECT_TRUE( CommandStackTestAccess::peekRedoLabel( stack ) == "B" ); // 진 명령은 버리지 않는다 — 고친 뒤 다시 할 수 있다
    SW_EXPECT_EQUAL( 1u, applyCount );
}

/** @brief [CommandStackTest] 묶음 명령은 안쪽 단계가 지면 적용한 안쪽 단계를 반대로 되돌리고 위치를 옮기지 않는다 */
SW_TEST_CASE( CommandStackTest, FailedChildRollsBackTheCompound )
{
    using Internal = CommandStackTestInternal;

    sw::CommandStack         stack{ Internal::kRoomyLimit };
    sw::editor::UndoRecorder recorder{ stack };
    bool                     bFirstApplies  = true;
    bool                     bSecondApplies = true;
    uint32                   firstCount     = 0;
    uint32                   secondCount    = 0;
    stack.beginTransaction( "Both" );
    Internal::pushApplying( recorder, "First", bFirstApplies, firstCount );
    Internal::pushApplying( recorder, "Second", bSecondApplies, secondCount );
    stack.endTransaction();
    SW_REQUIRE_EQUAL( size_t{ 1 }, stack.getCommandCount() );

    bFirstApplies = false; // 되돌리기는 뒤에서 앞으로 — Second 를 되돌린 뒤 First 가 진다
    SW_EXPECT_LOG( "CommandStack.UndoNotApplied" );
    SW_EXPECT_FALSE( stack.undo() );
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCurrentIndex() );
    SW_EXPECT_EQUAL( 2u, secondCount ); // 되돌리고(1) 진 뒤 다시 했다(2)
    SW_EXPECT_EQUAL( 0u, firstCount );

    bFirstApplies = true;
    SW_EXPECT_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCurrentIndex() );
    SW_EXPECT_EQUAL( 3u, secondCount );
    SW_EXPECT_EQUAL( 1u, firstCount );
}

/**
 * @brief [CommandStackTest] 같은 해시를 두 모듈이 올리면 둘 다 남고, 먼저 올린 모듈이 내려가도 뒤 모듈의 줄이 찾힌다
 * @details 해시는 함수의 정규 이름이라 두 줄은 같은 함수다. 두 번째를 거절하면 첫 모듈(DLL)이 내려간 뒤 그 단계를 실행할 처리기가 없어진다.
 */
SW_TEST_CASE( CommandStackTest, UndoStepHandlerOfTheSameHashSurvivesTheFirstModuleUnloading )
{
    using Internal = CommandStackTestInternal;
    const sw::editor::UndoStepHandler firstHandler{ Internal::kSharedHash, &Internal::invokeFromFirstModule };
    const sw::editor::UndoStepHandler secondHandler{ Internal::kSharedHash, &Internal::invokeFromSecondModule };
    sw::Subscription first  = sw::editor::UndoStepRegistry::subscribe( &firstHandler );
    sw::Subscription second = sw::editor::UndoStepRegistry::subscribe( &secondHandler );
    SW_REQUIRE_TRUE( first.isActive() );
    SW_REQUIRE_TRUE( second.isActive() );
    SW_EXPECT_TRUE( sw::editor::UndoStepRegistry::find( Internal::kSharedHash ) == &Internal::invokeFromFirstModule );
    first.reset(); // 첫 모듈이 내려갔다
    SW_EXPECT_TRUE( sw::editor::UndoStepRegistry::find( Internal::kSharedHash ) == &Internal::invokeFromSecondModule );
    second.reset();
    SW_EXPECT_TRUE( sw::editor::UndoStepRegistry::find( Internal::kSharedHash ) == nullptr );
}

SW_TEST_FILE_END()
