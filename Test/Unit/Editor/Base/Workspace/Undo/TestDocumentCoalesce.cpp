// DocumentCoalesceTest — 문서 편집의 상호작용 구간을 문서 패널과 같은 기록(`EditorStateTextHistory`)으로 본다: 끌기 한 번(프레임마다 거래 구간 하나)이
// 되돌리기 한 단계이고, 그 단계는 문서 패널이 답한 스택에 간다(nogpu).
// 예전에는 합치기 키(`CommandStack::pushCoalesce`)로 합쳤는데 기록이 거래 구간 안이라 병합에 닿지 않아 끌기 한 번이 프레임마다 한 단계였고(감사 P0-1), keep-old-name
// 옛 테스트는 `pushCoalesce` 를 직접 불러 그 길을 보지 못했다. 미리보기 창의 문서 편집은 전역 스택으로 가 그 창의 Ctrl+Z 가 비어 있었다(P0-2). keep-old-name
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditorStateTextHistory.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"

SW_TEST_FILE_BEGIN( TestDocumentCoalesce )

namespace
{
    /** @brief 문서 하나(글 한 벌)와 그 되돌리기 기록입니다. 문서 패널(`EditorDocumentPanel::bindTextSource`)과 같은 길로 기록한다. */
    struct DocumentCoalesceTestDocument
    {
        sw::string                         _text{};
        sw::editor::EditInteraction        _interaction{ sw::editor::EditInteraction::Commit }; ///< 위젯 상태(패널은 `EditorWidgets::getEditInteraction`)
        uint32                             _captureCount{ 0 };                                  ///< 문서 전체 글을 만든 횟수
        sw::editor::EditorStateTextHistory _history;

        DocumentCoalesceTestDocument( sw::CommandStack& targetStack, sw::string_view text )
            : _text{ text }
            , _history{ targetStack, SW_DELEGATE_METHOD( sw::editor::EditorStateTextHistory::InteractionDelegate, &DocumentCoalesceTestDocument::readInteraction, this ) }
        {
            sw::editor::EditorStateTextHistory::Source source;
            source._capture = SW_DELEGATE_METHOD( sw::Delegate<sw::string()>, &DocumentCoalesceTestDocument::capture, this );
            source._restore = SW_DELEGATE_METHOD( sw::Delegate<bool( sw::string_view )>, &DocumentCoalesceTestDocument::restore, this );
            _history.selectSource( source );
            _captureCount = 0;
        }

        sw::editor::EditInteraction readInteraction() const { return _interaction; }
        bool                        restore( sw::string_view text )
        {
            _text = sw::string{ text };
            return true;
        }
        sw::string                  capture()
        {
            ++_captureCount;
            return _text;
        }

        /** @brief 한 프레임의 편집입니다. 그 프레임의 거래 구간 안에서 알린다(문서 패널 · 명령 레지스트리가 여는 구간과 같다). */
        void editInFrame( sw::string_view text, sw::editor::EditInteraction interaction )
        {
            const sw::editor::EditorTransaction transaction;
            _text        = sw::string{ text };
            _interaction = interaction;
            _history.getEditRecorder().notifyEdited( "Drag" );
        }

        /** @brief 위젯이 풀린 프레임입니다(`flushDocumentInteraction`). */
        void releaseInFrame()
        {
            const sw::editor::EditorTransaction transaction;
            _interaction = sw::editor::EditInteraction::Commit;
            _history.flush();
        }
    };
} // namespace

/** @brief [DocumentCoalesceTest] 거래 구간 안의 끌기 세 프레임과 해제는 한 단계이고, 되돌리면 처음 글 · 다시 하면 끝 글이다 */
SW_TEST_CASE( DocumentCoalesceTest, TransactionScopedEditsCoalesce )
{
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &stack ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );

    DocumentCoalesceTestDocument document{ stack, "roughness=0.5" };

    document.editInFrame( "roughness=0.6", sw::editor::EditInteraction::Continuous );
    document.editInFrame( "roughness=0.7", sw::editor::EditInteraction::Continuous );
    document.editInFrame( "roughness=0.8", sw::editor::EditInteraction::Continuous );
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 0 } ); // 구간 동안은 기록하지 않는다
    SW_EXPECT_TRUE( document._history.isHolding() );

    document.releaseInFrame();
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 1 } );

    stack.undo();
    SW_EXPECT_TRUE( document._text == "roughness=0.5" );
    stack.redo();
    SW_EXPECT_TRUE( document._text == "roughness=0.8" );
}

/** @brief [DocumentCoalesceTest] 구간 밖의 편집은 편집마다 한 단계이고, 처음 글로 돌아온 구간은 단계를 남기지 않는다 */
SW_TEST_CASE( DocumentCoalesceTest, SpanReturningToStartRecordsNothing )
{
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &stack ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );

    DocumentCoalesceTestDocument document{ stack, "a" };

    document.editInFrame( "b", sw::editor::EditInteraction::Commit );
    document.editInFrame( "c", sw::editor::EditInteraction::Commit );
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 2 } );

    document.editInFrame( "d", sw::editor::EditInteraction::Continuous );
    document.editInFrame( "c", sw::editor::EditInteraction::Continuous ); // 끌다가 구간 전 값으로 돌아왔다
    document.releaseInFrame();
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 2 } );
}

/** @brief [DocumentCoalesceTest] 기록은 문서 패널이 답한 스택(미리보기 창의 스택)에 가고 작업 공간 스택에는 가지 않는다 — 그 창의 Ctrl+Z 가 되돌린다 */
SW_TEST_CASE( DocumentCoalesceTest, RecordGoesToTheDocumentStack )
{
    sw::CommandStack workspaceStack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &workspaceStack ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );

    sw::CommandStack previewStack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    DocumentCoalesceTestDocument document{ previewStack, "before" };

    document.editInFrame( "after", sw::editor::EditInteraction::Continuous );
    document.releaseInFrame();
    SW_EXPECT_EQUAL( previewStack.getCommandCount(), size_t{ 1 } );
    SW_EXPECT_EQUAL( workspaceStack.getCommandCount(), size_t{ 0 } );

    previewStack.undo();
    SW_EXPECT_TRUE( document._text == "before" );
}

/** @brief [DocumentCoalesceTest] 끄는 동안의 알림은 문서 전체를 직렬화하지 않는다 — 구간의 시작 한 번(그리고 끝의 `finish` 한 번)뿐이다(감사 E-9: 타일맵 512² 칠하기가 프레임마다 MB 단위였다) */
SW_TEST_CASE( DocumentCoalesceTest, HeldSpanCapturesOnlyAtStart )
{
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &stack ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );

    DocumentCoalesceTestDocument document{ stack, "tile=0" };

    for ( char frame = '1'; frame <= '9'; ++frame )
    {
        sw::string text{ "tile=" };
        text += frame;
        document.editInFrame( text, sw::editor::EditInteraction::Continuous );
    }
    SW_EXPECT_EQUAL( document._captureCount, uint32{ 1 } ); // 첫 프레임이 구간을 열 때만
    SW_EXPECT_TRUE( document._history.isHolding() );

    document.releaseInFrame();
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 1 } );
    stack.undo();
    SW_EXPECT_TRUE( document._text == "tile=0" );
}

SW_TEST_FILE_END()
