#include "pch.h"

#include "Editor/Common/Workspace/Undo/SnapshotUndoRecorder.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/UndoStep.h"

namespace sw::editor
{
    SnapshotUndoRecorder::SnapshotUndoRecorder( CommandStack& stack )
        : _stack{ stack }
        , _pOwner{ make_unique<UndoStepOwner>() }
        , _lastCoalesceKey{}
        , _lastVersion{ 0 }
        , _editStep{ 0 }
        , _savedEditStep{ 0 }
        , _nextEditStep{ 1 }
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

    bool SnapshotUndoRecorder::undo()
    {
        _lastCoalesceKey.clear();
        return _stack.undo();
    }

    bool SnapshotUndoRecorder::redo()
    {
        _lastCoalesceKey.clear();
        return _stack.redo();
    }

    bool SnapshotUndoRecorder::canUndo() const
    {
        return _stack.canUndo();
    }

    bool SnapshotUndoRecorder::canRedo() const
    {
        return _stack.canRedo();
    }
} // namespace sw::editor
