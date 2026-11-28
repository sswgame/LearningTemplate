#include "pch.h"

#include "Editor/Common/Workspace/Undo/SnapshotUndoRecorder.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/EditorUndoHistorySubsystem.h"
#include "Editor/Common/Workspace/Undo/UndoStep.h"

namespace sw::editor
{
    SnapshotUndoRecorder::SnapshotUndoRecorder()
        : _pOwnStack{}
        , _pStack{ nullptr }
        , _pOwner{ make_unique<UndoStepOwner>() }
        , _lastCoalesceKey{}
        , _lastVersion{ 0 }
    {
    }

    SnapshotUndoRecorder::~SnapshotUndoRecorder()
    {
        _pOwner.reset(); // 주인이 먼저 사라져 스택이 이 기록기의 명령을 뺀다 — 자기 스택은 그 뒤에 사라진다
    }

    void SnapshotUndoRecorder::bindStack( CommandStack& stack )
    {
        if ( _pStack == &stack )
            return;
        clear();
        _pStack = &stack;
        _pOwnStack.reset();
    }

    CommandStack& SnapshotUndoRecorder::getStack()
    {
        if ( _pStack == nullptr )
        {
            _pOwnStack = make_unique<CommandStack>( EditorUndoHistorySubsystem::readConfiguredLimit( getEditorToolDefaults() ) );
            _pStack    = _pOwnStack.get();
        }
        return *_pStack;
    }

    bool SnapshotUndoRecorder::canCoalesce( string_view coalesceKey )
    {
        if ( coalesceKey.empty() || _pStack == nullptr || _lastVersion == 0 || string_view( _lastCoalesceKey ) != coalesceKey )
            return false;
        // 맨 위가 방금 올린 그 명령인지는 판 번호로 본다. 위치 · 수로 보면 되돌린 뒤 남이 올린 명령이나 한도로 밀린 스택의 남의 명령에 합쳤다.
        // 저장 지점의 명령에는 합치지 않는다. 합치면 판 번호가 그대로인 채 상태가 바뀌어 미저장을 놓친다.
        return _pStack->getVersion() == _lastVersion && _pStack->getCurrentIndex() == _pStack->getCommandCount() && _pStack->isAtSavePoint() == false;
    }

    void SnapshotUndoRecorder::push( string_view label, string_view coalesceKey, const Delegate<void()>& undo, const Delegate<void()>& redo, uint64 heldBytes )
    {
        CommandStack&         stack = getStack();
        CommandStack::Command command;
        command._label             = string{ label };
        command._undo              = UndoStep::makeTransient( undo, *_pOwner, heldBytes );
        command._redo              = UndoStep::makeTransient( redo, *_pOwner, heldBytes );
        const uint64 versionBefore = stack.getVersion();
        stack.push( std::move( command ) );
        _lastCoalesceKey = string{ coalesceKey };
        _lastVersion     = stack.getVersion() != versionBefore ? stack.getVersion() : 0; // 스택이 버렸거나 거래 안에 쌓았으면 합칠 명령이 없다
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
        if ( _pStack == nullptr || _lastVersion == 0 || _pStack->getVersion() != _lastVersion || _pStack->undo() == false )
            return;
        _pStack->discardRedo();
        _lastCoalesceKey.clear();
        _lastVersion = 0;
    }

    bool SnapshotUndoRecorder::undo()
    {
        _lastCoalesceKey.clear();
        return _pStack != nullptr && _pStack->undo();
    }

    bool SnapshotUndoRecorder::redo()
    {
        _lastCoalesceKey.clear();
        return _pStack != nullptr && _pStack->redo();
    }

    bool SnapshotUndoRecorder::canUndo() const
    {
        return _pStack != nullptr && _pStack->canUndo();
    }

    bool SnapshotUndoRecorder::canRedo() const
    {
        return _pStack != nullptr && _pStack->canRedo();
    }

    void SnapshotUndoRecorder::markSavePoint()
    {
        if ( _pStack != nullptr )
            _pStack->markSavePoint();
    }

    bool SnapshotUndoRecorder::isAtSavePoint() const
    {
        return _pStack == nullptr || _pStack->isAtSavePoint();
    }
} // namespace sw::editor
