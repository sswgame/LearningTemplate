#include "pch.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

namespace sw
{
    namespace
    {
        struct CommandStackInternal
        {
            /** @brief 기록 형식의 판입니다. 명령 · 단계의 모양이 바뀌면 올린다(옛 판의 기록은 버린다). */
            static constexpr FormatDesc kSaveFormat{ "EDUN", 1 };

            static void writeStep( Archive& archive, const editor::UndoStep& step )
            {
                archive << step._functionHash;
                archive << step._arguments;
            }

            [[nodiscard]] static bool readStep( Archive& archive, editor::UndoStep& outStep )
            {
                archive >> outStep._functionHash;
                archive >> outStep._arguments;
                return archive.isOk();
            }

            static void writeCommand( Archive& archive, const CommandStack::Command& cmd )
            {
                archive.writeString( cmd._label );
                const uint32 childCount = cmd._listChild != nullptr ? static_cast<uint32>( cmd._listChild->size() ) : 0u;
                archive << childCount;
                if ( childCount > 0 )
                {
                    for ( const CommandStack::Command& child : *cmd._listChild )
                    {
                        writeCommand( archive, child );
                    }
                    return;
                }
                writeStep( archive, cmd._undo );
                writeStep( archive, cmd._redo );
            }

            /** @brief 명령 하나의 최소 바이트입니다(이름표 길이 + 자식 수). */
            static constexpr uint32 kMinCommandBytes = sizeof( uint32 ) * 2;

            [[nodiscard]] static bool readCommand( Archive& archive, CommandStack::Command& outCommand )
            {
                uint32 childCount{ 0 };
                string loadedLabel = archive.readString();
                if ( archive.isError() )
                    return false;
                outCommand._label = std::move( loadedLabel );
                childCount        = archive.readCount( kMinCommandBytes );
                if ( archive.isError() )
                    return false;
                if ( childCount > 0 )
                {
                    vector<CommandStack::Command> listChild( childCount );
                    for ( CommandStack::Command& child : listChild )
                    {
                        if ( readCommand( archive, child ) == false )
                            return false;
                    }
                    outCommand._listChild = sw::make_shared<const vector<CommandStack::Command>>( std::move( listChild ) );
                    return true;
                }
                return readStep( archive, outCommand._undo ) && readStep( archive, outCommand._redo );
            }

            /** @brief 맡길 수 있는 명령만 쓰고, 위치(@p index)는 그 앞에 남은 수로 맞춰 쓴다. */
            static void writeList( Archive& archive, const vector<CommandStack::Command>& listCommand, size_t index,
                                   bool ( *isPersistable )( const CommandStack::Command& ) )
            {
                uint32 keptCount{ 0 };
                uint32 keptBeforeIndex{ 0 };
                for ( size_t commandIndex = 0; commandIndex < listCommand.size(); ++commandIndex )
                {
                    if ( isPersistable( listCommand[commandIndex] ) == false )
                        continue;
                    ++keptCount;
                    if ( commandIndex < index )
                        ++keptBeforeIndex;
                }
                archive << keptCount << keptBeforeIndex;
                for ( const CommandStack::Command& cmd : listCommand )
                {
                    if ( isPersistable( cmd ) == false )
                        continue;
                    // 표지는 스택에 오른 명령에만 있다(거래 안쪽 명령에는 적지 않는다). 그래서 맨 위 명령만 싣는다.
                    archive << cmd._bOutsideDocument;
                    writeCommand( archive, cmd );
                }
            }

            [[nodiscard]] static bool readList( Archive& archive, vector<CommandStack::Command>& outListCommand, size_t& outIndex )
            {
                uint32 count{ 0 };
                uint32 index{ 0 };
                count = archive.readCount( kMinCommandBytes );
                if ( archive.isError() )
                    return false;
                archive >> index;
                if ( archive.isOk() == false || index > count )
                    return false;
                outListCommand.resize( count );
                for ( CommandStack::Command& cmd : outListCommand )
                {
                    bool bOutsideDocument{ false };
                    if ( ( archive >> bOutsideDocument ).isOk() == false || readCommand( archive, cmd ) == false )
                        return false;
                    cmd._bOutsideDocument = bOutsideDocument;
                }
                outIndex = index;
                return true;
            }
        };
    } // namespace

