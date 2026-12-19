#include "pch.h"

#include "Editor/Common/Workspace/Undo/UndoRecorder.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Common/Workspace/Undo/UndoStep.h"

namespace sw::editor
{
    UndoRecorder::UndoRecorder( CommandStack& stack )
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
        , _lastVersion{ 0 }
        , _editStep{ 0 }
        , _savedEditStep{ 0 }
        , _nextEditStep{ 1 }
        , _bHolding{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    UndoRecorder::~UndoRecorder()
    {
        _pInteraction->reset();
        _pOwner.reset(); // 주인이 사라지며 스택이 이 기록기의 명령을 뺀다(명령이 쥔 `this` 를 부르지 않게 다른 멤버보다 먼저)
    }

    void UndoRecorder::push( string_view label, const Delegate<bool()>& undo, const Delegate<bool()>& redo, uint64 heldBytes )
    {
        const uint64          stepBefore = _editStep;
        const uint64          stepAfter  = _nextEditStep++;
        CommandStack::Command command;
        command._label = string{ label };
        // 감싼 델리게이트(64 B)는 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
        command._undo              = UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pUndo = make_shared<const Delegate<bool()>>( undo ), stepBefore]()
                     {
            if ( ( *pUndo )() == false )
                return false; // 문서는 그대로다 — 편집 단계도 그대로 둔다
            _editStep = stepBefore;
            return true;
        } ),
                                                              *_pOwner, heldBytes ); // 명령이 쥔 바이트는 한 번만 센다
        command._redo              = UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pRedo = make_shared<const Delegate<bool()>>( redo ), stepAfter]()
                     {
            if ( ( *pRedo )() == false )
                return false;
            _editStep = stepAfter;
            return true;
        } ),
                                                              *_pOwner, 0u );
        const uint64 versionBefore = _stack.getVersion();
        _stack.push( std::move( command ) );
        _lastVersion = _stack.getVersion() != versionBefore ? _stack.getVersion() : 0; // 스택이 버렸거나 거래 안에 쌓았으면 거둘 명령이 없다(`cancelLast`)
        _editStep    = stepAfter;                                                      // 스택이 명령을 버렸어도 모델은 고쳐졌다
    }

    void UndoRecorder::markUnsaved()
    {
        _editStep = _nextEditStep++;
    }

    void UndoRecorder::clear()
    {
        setHolding( false ); // 쥔 구간의 전 값은 옛 문서의 것이다
        unique_ptr<UndoStepOwner> pReleased = std::move( _pOwner );
        _pOwner                             = make_unique<UndoStepOwner>();
        pReleased.reset(); // 앞 주인이 사라지며 그 명령이 스택에서 빠진다(다른 기록기의 명령은 남는다)
        _lastVersion = 0;
    }

    void UndoRecorder::cancelLast()
    {
        const bool bUndone = _lastVersion != 0 && _stack.getVersion() == _lastVersion && _stack.undo();
        if ( bUndone == false )
            return;
        _stack.discardRedo();
        _lastVersion = 0;
    }

    void UndoRecorder::bindEdit( Delegate<void()> captureBefore, Delegate<void( string_view )> pushBefore, InteractionDelegate readInteraction )
    {
        _captureBefore   = std::move( captureBefore );
        _pushBefore      = std::move( pushBefore );
        _readInteraction = std::move( readInteraction );
    }

    void UndoRecorder::flush()
    {
        const bool bNothingToFlush = isHolding() == false || ( _readInteraction.isBound() && _readInteraction() == EditInteraction::Continuous );
        if ( bNothingToFlush )
            return;
        pushHeld( _heldLabel );
    }

    void UndoRecorder::setHolding( bool bHolding )
    {
        if ( bHolding == isHolding() )
            return;
        _bHolding = bHolding ? SW_TRUE : SW_FALSE;
        if ( bHolding )
        {
            *_pInteraction = _stack.openInteraction();
            return;
        }
        _heldLabel.clear();
        _pInteraction->reset();
    }

    void UndoRecorder::beginEdit()
    {
        SW_ASSERT( _captureBefore.isBound() && _pushBefore.isBound() ); // 모델이 `bindEdit` 하지 않았다
        if ( isHolding() == false )
            _captureBefore(); // 쥔 구간의 전 값은 구간 첫 편집의 것이다
    }

    void UndoRecorder::finishEdit( string_view label )
    {
        if ( _readInteraction.isBound() && _readInteraction() == EditInteraction::Continuous )
        {
            _heldLabel = string{ label };
            setHolding( true );
            return;
        }
        pushHeld( label );
    }

    void UndoRecorder::pushHeld( string_view label )
    {
        const string heldLabel{ label }; // 놓기가 `_heldLabel` 을 비운다(@p label 이 그것일 수 있다)
        setHolding( false );             // 올리기 전에 닫는다 — 다음 Ctrl+Z 가 이 단계를 되돌린다
        _pushBefore( heldLabel );
    }
} // namespace sw::editor
