#include "pch.h"

#include "Editor/Base/Workspace/Undo/EditorDocument.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"
#include "Editor/Base/Workspace/Undo/EditorUndoCommands.h"

namespace sw::editor
{
    EditorDocument::EditorDocument( const UndoBufferLimit& limit )
        : _pStack{ make_unique<CommandStack>( limit ) }
        , _writer{ AssetWriteBaseline::Captured }
        , _pTextHistory{ make_unique<EditSnapshotHistory<string>>( *_pStack ) }
        , _mapCopyTextHash{}
        , _pContent{ nullptr }
        , _assetsMovedSubscription{}
        , _assetPath{}
        , _acceptedPath{}
        , _pendingPath{}
        , _savingPath{}
        , _movedText{}
        , _lastCaptureMicroseconds{ 0 }
        , _bRead{ SW_FALSE }
        , _bReadFailed{ SW_FALSE }
        , _bMovedUnsaved{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    EditorDocument::~EditorDocument() = default;

    // 되돌리기 · 미저장
    bool EditorDocument::isEditOpen() const
    {
        return _pStack->isEditOpen();
    }

    bool EditorDocument::isUnsaved() const
    {
        return _pStack->isAtSavePoint() == false || _pTextHistory->isHolding();
    }

    void EditorDocument::markSaved()
    {
        _pStack->markSavePoint();
    }

    void EditorDocument::markUnsaved()
    {
        _pStack->markUnsaved();
    }

    bool EditorDocument::canUndo() const
    {
        return EditorUndoCommands::canUndo( *_pStack );
    }

    bool EditorDocument::canRedo() const
    {
        return EditorUndoCommands::canRedo( *_pStack );
    }

    bool EditorDocument::undo()
    {
        return EditorUndoCommands::undo( *_pStack );
    }

    bool EditorDocument::redo()
    {
        return EditorUndoCommands::redo( *_pStack );
    }

    // 자동 저장 사본
    bool EditorDocument::isCopyWritten( string_view copyID, uint64 textHash ) const
    {
        const auto written = _mapCopyTextHash.find( string{ copyID } );
        return written != _mapCopyTextHash.end() && written->second == textHash;
    }

    void EditorDocument::confirmCopy( string_view copyID, uint64 textHash )
    {
        _mapCopyTextHash[string{ copyID }] = textHash;
    }

    vector<string> EditorDocument::takeStaleCopies( const vector<string>& listKeptID )
    {
        vector<string> listStaleID;
        if ( isReadFailed() )
            return listStaleID;
        for ( const auto& [copyID, textHash] : _mapCopyTextHash )
        {
            if ( VectorUtil::contains( listKeptID, copyID ) == false )
                listStaleID.push_back( copyID );
        }
        for ( const string& copyID : listStaleID )
        {
            _mapCopyTextHash.erase( copyID );
        }
        return listStaleID;
    }

    void EditorDocument::removeCopy( string_view path )
    {
        _pContent->removeCopy( path );
        _mapCopyTextHash.erase( string{ path } );
    }

    // 에셋 문서
    void EditorDocument::linkContent( IEditorDocumentContent& content, bool bReadOnOpen )
    {
        SW_ASSERT( _pContent == nullptr );
        _pContent = &content;
        _bRead    = bReadOnOpen ? SW_FALSE : SW_TRUE;
        bindTextSource();
        EditorAssetPathSubsystem* const pAssetPath = editor::EditorSubsystem::findSubsystem<EditorAssetPathSubsystem>(); // 셸 없는 테스트는 옮김도 없다
        if ( pAssetPath != nullptr )
            _assetsMovedSubscription = pAssetPath->getAssetsMovedDelegate().add( SW_DELEGATE_METHOD( EditorAssetsMovedDelegate, &EditorDocument::followAssetMove, this ) );
    }

    void EditorDocument::bindTextSource()
    {
        EditSnapshotHistory<string>::Source source;
        source._capture = SW_DELEGATE_LAMBDA( Delegate<string()>, [this]()
        {
            const Stopwatch stopwatch; // 차이 저장의 판정 근거(편집당 1 ms) — 구간의 끝과 단발 편집에서만 만든다
            string          text     = _pContent->captureText();
            _lastCaptureMicroseconds = static_cast<uint64>( stopwatch.getElapsed().toNanoseconds() / constant::time::kNanosecondsPerMicrosecond );
            return text;
        } );
        source._apply   = SW_DELEGATE_LAMBDA( Delegate<bool( const string& )>, [this]( const string& text )
        { return _pContent->applyText( text ); } );
        _pTextHistory->selectSource( std::move( source ) );
    }

    void EditorDocument::followAssetMove( const EditorAssetMoveEvent& event )
    {
        const string previousPath = _assetPath;
        for ( const EditorAssetMoveEvent::IDMove& move : event._listMove )
        {
            _pContent->onAssetMoved( move._oldID, move._newID );
        }
        for ( const EditorAssetMoveEvent::IDMove& move : event._listMove )
        {
            if ( _assetPath == move._oldID )
                _assetPath = move._newID;
        }
        if ( previousPath != _assetPath )
        {
            // 자동 저장 사본은 문서의 GUID 로 적혀 새 자리를 따라간다. 정체성이 없는 문서의 사본만 옛 id 로 남아 지운다 — 미저장이면 다음 주기가 새 id 로 다시 쓴다.
            removeCopy( previousPath );
            // 내용을 든 쪽의 경로(저장할 자리)도 새 자리여야 한다 — 새 자리에서 다시 읽어 맞추고, 미저장이면 편집한 글을 그 위에 얹는다(`finishRead`).
            // 글이 없는 미저장 문서는 얹을 수 없어 계획이 거절했다(`EditorOpenDocument::_bFollowsMove`).
            if ( isReadFailed() == false )
            {
                if ( isRead() ) // 다시 읽기 앞에 또 옮겼으면 처음 옮길 때의 글이 그대로다
                {
                    _movedText     = _pContent->captureText();
                    _bMovedUnsaved = _pContent->isUnsaved() ? SW_TRUE : SW_FALSE;
                }
                _bRead = SW_FALSE;
            }
        }
        // 깨끗한 참조 문서는 디스크에서 고친 글을 다시 읽는다. 읽기는 창의 다음 그리기가 한다(옮기기는 다른 창의 그리기 안에서 돈다). 미저장 참조자는 계획이 거절해 여기 오지 않는다.
        const bool bRewritten   = _assetPath.empty() == false && VectorUtil::contains( event._listRewrittenID, _assetPath );
        const bool bCleanOpened = isReadFailed() == false && _pContent->isUnsaved() == false;
        if ( bRewritten && bCleanOpened )
            _bRead = SW_FALSE;
    }

    bool EditorDocument::isNewPath( string_view focusedPath ) const
    {
        const string& current = _acceptedPath.empty() ? _assetPath : _acceptedPath;
        return focusedPath.empty() == false && focusedPath != string_view{ current };
    }

    void EditorDocument::requestSwitch( string_view focusedPath )
    {
        _pendingPath = string{ focusedPath };
    }

    void EditorDocument::restoreFocus() const
    {
        if ( EditorAssetPathSubsystem* const pAssetPath = editor::EditorSubsystem::findSubsystem<EditorAssetPathSubsystem>() )
            pAssetPath->setFocusedAssetPath( _assetPath.c_str() );
    }

    void EditorDocument::acceptPath( string_view focusedPath )
    {
        string accepted = _pendingPath.empty() ? string{ focusedPath } : std::move( _pendingPath );
        _pendingPath.clear();
        if ( accepted.empty() )
            return;
        _acceptedPath = std::move( accepted );
        _movedText.clear();
        _bMovedUnsaved = SW_FALSE;
        // 앞 문서의 글 단계를 뺀다 — 남기면 다른 문서로 바꾼 뒤 Ctrl+Z 가 앞 문서의 구간을 지금 글에 붙여 문서가 깨진 채 dirty 가 된다
        _pTextHistory->clearSource();
        bindTextSource();
        _bRead       = SW_FALSE;
        _bReadFailed = SW_FALSE;
        markSaved();
    }

    string EditorDocument::getNextReadPath() const
    {
        const string& path = _acceptedPath.empty() ? _assetPath : _acceptedPath;
        return path.empty() ? _pContent->getDefaultPath() : path;
    }

    bool EditorDocument::read( EditorDocumentPreparedRead prepared )
    {
        // 읽을 경로는 여기서 한 번 정해 넘긴다. 열린 경로는 읽기 결과를 본 뒤에만 바꾼다.
        string path = getNextReadPath();
        _acceptedPath.clear();
        // 저장이 덮을 연 파일은 이것 하나다 — 다른 자리에 쓰는 저장은 빈 자리에만 만든다(`validateSaveTarget`).
        vector<AssetReadBaseline> listBaseline;
        if ( prepared._baseline.has_value() )
        {
            listBaseline.push_back( *prepared._baseline );
        }
        else if ( path.empty() == false )
        {
            const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( path );
            if ( diskPath.has_value() )
                listBaseline.emplace_back( *diskPath );
        }
        if ( _pContent->loadContent( path ) == ReadResult::Invalid )
        {
            failRead( path );
            return false;
        }
        _assetPath = std::move( path );
        finishRead( listBaseline, std::move( prepared._text ) );
        return true;
    }

    void EditorDocument::failRead( string_view path )
    {
        const bool bKeepPrevious = _assetPath.empty() == false && string_view{ _assetPath } != path;
        if ( bKeepPrevious == false )
            _assetPath = string{ path }; // 되돌릴 앞 문서가 없다 — 다시 읽기가 이 파일을 다시 읽는다
        _bRead       = SW_TRUE;
        _bReadFailed = SW_TRUE;
        markSaved();
        SW_LOG_WARNING_ID( "EditorDocumentPanel.CouldNotLoadSaving", "%# could not load '%#' (%#) - saving is disabled so the file is not overwritten", _pContent->getTitle(), path,
                           "malformed or newer format" );
        // 포커스도 앞 문서로 되돌린다 — 남기면 다음 그리기가 같은 파일을 새 포커스로 보고 다시 읽는다
        if ( bKeepPrevious )
            restoreFocus();
    }

    void EditorDocument::finishRead( const vector<AssetReadBaseline>& listBaseline, optional<string>&& preparedText )
    {
        _bRead                     = SW_TRUE;
        _bReadFailed               = SW_FALSE;
        const string movedText     = std::move( _movedText );
        const bool   bMovedUnsaved = _bMovedUnsaved == SW_TRUE && movedText.empty() == false;
        _movedText.clear();
        _bMovedUnsaved = SW_FALSE;
        markSaved();
        if ( movedText.empty() )
            clearHistory();
        if ( preparedText.has_value() )
        {
            _pTextHistory->resetBaseline( std::move( *preparedText ) );
            _pTextHistory->markBaselineSaved();
        }
        else
        {
            syncTextBaseline();
        }
        for ( const AssetReadBaseline& baseline : listBaseline )
        {
            _writer.acceptRead( baseline );
        }
        // 디스크의 글로 (다시) 읽었다 — 앞 편집의 사본은 낡았다(저장 안 함 · 다시 읽기). 복구 청이 이 문서면 사본 글을 되돌리기와 같은 길로 적용해 dirty 로 둔다(감사 E-1).
        removeCopy( _assetPath );
        string     restoredText;
        const bool bRestored = _assetPath.empty() == false && _pContent->takeRestoreText( _assetPath, restoredText );
        // 사본 · 옮기기 앞 편집을 적용하지 못하면 문서는 디스크 글 그대로다(적용 쪽이 이유를 남긴다). 그 아래 판정은 지금 글로 보므로 따로 가지 않는다.
        bool bApplied = true;
        if ( bRestored )
            bApplied = restoreText( restoredText );
        else if ( bMovedUnsaved )
            bApplied = restoreText( movedText ); // 옮기기 앞의 미저장 편집
        if ( bApplied == false )
            SW_LOG_WARNING_ID( "EditorDocumentPanel.PendingTextNotApplied", "%# could not apply the autosave copy or the unsaved edits of '%#' - showing the file on disk", _pContent->getTitle(), _assetPath );
        // 옮기기만 한 문서는 글이 그대로라 되돌리기 기록을 잇는다. 글이 달라졌으면(사본 · 옮기며 고친 참조) 쥔 단계는 앞 글의 구간이라 버린다.
        const bool bTextChanged = movedText.empty() == false && ( bRestored || _pContent->captureText() != movedText );
        if ( bTextChanged )
            clearHistory();
        // 사본 · 옮기기 앞 편집은 단계 없이 얹었다. 디스크 글과 다르면 저장할 때까지 미저장이다(비우기가 저장 지점을 되살리므로 그 뒤에 둔다).
        const bool bPendingApplied = bRestored || bMovedUnsaved;
        if ( bPendingApplied && _pContent->captureText() != _pTextHistory->getSaved() )
            markUnsaved();
    }

    bool EditorDocument::prepareSave()
    {
        const bool bNeedsMovedRead = _bMovedUnsaved == SW_TRUE && isRead() == false;
        if ( bNeedsMovedRead )
            (void)read(); // 진 읽기는 저장을 막는다(`isReadFailed`)
        // 쓰기 전에 자리를 잡아 둔다 — 쓰고 나면 내용을 든 쪽의 답이 바뀔 수 있다(캐릭터 창은 소켓 표가 깨끗해지면 연 문서를 답한다)
        _savingPath = _pContent->getSavePath();
        // 읽지 못한 문서는 `isReadFailed` 가 막는다 — 쓰지 않을 저장에 "자리에 파일이 있다" 를 알리지 않는다
        return isReadFailed() || validateSaveTarget( _savingPath );
    }

    void EditorDocument::finishSave()
    {
        // 다른 이름 저장이 성공했다 — 새 파일이 열린 문서다. 되돌리기 기록은 같은 문서의 것이라 잇는다(언리얼 Save As 도 편집기를 새 에셋으로 이어 연다).
        const string savedPath = std::move( _savingPath );
        _savingPath.clear();
        if ( savedPath.empty() == false && savedPath != _assetPath )
        {
            removeCopy( _assetPath ); // 옛 파일의 사본은 이제 이 문서의 것이 아니다
            _assetPath = savedPath;
            restoreFocus(); // 포커스가 옛 파일에 남으면 다음 그리기가 그것을 새 문서로 보고 다시 연다
        }
        syncTextBaseline(); // 저장한 글이 새 기준이다 — 안 그러면 앞 글로 되돌렸을 때 디스크와 달라도 "저장됨" 으로 보인다
        // 저장한 원본이 사본보다 새것이다 — 남기면 다음 기동이 이미 저장한 일을 복구하라고 묻는다(씬 자동 저장의 `onSceneSaved` 와 같다)
        removeCopy( _assetPath );
        AssetHotReloadSubsystem* const pHotReload = editor::EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>(); // 컨텍스트 없는 테스트는 감시도 없다
        if ( _assetPath.empty() == false && pHotReload != nullptr )
            pHotReload->applySavedAsset( _assetPath );
    }

    bool EditorDocument::validateSaveTarget( string_view path ) const
    {
        if ( path.empty() || path == string_view{ _assetPath } )
            return true;
        const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( path );
        return diskPath.has_value() == false || AssetWriter::validateCreate( *diskPath ); // 풀지 못한 자리는 저장 자신이 이유를 남기고 진다
    }

    void EditorDocument::applyPendingRestore()
    {
        // 복원할 문서가 이미 열려 있으면 읽기가 다시 오지 않는다 — 그 자리에서 사본 글을 되돌릴 수 있는 편집 한 단계로 적용한다(감사 E-1).
        string restoredText;
        if ( hasReadAsset() == false || _pContent->takeRestoreText( _assetPath, restoredText ) == false )
            return;
        const string before = _pContent->captureText();
        if ( restoreText( restoredText ) == false )
        {
            SW_LOG_WARNING_ID( "EditorDocumentPanel.AutosaveCopyNotApplied", "%# could not apply the autosave copy of '%#' - the document is left as it was", _pContent->getTitle(), _assetPath );
            return;
        }
        _pTextHistory->recordEdit( before, restoredText, "Restore Autosave Copy" ); // 글이 같으면 올리지 않는다
    }

    void EditorDocument::syncTextBaseline()
    {
        _pTextHistory->resetBaseline();     // 문서를 다시 읽었거나 저장했다 — 쥔 구간의 기준선이 없다
        _pTextHistory->markBaselineSaved(); // 같은 글이다 — 문서 전체를 두 번 직렬화하지 않는다
    }

    void EditorDocument::clearHistory()
    {
        _pStack->clear();
    }

    bool EditorDocument::restoreText( string_view text )
    {
        const bool bApplied = _pContent->applyText( text );
        _pTextHistory->resetBaseline(); // 미저장은 스택의 판이 정한다 — 되돌리기로 저장한 판에 오면 깨끗하다
        return bApplied;
    }

    expected<void> EditorDocument::validateUndoRoundTrip()
    {
        if ( isRead() == false || isReadFailed() )
            return unexpected( Error{ Error::Type::NotFound, "no document is loaded in the panel", _pContent->getTitle() } );
        const string before = _pContent->captureText();
        if ( before.empty() )
            return unexpected( Error{ Error::Type::Unsupported, "the panel has no document text undo (captureDocumentText is empty)", _pContent->getTitle() } );
        if ( restoreText( before ) == false ) // 되돌리기 단계가 부르는 그 길이다
            return unexpected( Error{ Error::Type::InvalidArgument, "the panel could not apply its own document text - undo would fail", _assetPath } );
        if ( _pContent->captureText() != before )
            return unexpected( Error{ Error::Type::InvalidArgument, "applying the document text and capturing it again gives other text - undo would not restore the document", _assetPath } );
        return {};
    }
} // namespace sw::editor