    CommandStack::CommandStack( const UndoBufferLimit& limit )
        : _limit{ limit }
        , _history{}
        , _suspended{}
        , _listPendingTransactionCommand{}
        , _objectEditListener{}
        , _transactionLabel{}
        , _empty{}
        , _nextVersion{ 1 }
        , _transactionDepth{ 0 }
        , _interactionDepth{ 0 }
        , _bIsExecuting{ SW_FALSE }
        , _bHistorySuspended{ SW_FALSE }
        , _bPendingDocumentEdit{ SW_FALSE }
        , _pAlive{ sw::make_shared<CommandStack*>( this ) }
        , _listOwnerSubscription{}
    {
        SW_ASSERT( limit._maxCommandCount > 0 && limit._maxBytes > 0 ); // 0 이면 기록이 남지 않는다 — 설정 값이 틀렸다
    }

    CommandStack::~CommandStack()
    {
        *_pAlive = nullptr; // 남은 상호작용 핸들은 이제 아무것도 하지 않는다
    }

    void ScopedCommandStackInteraction::reset()
    {
        if ( _pStack == nullptr )
            return;
        if ( *_pStack != nullptr )
            ( *_pStack )->closeInteraction();
        _pStack.reset();
    }

    ScopedCommandStackInteraction CommandStack::openInteraction()
    {
        ++_interactionDepth;
        return ScopedCommandStackInteraction{ _pAlive };
    }

    void CommandStack::subscribeOwners( const Command& cmd )
    {
        for ( const editor::UndoStep* pStep : { &cmd._undo, &cmd._redo } )
        {
            if ( pStep->_pOwner == nullptr )
                continue;
            const uint64 ownerID     = pStep->_ownerID;
            const bool   bSubscribed = ContainerUtil::containsIf( _listOwnerSubscription, [ownerID]( const OwnerSubscription& subscription )
            { return subscription._ownerID == ownerID; } );
            if ( bSubscribed == false )
                _listOwnerSubscription.push_back( OwnerSubscription{ ownerID, pStep->_pOwner->subscribeReleased( SW_DELEGATE_METHOD( editor::UndoStepOwner::ReleasedDelegate, &CommandStack::onOwnerReleased, this ) ) } );
        }
        if ( cmd._listChild != nullptr )
        {
            for ( const Command& child : *cmd._listChild )
            {
                subscribeOwners( child );
            }
        }
    }

    void CommandStack::onOwnerReleased( uint64 ownerID )
    {
        (void)removeOwnedBy( ownerID );
        // 알림 안에서 구독을 놓는다 — 이 주인은 다시 알리지 않는다(사라지는 중이다).
        VectorUtil::removeIf( _listOwnerSubscription, [ownerID]( const OwnerSubscription& subscription )
        { return subscription._ownerID == ownerID; } );
    }

    void CommandStack::push( Command cmd )
    {
        pushVersioned( std::move( cmd ), true );
    }

    void CommandStack::pushOutsideDocument( Command cmd )
    {
        pushVersioned( std::move( cmd ), false );
    }

    void CommandStack::pushAssetEdit( Command cmd )
    {
        if ( _bHistorySuspended == SW_FALSE )
        {
            pushVersioned( std::move( cmd ), false );
            return;
        }
        if ( isExecutable( cmd ) == false || _bIsExecuting )
            return;
        // shortcut: 플레이 중에는 열린 거래에 묶지 않아 한 거래의 파일 편집 여럿이 단계 여럿이 된다. 플레이 중에 파일 둘을 한 거래로 고치는 명령이 생기면 묶음도 가른다.
        subscribeOwners( cmd );
        append( _suspended, std::move( cmd ), false );
    }

    void CommandStack::pushVersioned( Command cmd, bool bDocumentEdit )
    {
        if ( isExecutable( cmd ) == false || _bIsExecuting )
            return;
        subscribeOwners( cmd );

        if ( _transactionDepth != 0 )
        {
            _listPendingTransactionCommand.push_back( std::move( cmd ) );
            if ( bDocumentEdit )
                _bPendingDocumentEdit = SW_TRUE;
            return;
        }

        append( _history, std::move( cmd ), bDocumentEdit );
    }

