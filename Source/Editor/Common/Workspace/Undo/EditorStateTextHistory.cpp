#include "pch.h"

#include "Editor/Common/Workspace/Undo/EditorStateTextHistory.h"

namespace sw::editor
{
    EditorStateTextHistory::EditorStateTextHistory( CommandStack& stack, InteractionDelegate readInteraction )
        : _stack{ stack }
        , _pOwner{ make_unique<UndoStepOwner>() }
        , _interaction{}
        , _span{}
        , _source{}
        , _readInteraction{ std::move( readInteraction ) }
        , _recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [this]( string_view label )
    { notifyEdited( label ); } ) }
    {
        SW_ASSERT( _readInteraction.isBound() );
    }

    EditorStateTextHistory::~EditorStateTextHistory()
    {
        _interaction.reset();
        _pOwner.reset(); // 주인이 사라지며 이 기록의 단계가 빌린 스택에서 빠진다
    }

    void EditorStateTextHistory::selectSource( const EditorStateTextSource& source )
    {
        finishSpan( EditInteraction::Commit );
        _source = source;
        resetBaseline();
    }

    void EditorStateTextHistory::notifyEdited( string_view label )
    {
        if ( _source._capture.isBound() == false )
            return;
        const optional<DocumentEdit> edit = _span.notifyEdited( label, _readInteraction(), [this]()
        { return _source._capture(); } );
        syncInteraction();
        if ( edit.has_value() )
            record( *edit );
    }

    void EditorStateTextHistory::flush()
    {
        finishSpan( _readInteraction() );
    }

    void EditorStateTextHistory::finishSpan( EditInteraction interaction )
    {
        if ( interaction == EditInteraction::Continuous || _span.isHolding() == false )
            return;
        const optional<DocumentEdit> edit = _span.finish( _source._capture() );
        syncInteraction(); // 기록 전에 닫는다 — 다음 Ctrl+Z 가 이 단계를 되돌린다
        if ( edit.has_value() )
            record( *edit );
    }

    void EditorStateTextHistory::resetBaseline()
    {
        _span.resetBaseline( _source._capture.isBound() ? _source._capture() : string{} );
        syncInteraction();
    }

    void EditorStateTextHistory::pushStep( string_view label, const Delegate<void()>& undo, const Delegate<void()>& redo, uint64 heldBytes )
    {
        CommandStack::Command command;
        command._label = string{ label };
        command._undo  = UndoStep::makeTransient( undo, *_pOwner, heldBytes );
        command._redo  = UndoStep::makeTransient( redo, *_pOwner, heldBytes );
        _stack.push( std::move( command ) );
    }

    void EditorStateTextHistory::clear()
    {
        _source = {};
        resetBaseline();
        unique_ptr<UndoStepOwner> pReleased = std::move( _pOwner );
        _pOwner                             = make_unique<UndoStepOwner>();
        pReleased.reset(); // 앞 주인이 사라지며 그 단계가 스택에서 빠진다(같은 스택의 문서 글 단계는 남는다)
    }

    void EditorStateTextHistory::record( const DocumentEdit& edit )
    {
        CommandStack::Command command;
        command._label = edit._label;
        command._undo  = makeRestoreStep( edit._pBefore );
        command._redo  = makeRestoreStep( edit._pAfter );
        _stack.push( std::move( command ) );
    }

    UndoStep EditorStateTextHistory::makeRestoreStep( const shared_ptr<const string>& pText )
    {
        const Delegate<void( string_view )> restore = _source._restore;
        return UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [this, restore, pText]()
        {
            restore( *pText );
            resetBaseline(); // 되돌린 뒤의 글이 다음 편집의 "전" 이다
        } ),
                                        *_pOwner, static_cast<uint64>( pText->size() ) );
    }

    void EditorStateTextHistory::syncInteraction()
    {
        const bool bHolding = _span.isHolding();
        if ( bHolding == _interaction.isOpen() )
            return;
        if ( bHolding )
            _interaction = _stack.openInteraction();
        else
            _interaction.reset();
    }
} // namespace sw::editor
