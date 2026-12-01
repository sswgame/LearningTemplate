#include "pch.h"

#include "Editor/Common/Workspace/Undo/SnapshotUndoRecorder.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Common/Workspace/Undo/UndoStep.h"

namespace sw::editor
{
    SnapshotUndoRecorder::SnapshotUndoRecorder( CommandStack& stack )
        : _stack{ stack }
        , _pOwner{ make_unique<UndoStepOwner>() }
        , _pEditRecorder{ make_unique<DocumentEditRecorder>( SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [this]( string_view label )
    { finishEdit( label ); } ),
                                                             SW_DELEGATE_LAMBDA( DocumentEditRecorder::BeginDelegate, [this]()
    { beginEdit(); } ) ) }
        , _pInteraction{ make_unique<CommandStackInteractionScope>() }
        , _captureBefore{}
        , _pushBefore{}
        , _readInteraction{}
        , _heldLabel{}
        , _lastCoalesceKey{}
        , _lastVersion{ 0 }
        , _editStep{ 0 }
        , _savedEditStep{ 0 }
        , _nextEditStep{ 1 }
        , _bHolding{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SnapshotUndoRecorder::~SnapshotUndoRecorder() = default; // 주인(`_pOwner`)이 사라지며 스택이 이 기록기의 명령을 뺀다

    bool SnapshotUndoRecorder::canCoalesce( string_view coalesceKey )
    {
        if ( coalesceKey.empty() || _lastVersion == 0 || string_view( _lastCoalesceKey ) != coalesceKey )
            return false;
        // 맨 위가 방금 올린 그 명령인지는 판 번호로 본다. 위치 · 수로 보면 되돌린 뒤 남이 올린 명령이나 한도로 밀린 스택의 남의 명령에 합쳤다.
        // 저장 지점의 명령에는 합치지 않는다. 합치면 편집 단계 번호가 그대로인 채 상태가 바뀌어 미저장을 놓친다.
        return _stack.getVersion() == _lastVersion && _stack.getCurrentIndex() == _stack.getCommandCount() && isUnsaved();
    }

    void SnapshotUndoRecorder::push( string_view label, string_view coalesceKey, const Delegate<void()>& undo, const Delegate<void()>& redo, uint64 heldBytes )
    {
        CommandStack::Command command;
        command._label             = string{ label };
        command._undo              = UndoStep::makeTransient( undo, *_pOwner, heldBytes );
        command._redo              = UndoStep::makeTransient( redo, *_pOwner, heldBytes );
        const uint64 versionBefore = _stack.getVersion();
        _stack.push( std::move( command ) );
        _lastCoalesceKey = string{ coalesceKey };
        _lastVersion     = _stack.getVersion() != versionBefore ? _stack.getVersion() : 0; // 스택이 버렸거나 거래 안에 쌓았으면 합칠 명령이 없다
        _editStep        = _nextEditStep++;                                                // 스택이 명령을 버렸어도 모델은 고쳐졌다
    }

    void SnapshotUndoRecorder::markUnsaved()
    {
        _editStep = _nextEditStep++;
        _lastCoalesceKey.clear();
    }

    void SnapshotUndoRecorder::enterEditStep( uint64 editStep )
    {
        _editStep = editStep;
        _lastCoalesceKey.clear(); // 되돌린 뒤의 편집은 다시 하기로 돌아온 명령에 합치지 않는다(그 명령의 편집 뒤 값은 이미 잡혔다)
    }

    void SnapshotUndoRecorder::endCoalescing()
    {
        _lastCoalesceKey.clear();
    }

    void SnapshotUndoRecorder::clear()
    {
        releaseHold(); // 쥔 구간의 전 값은 옛 문서의 것이다
        unique_ptr<UndoStepOwner> pReleased = std::move( _pOwner );
        _pOwner                             = make_unique<UndoStepOwner>();
        pReleased.reset(); // 앞 주인이 사라지며 그 명령이 스택에서 빠진다(다른 모델의 명령은 남는다)
        _lastCoalesceKey.clear();
        _lastVersion = 0;
    }

    void SnapshotUndoRecorder::cancelLast()
    {
        if ( _lastVersion == 0 || _stack.getVersion() != _lastVersion || _stack.undo() == false )
            return;
        _stack.discardRedo();
        _lastCoalesceKey.clear();
        _lastVersion = 0;
    }

    void SnapshotUndoRecorder::bindEdit( Delegate<void()> captureBefore, Delegate<void( string_view )> pushBefore, InteractionDelegate readInteraction )
    {
        _captureBefore   = std::move( captureBefore );
        _pushBefore      = std::move( pushBefore );
        _readInteraction = std::move( readInteraction );
    }

    void SnapshotUndoRecorder::flush()
    {
        if ( isHolding() == false || ( _readInteraction.isBound() && _readInteraction() == EditInteraction::Continuous ) )
            return;
        pushHeld( _heldLabel );
    }

    void SnapshotUndoRecorder::beginEdit()
    {
        SW_ASSERT( _captureBefore.isBound() && _pushBefore.isBound() ); // 모델이 `bind` 하지 않았다
        if ( isHolding() == false )
            _captureBefore(); // 쥔 구간의 전 값은 구간 첫 편집의 것이다
    }

    void SnapshotUndoRecorder::finishEdit( string_view label )
    {
        if ( _readInteraction.isBound() && _readInteraction() == EditInteraction::Continuous )
        {
            _heldLabel = string{ label };
            if ( isHolding() == false )
            {
                _bHolding      = SW_TRUE;
                *_pInteraction = _stack.openInteraction();
            }
            return;
        }
        pushHeld( label );
    }

    void SnapshotUndoRecorder::pushHeld( string_view label )
    {
        const string heldLabel{ label }; // `releaseHold` 가 `_heldLabel` 을 비운다(@p label 이 그것일 수 있다)
        releaseHold();                   // 올리기 전에 닫는다 — 다음 Ctrl+Z 가 이 단계를 되돌린다
        _pushBefore( heldLabel );
    }

    void SnapshotUndoRecorder::releaseHold()
    {
        _bHolding = SW_FALSE;
        _heldLabel.clear();
        _pInteraction->reset();
    }
} // namespace sw::editor