    void CommandStack::append( History& inoutHistory, Command cmd, bool bDocumentEdit )
    {
        vector<Command>& inoutListCommand = inoutHistory._listCommand;
        if ( inoutHistory._index < inoutListCommand.size() )
            inoutListCommand.erase( inoutListCommand.begin() + static_cast<std::ptrdiff_t>( inoutHistory._index ), inoutListCommand.end() );

        const uint64 version = bDocumentEdit ? _nextVersion++ : inoutHistory.getVersion();
        inoutListCommand.push_back( std::move( cmd ) );
        inoutListCommand.back()._version          = version;
        inoutListCommand.back()._bOutsideDocument = bDocumentEdit == false;
        ++inoutHistory._index;
        evictOverLimit( inoutHistory );
    }

    void CommandStack::markSavePoint()
    {
        History& history      = getSavePointHistory();
        history._savedVersion = history.getVersion();
    }

    bool CommandStack::isAtSavePoint() const
    {
        const History& history = getSavePointHistory();
        return history.getVersion() == history._savedVersion;
    }

    void CommandStack::markUnsaved()
    {
        getSavePointHistory()._savedVersion = _nextVersion++;
    }

    uint64 CommandStack::measureHeldBytes( const Command& cmd )
    {
        uint64 bytes = static_cast<uint64>( cmd._label.size() ) + cmd._undo.getHeldBytes() + cmd._redo.getHeldBytes();
        if ( cmd._listChild != nullptr )
        {
            for ( const Command& child : *cmd._listChild )
            {
                bytes += measureHeldBytes( child );
            }
        }
        return bytes;
    }

    void CommandStack::evictOverLimit( History& inoutHistory ) const
    {
        vector<Command>& inoutListCommand = inoutHistory._listCommand;
        // 기록 전체를 센다 — 명령 수가 한도(수백) 안이라 push 마다 세도 싸고, 따로 든 합계가 빼기 · 비우기 · 맡김 길과 어긋날 일이 없다.
        uint64 totalBytes{ 0 };
        for ( const Command& cmd : inoutListCommand )
        {
            totalBytes += measureHeldBytes( cmd );
        }
        size_t dropCount{ 0 };
        // 가장 새 명령 하나는 남긴다 — 그 하나가 바이트 한도보다 커도 방금 한 편집은 되돌릴 수 있어야 한다.
        const auto isOverLimit = [&]()
        { return inoutListCommand.size() - dropCount > _limit._maxCommandCount || totalBytes > _limit._maxBytes; };
        while ( inoutListCommand.size() - dropCount > 1 && isOverLimit() )
        {
            totalBytes -= measureHeldBytes( inoutListCommand[dropCount] );
            ++dropCount;
        }
        if ( dropCount == 0 )
            return;
        inoutHistory._baseVersion = inoutListCommand[dropCount - 1]._version; // 밀린 명령까지 적용한 상태가 이제 기록의 시작이다
        inoutListCommand.erase( inoutListCommand.begin(), inoutListCommand.begin() + static_cast<std::ptrdiff_t>( dropCount ) );
        inoutHistory._index = inoutHistory._index > dropCount ? inoutHistory._index - dropCount : 0;
    }

    void CommandStack::beginTransaction( string_view label )
    {
        // 중첩 호출은 가장 바깥 트랜잭션에 합친다. 여기서 목록을 비우면 바깥이 쌓아 둔 기록이 사라진다.
        if ( _transactionDepth == 0 )
        {
            _transactionLabel = label;
            _listPendingTransactionCommand.clear();
            _bPendingDocumentEdit = SW_FALSE;
        }
        else if ( _transactionLabel.empty() )
        {
            _transactionLabel = label; // 이름 없는 바깥 구간(명령 레지스트리가 연 것)은 안쪽 구간의 이름을 단다 — 명령이 스스로 지은 이름이 남는다
        }
        ++_transactionDepth;
    }

    void CommandStack::endTransaction()
    {
        if ( _transactionDepth == 0 )
            return;

        // 가장 바깥이 끝날 때만 실제로 커밋한다.
        --_transactionDepth;
        if ( _transactionDepth != 0 )
            return;

        const bool bDocumentEdit = _bPendingDocumentEdit;
        _bPendingDocumentEdit    = SW_FALSE;
        if ( _listPendingTransactionCommand.empty() )
            return;

        // 트랜잭션 레이블은 명령이 몇 개든 그 트랜잭션의 이름이다("Move 3 objects" 로 묶었는데 명령이 하나여도 그 이름).
        if ( _listPendingTransactionCommand.size() == 1 )
        {
            Command singleCommand = std::move( _listPendingTransactionCommand[0] );
            _listPendingTransactionCommand.clear();
            if ( _transactionLabel.empty() == false )
                singleCommand._label = _transactionLabel;
            pushVersioned( std::move( singleCommand ), bDocumentEdit );
            return;
        }

        Command compoundCommand;
        compoundCommand._label     = _transactionLabel.empty() == false
                                       ? _transactionLabel
                                       : _listPendingTransactionCommand[0]._label;
        compoundCommand._listChild = sw::make_shared<const vector<Command>>( std::move( _listPendingTransactionCommand ) );
        _listPendingTransactionCommand.clear();
        pushVersioned( std::move( compoundCommand ), bDocumentEdit );
    }

    void CommandStack::cancelTransaction()
    {
        // 취소는 중첩 깊이와 무관하게 전체 트랜잭션을 버린다.
        _transactionDepth = 0;
        _transactionLabel.clear();
        _listPendingTransactionCommand.clear();
        _bPendingDocumentEdit = SW_FALSE;
    }

    void CommandStack::closeInteraction()
    {
        SW_ASSERT( _interactionDepth != 0 ); // 핸들 하나가 한 번 닫는다
        if ( _interactionDepth != 0 )
            --_interactionDepth;
    }

    bool CommandStack::canUndo() const
    {
        return _history._index > 0 && isEditOpen() == false;
    }

    bool CommandStack::canRedo() const
    {
        return _history._index < _history._listCommand.size() && isEditOpen() == false;
    }

    bool CommandStack::undo()
    {
        // 열린 편집(거래 · 상호작용)이 있으면 거절한다 — 입구(Ctrl+Z · History · 시나리오)가 몇이든 스택 하나가 막는다(감사 E-2).
        if ( canUndo() == false || _bIsExecuting )
            return false;
        _bIsExecuting       = SW_TRUE;
        const bool bApplied = execute( _history._listCommand[_history._index - 1], true );
        _bIsExecuting       = SW_FALSE;
        if ( bApplied == false )
        {
            SW_LOG_ERROR_ID( "CommandStack.UndoNotApplied", "Undo of '%#' could not be applied - the history stays where it was", _history._listCommand[_history._index - 1]._label.c_str() );
            return false;
        }
        --_history._index;
        return true;
    }

    void CommandStack::discardRedo()
    {
        if ( _bIsExecuting || _history._index >= _history._listCommand.size() )
            return;
        _history._listCommand.erase( _history._listCommand.begin() + static_cast<std::ptrdiff_t>( _history._index ), _history._listCommand.end() );
    }

    bool CommandStack::redo()
    {
        if ( canRedo() == false || _bIsExecuting )
            return false;
        _bIsExecuting       = SW_TRUE;
        const bool bApplied = execute( _history._listCommand[_history._index], false );
        _bIsExecuting       = SW_FALSE;
        if ( bApplied == false )
        {
            SW_LOG_ERROR_ID( "CommandStack.RedoNotApplied", "Redo of '%#' could not be applied - the history stays where it was", _history._listCommand[_history._index]._label.c_str() );
            return false;
        }
        ++_history._index;
        return true;
    }

    void CommandStack::notifyObjectEdit( const ObjectEditEvent& event ) const
    {
        if ( _objectEditListener.isBound() )
            _objectEditListener.get()( event );
    }

    uint32 CommandStack::removeOwnedBy( uint64 ownerID )
    {
        uint32 droppedCount = dropOwnedBy( _history, ownerID );
        droppedCount += dropOwnedBy( _suspended, ownerID );
        size_t keptPendingCount{ 0 };
        for ( size_t pendingIndex = 0; pendingIndex < _listPendingTransactionCommand.size(); ++pendingIndex )
        {
            if ( isOwnedBy( _listPendingTransactionCommand[pendingIndex], ownerID ) )
            {
                ++droppedCount;
                continue;
            }
            if ( keptPendingCount != pendingIndex )
                _listPendingTransactionCommand[keptPendingCount] = std::move( _listPendingTransactionCommand[pendingIndex] );
            ++keptPendingCount;
        }
        _listPendingTransactionCommand.resize( keptPendingCount );
        return droppedCount;
    }

    uint32 CommandStack::dropOwnedBy( History& inoutHistory, uint64 ownerID )
    {
        vector<Command>& inoutListCommand = inoutHistory._listCommand;
        const bool       bWasAtSavePoint  = inoutHistory.getVersion() == inoutHistory._savedVersion;
        uint32           droppedCount{ 0 };
        size_t           keptCount{ 0 };
        size_t           keptBeforeIndex{ 0 };
        for ( size_t commandIndex = 0; commandIndex < inoutListCommand.size(); ++commandIndex )
        {
            if ( isOwnedBy( inoutListCommand[commandIndex], ownerID ) )
            {
                ++droppedCount;
                continue;
            }
            if ( commandIndex < inoutHistory._index )
                ++keptBeforeIndex;
            if ( keptCount != commandIndex )
                inoutListCommand[keptCount] = std::move( inoutListCommand[commandIndex] );
            ++keptCount;
        }
        inoutListCommand.resize( keptCount );
        inoutHistory._index      = keptBeforeIndex;
        const uint64 keptVersion = inoutHistory.getVersion();
        if ( bWasAtSavePoint )
            inoutHistory._savedVersion = keptVersion;
        else if ( keptVersion == inoutHistory._savedVersion )
            inoutHistory._savedVersion = _nextVersion++; // 빠진 명령의 편집은 상태에 남았다. 아래 명령이 맨 위가 됐다고 저장 지점으로 보면 미저장을 놓친다
        return droppedCount;
    }

    bool CommandStack::execute( const Command& cmd, bool bUndo )
    {
        if ( cmd._listChild != nullptr )
        {
            const vector<Command>& listChild = *cmd._listChild;
            const size_t           count     = listChild.size();
            // 차례: redo 는 앞에서 뒤로, undo 는 뒤에서 앞으로. step 번째 실행이 안쪽 명령 몇 번인지 푼다.
            const auto childAt = [&listChild, count, bUndo]( size_t step ) -> const Command&
            { return listChild[bUndo ? count - 1 - step : step]; };
            for ( size_t step = 0; step < count; ++step )
            {
                if ( execute( childAt( step ), bUndo ) )
                    continue;
                // 적용한 안쪽 명령을 반대 방향으로 되돌린다. 되돌리기도 지면 묶음 상태를 알 수 없어 오류만 남긴다.
                for ( size_t applied = step; applied > 0; --applied )
                {
                    const Command& child = childAt( applied - 1 );
                    if ( execute( child, bUndo == false ) )
                        continue;
                    SW_LOG_ERROR_ID( "CommandStack.RollbackFailed", "'%#' could not be rolled back after a step of '%#' failed - the document may differ from the history", child._label.c_str(),
                                     cmd._label.c_str() );
                }
                return false;
            }
            return true;
        }

        editor::UndoStepContext context{ *this }; // 처리기가 이 스택에 알린다(전역 실행 중 칸을 두지 않는다)
        return ( bUndo ? cmd._undo : cmd._redo ).execute( context );
    }

    bool CommandStack::isOwnedBy( const Command& cmd, uint64 ownerID )
    {
        if ( cmd._undo._ownerID == ownerID || cmd._redo._ownerID == ownerID )
            return true;
        if ( cmd._listChild == nullptr )
            return false;
        for ( const Command& child : *cmd._listChild )
        {
            if ( isOwnedBy( child, ownerID ) )
                return true;
        }
        return false;
    }

    bool CommandStack::isPersistable( const Command& cmd )
    {
        if ( cmd._listChild != nullptr )
        {
            for ( const Command& child : *cmd._listChild )
            {
                if ( isPersistable( child ) == false )
                    return false;
            }
            return true;
        }
        return cmd._undo.isPersistable() && cmd._redo.isPersistable();
    }

    void CommandStack::save( Archive& outArchive ) const
    {
        outArchive.writeFormatHeader( CommandStackInternal::kSaveFormat );
        CommandStackInternal::writeList( outArchive, _history._listCommand, _history._index, &CommandStack::isPersistable );
        outArchive << _bHistorySuspended;
        CommandStackInternal::writeList( outArchive, _suspended._listCommand, _suspended._index, &CommandStack::isPersistable );
    }

    bool CommandStack::load( Archive& archive )
    {
        // 열린 트랜잭션 · 상호작용은 지금 기록의 "전" 을 쥐었다. 그 동안 기록을 바꾸면 닫을 때 다른 기록에 단계를 올린다.
        if ( isEditOpen() )
            return false;
        // 새 목록에 읽고 다 읽었을 때만 바꾼다. 스택은 생존 표지 · 처리기 · 한도를 쥐어 기본값 스택(`StagedRead`)에서 옮길 수 없다.
        History    history;
        History    suspended;
        bool       bSuspended{ false };
        const bool bLoaded = archive.validateFormatHeader( CommandStackInternal::kSaveFormat ).has_value() &&
                             CommandStackInternal::readList( archive, history._listCommand, history._index ) && ( archive >> bSuspended ).isOk() &&
                             CommandStackInternal::readList( archive, suspended._listCommand, suspended._index );
        if ( bLoaded == false )
            return false;
        // 편집이 닫혀 있어 묶음 칸은 비었다. 남은 것은 `clear` 처럼 기록 시작을 새 저장 지점으로 삼는 일이다.
        // 판 번호는 쓰지 않는다(이 인스턴스의 것이다). 읽은 명령에 새로 매기고, 저장 지점은 잇지 않는다.
        // 문서 밖 명령은 올릴 때(`pushVersioned`)처럼 아래 번호를 잇는다. 새 번호를 주면 리로드 뒤 에셋 서술 편집이 문서 미저장으로 센다.
        for ( History* pHistory : { &history, &suspended } )
        {
            pHistory->_baseVersion  = _nextVersion++;
            pHistory->_savedVersion = pHistory->_baseVersion;
            uint64 belowVersion     = pHistory->_baseVersion;
            for ( Command& cmd : pHistory->_listCommand )
            {
                cmd._version = cmd._bOutsideDocument ? belowVersion : _nextVersion++;
                belowVersion = cmd._version;
            }
        }
        _history           = std::move( history );
        _suspended         = std::move( suspended );
        _bHistorySuspended = bSuspended;
        return true;
    }

    bool CommandStack::isExecutable( const Command& cmd )
    {
        const bool bHasBothSteps = cmd._undo.isBound() && cmd._redo.isBound();
        const bool bIsCompound   = cmd._listChild != nullptr && cmd._listChild->empty() == false;
        return bHasBothSteps || bIsCompound;
    }

    void CommandStack::clear()
    {
        _listPendingTransactionCommand.clear();
        _transactionLabel.clear();
        _transactionDepth      = 0;
        _bPendingDocumentEdit  = SW_FALSE;
        _history               = History{};
        _history._baseVersion  = _nextVersion++;
        _history._savedVersion = _history._baseVersion;
    }

    void CommandStack::suspendHistory()
    {
        _suspended         = std::move( _history );
        _bHistorySuspended = SW_TRUE;
        clear();
    }

    void CommandStack::resumeHistory()
    {
        clear();
        if ( _bHistorySuspended == false )
            return;
        _history           = std::move( _suspended );
        _suspended         = History{};
        _bHistorySuspended = SW_FALSE;
    }

    const string& CommandStack::peekUndoLabel() const
    {
        if ( _history._index == 0 ) // 이름은 열린 편집과 무관하다(메뉴 글이 끌기 동안 깜빡이지 않게)
            return _empty;
        return _history._listCommand[_history._index - 1]._label;
    }

    const string& CommandStack::peekRedoLabel() const
    {
        if ( _history._index >= _history._listCommand.size() )
            return _empty;
        return _history._listCommand[_history._index]._label;
    }

    void CommandStack::jumpTo( size_t targetIndex )
    {
        // 재진입 플래그를 여기서도 본다. undo/redo 콜백 안에서 부르면 아래 `undo()` 가 그 플래그 때문에 아무것도 하지 않아 `_history._index` 가
        // 줄지 않고 `while` 이 끝나지 않는다.
        if ( _bIsExecuting || isEditOpen() )
            return;

        if ( targetIndex > _history._listCommand.size() )
            targetIndex = _history._listCommand.size();

        // 거절되면(단계가 편집을 열었다) 멈춘다 — `_history._index` 가 줄지 않으면 `while` 이 끝나지 않는다.
        while ( _history._index > targetIndex && undo() )
        {
        }
        while ( _history._index < targetIndex && redo() )
        {
        }
    }
} // namespace sw
