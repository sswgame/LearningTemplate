// 문서 패널의 그리기(열기 막대 · 열기 팝업 · 문서 바꾸기 확인)와 문서 상태 · 읽기 · 저장 · 되돌리기입니다.
#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Editor/Base/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Base/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Base/Commands/Scene/EditorAutosaveCommands.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    void EditorDocumentPanel::updateFocusedDocument()
    {
        applyPendingAutosaveRestore();
        if ( _bConfirmSwitch == SW_TRUE )
        {
            drawUnsavedDocumentPopup();
            return;
        }

        if ( hasNewFocusedDocument() == false )
            return;

        if ( isDocumentDirty() )
        {
            _pendingFocusPath = string{ getMatchingFocusedPath() };
            _bConfirmSwitch   = SW_TRUE;
            drawUnsavedDocumentPopup();
            return;
        }

        acceptFocusedDocument();
    }

    void EditorDocumentPanel::drawDocumentOpenBar( const utf8* pMarkPrefix )
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Open" ) } ) )
        {
            // 열 때 한 번 모은다 — 에디터의 에셋 색인에서 읽는다(디스크를 걷지 않는다).
            collectOpenCandidates();
            _openFilter.clear();
            _openShownFilter.reset();
            EditorInputGUI::openPopup( "##DocumentOpen" );
        }
        EditorAutomationTags::recordFormat( "%#.open", pMarkPrefix );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "DocumentOpen" ) );
        drawOpenDocumentPopup( pMarkPrefix );

        ImGui::SameLine();
        const utf8* pPreview = _loadedAssetPath.empty() ? SW_LOCKEY( "EdCommon", "NoDocument" ) : _loadedAssetPath.c_str();
        ImGui::SetNextItemWidth( -1.0f );
        string openPath;
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##RecentDocuments", pPreview ) )
        {
            if ( _listRecentPath.empty() )
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoRecentDocuments" ) );
            for ( const string& path : _listRecentPath )
            {
                if ( EditorWidgets::drawSelectable( { path.c_str(), path == _loadedAssetPath } ) )
                    openPath = path;
            }
        }
        if ( openPath.empty() == false )
            requestOpenDocument( openPath );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "RecentDocuments" ) );
    }

    bool EditorDocumentPanel::drawDocumentFileButton( EditorDocumentFileAction action, const utf8* pMarkPrefix, const utf8* pTooltip, EditorButtonType shape )
    {
        // 패널마다 단추 · 동작 · 표지 · 툴팁을 따로 적으면 저장 단추 하나가 저장 길을 건너뛰기 쉽다(못 읽은 문서 덮어쓰기). 언리얼 FAssetEditorToolkit 의 Save · Reload 도구 줄 자리다.
        const bool bSave    = action == EditorDocumentFileAction::Save;
        const bool bIcon    = shape == EditorButtonType::Icon;
        bool       bPressed = false;
        if ( bIcon )
            bPressed = EditorWidgets::drawInlineButton( { EditorButtonType::Icon, bSave ? "##documentSave" : "##documentReload", false, bSave ? SW_EDITOR_ICON( "Save" ) : SW_EDITOR_ICON( "Refresh" ), pTooltip } );
        else
            bPressed = EditorWidgets::drawInlineButton( { EditorButtonType::Text, bSave ? SW_LOCKEY( "EdVerb", "Save" ) : SW_LOCKEY( "EdVerb", "Reload" ) } );
        EditorAutomationTags::recordFormat( bSave ? "%#.save" : "%#.reload", pMarkPrefix );
        if ( bIcon == false && pTooltip != nullptr )
            EditorWidgets::drawTooltip( pTooltip );
        if ( bPressed && bSave )
            (void)saveDocumentAndClearDirty(); // 실패하면 dirty 가 남고 까닭은 상태 줄 · 로그에 있다
        else if ( bPressed )
            reloadDocument();
        return bPressed;
    }

    void EditorDocumentPanel::drawOpenDocumentPopup( const utf8* pMarkPrefix )
    {
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##DocumentOpen" );
        if ( popupScope.isOpen() == false )
            return;
        StringBuilder<constant::buffer::kMax128> markPrefix;
        markPrefix.appendFormat( "%#.open.", pMarkPrefix );
        if ( ImGui::IsWindowAppearing() )
            ImGui::SetKeyboardFocusHere();
        StringBuilder<constant::buffer::kMax256> searchMark;
        searchMark.appendFormat( "%#search", markPrefix.view() );
        constexpr float32 kSearchFieldColumns = 52.0f; ///< 글자 칸 수
        EditorWidgets::drawSearchField( "##DocumentOpenSearch", _openFilter, SW_LOCKEY( "EdCommon", "SearchAssetsHint" ), EditorWidth::columns( kSearchFieldColumns ), false, searchMark.c_str() );

        const EditorListFilter filter{ _openFilter.c_str() };
        // 후보는 에셋 수천이 될 수 있다 — 필터가 바뀔 때만 거르고 보이는 줄만 그린다.
        if ( _openShownFilter.has_value() == false || *_openShownFilter != filter.getText() )
        {
            _openShownFilter = string{ filter.getText() };
            _listOpenShown.clear();
            for ( size_t candidateIndex = 0; candidateIndex < _listOpenCandidate.size(); ++candidateIndex )
            {
                if ( filter.matchesAny( { string_view{ _listOpenCandidate[candidateIndex] } } ) )
                    _listOpenShown.push_back( static_cast<uint32>( candidateIndex ) );
            }
        }
        string            openPath;
        EditorVirtualList virtualList( static_cast<int32>( _listOpenShown.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 shownIndex = virtualList.getBegin(); shownIndex < virtualList.getEnd(); ++shownIndex )
            {
                const string& path = _listOpenCandidate[_listOpenShown[static_cast<size_t>( shownIndex )]];
                if ( EditorWidgets::drawSelectable( { path.c_str(), path == _loadedAssetPath } ) )
                    openPath = path;
                EditorAutomationTags::recordFormat( "%#%#", markPrefix.view(), PathUtil::getFileNamePart( path ) );
            }
        }
        if ( _listOpenShown.empty() )
        {
            if ( filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoAssetsOfType" ) );
        }
        if ( openPath.empty() == false )
        {
            requestOpenDocument( openPath );
            ImGui::CloseCurrentPopup();
        }
    }

    void EditorDocumentPanel::drawUnsavedDocumentPopup()
    {
        const EditorUnsavedChoice choice = EditorWidgets::drawUnsavedChangesModal( "##UnsavedDocumentSwitch", SW_LOCKEY( "EdText", "DocumentHasUnsavedChangesSwitchAnyway" ) );
        if ( choice == EditorUnsavedChoice::None )
            return;

        // 저장 순서는 기반 클래스가 정한다. 성공했을 때만 dirty 가 지워진다.
        const bool bActionRun = EditorSessionPolicy::applyUnsavedChoice(
            choice, [this]
        { return saveDocumentAndClearDirty(); }, [this]
        { clearDocumentDirty(); }, [this]
        { acceptFocusedDocument(); } );
        if ( bActionRun )
            return;
        _bConfirmSwitch = SW_FALSE;
        _pendingFocusPath.clear();
        if ( choice == EditorUnsavedChoice::Cancel )
            restoreFocusAfterCancel();
    }

    // 문서 상태 · 읽기 · 저장 · 되돌리기(ImGui 없음)
    void EditorDocumentPanel::requestOpenDocument( string_view assetPath )
    {
        editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().setFocusedAssetPath( string{ assetPath }.c_str() );
    }

    void EditorDocumentPanel::collectOpenCandidates()
    {
        // 열 때 한 번 모은다 — 에디터의 에셋 색인에서 읽는다(디스크를 걷지 않는다).
        vector<EditorAssetIndexEntry> listEntry;
        EditorAssetClassifier::collectEntriesOnUIThread( editor::EditorSubsystem::getSubsystem<AssetPaths>(), listEntry );
        EditorDocumentPanel::collectCandidates( listEntry, _type, [this]( string_view path )
        { return canAcceptDocumentPath( path ); }, _listOpenCandidate );
    }

    void EditorDocumentPanel::restoreFocusAfterCancel()
    {
        EditorDocumentPanel::restoreWorkspaceFocusAfterCancel( editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>(), _loadedAssetPath );
    }

    EditorDocumentPanel::EditorDocumentPanel( const EditorAssetType& type, EditorDocumentLoadPolicy loadPolicy, EditorTextExtent initialSize )
        : EditorDocumentPanelBase{ initialSize }
        , _loadedAssetPath{}
        , _pendingFocusPath{}
        , _acceptedAssetPath{}
        , _savingAssetPath{}
        , _lastSavedDocumentText{}
        , _assetsMovedSubscription{}
        , _pTextHistory{ make_unique<EditSnapshotHistory<string>>( getDocumentCommandStack() ) }
        , _listRecentPath{}
        , _listOpenCandidate{}
        , _type{ type }
        , _openFilter{}
        , _bLoaded{ SW_FALSE }
        , _bConfirmSwitch{ SW_FALSE }
        , _bLoadFailed{ SW_FALSE }
        , _bMovedUnsaved{ SW_FALSE }
        , _reserved{ 0 }
        , _listOpenShown{}
        , _openShownFilter{}
        , _movedText{}
        , _lastCopyTextHash{ 0 }
    {
        _pTextHistory->bindBaseline( SW_DELEGATE_LAMBDA( UndoRecorder::InteractionDelegate, []()
        { return EditorWidgets::getEditInteraction(); } ) );
        bindTextSource();
        if ( loadPolicy == EditorDocumentLoadPolicy::OnFocus )
            _bLoaded = SW_TRUE;
        // 열린 문서의 에셋을 옮기면 경로가 따라가고, 글을 고친 참조 문서는 다시 읽는다 — 옛 id 로 남으면 다음 저장이 옛 자리에 파일을 다시 만들거나 고친 참조를 덮는다(감사 P0-4).
        EditorWorkspaceSubsystem* const pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>(); // 작업 공간 없는 패널 테스트는 옮김도 없다
        if ( pWorkspace != nullptr )
        {
            _assetsMovedSubscription = pWorkspace->getAssetsMovedDelegate().add(
                SW_DELEGATE_LAMBDA( EditorAssetsMovedDelegate, [this]( const EditorAssetMoveEvent& event )
            {
                for ( const EditorAssetMoveEvent::IDMove& move : event._listMove )
                {
                    onAssetMoved( move._oldID, move._newID );
                }
                const string previousPath       = _loadedAssetPath;
                const bool   bRewrittenReferrer = EditorDocumentPanel::applyAssetMove( event, _loadedAssetPath, _listRecentPath );
                if ( previousPath != _loadedAssetPath )
                {
                    // 자동 저장 사본은 문서의 GUID 로 적혀 새 자리를 따라간다. 정체성이 없는 문서의 사본만 옛 id 로 남아 지운다 — 미저장이면 다음 주기가 새 id 로 다시 쓴다.
                    EditorDocumentAutosaveEntry::remove( EditorAutosaveCommands::getSessionFolder(), previousPath );
                    _lastCopyTextHash = 0;
                    // 파생의 모델이 든 경로(저장할 자리)도 새 자리여야 한다 — 새 자리에서 다시 읽어 맞추고, 미저장이면 편집한 글을 그 위에 얹는다(`markDocumentLoaded`).
                    // 글이 없는 미저장 문서는 얹을 수 없어 계획이 거절했다(`EditorOpenDocument::_bFollowsMove`).
                    if ( _bLoadFailed == SW_FALSE )
                    {
                        if ( isDocumentLoaded() ) // 다시 읽기 앞에 또 옮겼으면 처음 옮길 때의 글이 그대로다
                        {
                            _movedText     = captureDocumentText();
                            _bMovedUnsaved = isDocumentDirty() ? SW_TRUE : SW_FALSE;
                        }
                        _bLoaded = SW_FALSE;
                    }
                }
                // 깨끗한 참조 문서는 디스크에서 고친 글을 다시 읽는다 — 옛 id 를 든 채 두면 다음 저장이 고친 참조를 옛 id 로 덮는다. 읽기는 다음 그리기의
                // `ensureDocumentLoaded` 가 한다(옮기기는 다른 창의 그리기 안에서 돈다). 미저장 참조자는 계획이 거절해 여기 오지 않는다.
                const bool bCleanLoaded = isDocumentDirty() == false && _bLoadFailed == SW_FALSE;
                if ( bRewrittenReferrer && bCleanLoaded )
                    _bLoaded = SW_FALSE;
            } ) );
        }
    }

    void EditorDocumentPanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        appendFileToSave( getSaveAssetPath(), outListPath );
    }

    bool EditorDocumentPanel::validateSaveAsTarget( string_view assetPath ) const
    {
        if ( assetPath == string_view( _loadedAssetPath ) )
            return true;
        vector<DiskPath> listPath;
        appendFileToSave( assetPath, listPath );
        return listPath.empty() || AssetWriter::validateCreate( listPath.front() ); // 풀지 못한 자리는 저장 자신이 이유를 남기고 진다
    }

    void EditorDocumentPanel::appendFileToSave( string_view path, vector<DiskPath>& outListPath )
    {
        if ( path.empty() )
            return;
        const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( path );
        if ( diskPath.has_value() )
            outListPath.push_back( *diskPath );
    }

    bool EditorDocumentPanel::prepareDocumentForSave()
    {
        if ( _bMovedUnsaved == SW_TRUE )
            ensureDocumentLoaded();
        // 쓰기 전에 자리를 잡아 둔다 — 쓰고 나면 파생의 답이 바뀔 수 있다(캐릭터 창은 소켓 표가 깨끗해지면 연 문서를 답한다)
        _savingAssetPath = getSaveAssetPath();
        // 읽지 못한 문서는 `canSaveDocument` 가 막는다 — 쓰지 않을 저장에 "자리에 파일이 있다" 를 알리지 않는다
        return _bLoadFailed == SW_TRUE || validateSaveAsTarget( _savingAssetPath );
    }

    bool EditorDocumentPanel::saveDocument( AssetWriter& writer )
    {
        const optional<DiskPath> diskPath = toDocumentDiskPath( getSaveAssetPath() );
        const string             text     = captureDocumentText();
        return diskPath.has_value() && text.empty() == false && writer.writeText( *diskPath, text ) == AssetWriteResult::Written;
    }

    void EditorDocumentPanel::onDocumentSaved()
    {
        // 다른 이름 저장이 성공했다 — 새 파일이 열린 문서다. 되돌리기 기록은 같은 문서의 것이라 잇는다(언리얼 Save As 도 편집기를 새 에셋으로 이어 연다).
        const string savedPath = std::move( _savingAssetPath );
        _savingAssetPath.clear();
        if ( savedPath.empty() == false && savedPath != _loadedAssetPath )
        {
            EditorDocumentAutosaveEntry::remove( EditorAutosaveCommands::getSessionFolder(), _loadedAssetPath ); // 옛 파일의 사본은 이제 이 문서의 것이 아니다
            _loadedAssetPath = savedPath;
            EditorDocumentPanel::rememberRecent( _listRecentPath, _loadedAssetPath, kMaxRecentDocumentCount );
            // 포커스가 옛 파일에 남으면 다음 그리기가 그것을 새 문서로 보고 다시 연다(작업 공간 없는 패널 테스트는 포커스도 없다)
            if ( EditorWorkspaceSubsystem* const pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>() )
                EditorDocumentPanel::restoreWorkspaceFocusAfterCancel( *pWorkspace, _loadedAssetPath );
        }
        syncDocumentUndoBaseline(); // 저장한 글이 새 기준이다 — 안 그러면 앞 글로 되돌렸을 때 디스크와 달라도 "저장됨" 으로 보인다
        // 저장한 원본이 사본보다 새것이다 — 남기면 다음 기동이 이미 저장한 일을 복구하라고 묻는다(씬 자동 저장의 `onSceneSaved` 와 같다)
        EditorDocumentAutosaveEntry::remove( EditorAutosaveCommands::getSessionFolder(), _loadedAssetPath );
        _lastCopyTextHash                         = 0;
        AssetHotReloadSubsystem* const pHotReload = editor::EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>(); // 컨텍스트 없는 패널 테스트는 감시도 없다
        if ( _loadedAssetPath.empty() == false && pHotReload != nullptr )
            pHotReload->applySavedAsset( _loadedAssetPath );
    }

    EditorDocumentPanel::~EditorDocumentPanel() = default; // 글 기록이 사라지며 그 단계가 문서 스택에서 빠진다(스택은 기반의 문서라 더 오래 산다)

    const DocumentEditRecorder& EditorDocumentPanel::getDocumentEditRecorder() const
    {
        return _pTextHistory->getEditRecorder();
    }

    void EditorDocumentPanel::bindTextSource()
    {
        EditSnapshotHistory<string>::Source source;
        source._capture = SW_DELEGATE_LAMBDA( Delegate<string()>, [this]()
        {
            const Stopwatch stopwatch; // 차이 저장의 판정 근거(편집당 1 ms) — 구간의 끝과 단발 편집에서만 만든다
            string          text     = captureDocumentText();
            _lastCaptureMicroseconds = static_cast<uint64>( stopwatch.getElapsed().toNanoseconds() / constant::time::kNanosecondsPerMicrosecond );
            return text;
        } );
        source._apply   = SW_DELEGATE_LAMBDA( Delegate<bool( const string& )>, [this]( const string& text )
        { return applyDocumentText( text ); } );
        _pTextHistory->selectSource( std::move( source ) );
    }

    optional<DiskPath> EditorDocumentPanel::toDocumentDiskPath( string_view assetPath )
    {
        if ( assetPath.empty() )
            return nullopt;
        return editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( assetPath );
    }

    bool EditorDocumentPanel::hasNewFocusedDocument() const
    {
        return EditorDocumentPanel::isNewFocus( getMatchingFocusedPath(), _acceptedAssetPath.empty() ? _loadedAssetPath : _acceptedAssetPath );
    }

    string_view EditorDocumentPanel::getMatchingFocusedPath() const
    {
        const string_view focused = editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().getFocusedAssetPath();
        return isDocumentPathAccepted( focused ) ? focused : string_view{};
    }

    bool EditorDocumentPanel::isDocumentPathAccepted( string_view assetPath ) const
    {
        return EditorAssetTypeRegistry::matches( _type, assetPath ) && canAcceptDocumentPath( assetPath ); // 빈 경로는 어느 종류에도 맞지 않는다
    }

    const utf8* EditorDocumentPanel::getPanelTitle() const
    {
        return EditorAssetTypeRegistry::getPanelTitle( _type );
    }

    void EditorDocumentPanel::acceptFocusedDocument()
    {
        const string_view focused = EditorDocumentPanel::chooseDocumentToAccept( _pendingFocusPath, getMatchingFocusedPath() );
        if ( focused.empty() )
            return;
        _acceptedAssetPath = string{ focused }; // 열린 경로는 읽기에 성공해야 바뀐다(`reloadDocument`)
        _movedText.clear();
        _bMovedUnsaved = SW_FALSE;
        // 앞 문서의 글 단계를 뺀다 — 남기면 다른 문서로 바꾼 뒤 Ctrl+Z 가 앞 문서의 구간을 지금 글에 붙여 문서가 깨진 채 dirty 가 된다
        _pTextHistory->clearSource();
        bindTextSource();
        _pendingFocusPath.clear();
        _bLoaded        = SW_FALSE;
        _bConfirmSwitch = SW_FALSE;
        _bLoadFailed    = SW_FALSE;
        clearDocumentDirty();
    }

    void EditorDocumentPanel::markDocumentLoaded( const vector<AssetReadBaseline>& listBaseline )
    {
        _bLoaded                   = SW_TRUE;
        _bLoadFailed               = SW_FALSE;
        const string movedText     = std::move( _movedText );
        const bool   bMovedUnsaved = _bMovedUnsaved == SW_TRUE && movedText.empty() == false;
        _movedText.clear();
        _bMovedUnsaved = SW_FALSE;
        clearDocumentDirty();
        if ( movedText.empty() )
            resetDocumentHistory();
        syncDocumentUndoBaseline();
        for ( const AssetReadBaseline& baseline : listBaseline )
        {
            getAssetWriter().acceptRead( baseline );
        }
        // 디스크의 글로 (다시) 읽었다 — 앞 편집의 사본은 낡았다(저장 안 함 · 다시 읽기). 복구 청이 이 문서면 사본 글을 되돌리기와 같은 길로 적용해 dirty 로 둔다(감사 E-1).
        EditorDocumentAutosaveEntry::remove( EditorAutosaveCommands::getSessionFolder(), _loadedAssetPath );
        _lastCopyTextHash = 0;
        string     restoredText;
        const bool bRestored = _loadedAssetPath.empty() == false && EditorAutosaveCommands::takePendingDocumentRestore( _loadedAssetPath, restoredText );
        // 사본 · 옮기기 앞 편집을 적용하지 못하면 문서는 디스크 글 그대로다(적용 쪽이 이유를 남긴다). 그 아래 판정은 지금 글로 보므로 따로 가지 않는다.
        bool bApplied = true;
        if ( bRestored )
            bApplied = restoreDocumentFromUndo( restoredText );
        else if ( bMovedUnsaved )
            bApplied = restoreDocumentFromUndo( movedText ); // 옮기기 앞의 미저장 편집
        if ( bApplied == false )
            SW_LOG_WARNING_ID( "EditorDocumentPanel.PendingTextNotApplied", "%# could not apply the autosave copy or the unsaved edits of '%#' - showing the file on disk", getPanelTitle(), _loadedAssetPath );
        // 옮기기만 한 문서는 글이 그대로라 되돌리기 기록을 잇는다. 글이 달라졌으면(사본 · 옮기며 고친 참조) 쥔 단계는 앞 글의 구간이라 버린다.
        const bool bTextChanged = movedText.empty() == false && ( bRestored || captureDocumentText() != movedText );
        if ( bTextChanged )
            resetDocumentHistory();
        // 사본 · 옮기기 앞 편집은 단계 없이 얹었다. 디스크 글과 다르면 저장할 때까지 미저장이다(비우기가 저장 지점을 되살리므로 그 뒤에 둔다).
        const bool bPendingApplied = bRestored || bMovedUnsaved;
        if ( bPendingApplied && captureDocumentText() != _lastSavedDocumentText )
            markDocumentDirty();
    }

    void EditorDocumentPanel::applyPendingAutosaveRestore()
    {
        // 복원할 문서가 이미 열려 있으면 읽기가 다시 오지 않는다 — 그 자리에서 사본 글을 되돌릴 수 있는 편집 한 단계로 적용한다(감사 E-1). 열려 있지 않은 문서는 읽은 직후(`markDocumentLoaded`)에 적용한다.
        string     restoredText;
        const bool bOpenDocument = isDocumentLoaded() && _bLoadFailed != SW_TRUE && _loadedAssetPath.empty() == false;
        if ( bOpenDocument == false || EditorAutosaveCommands::takePendingDocumentRestore( _loadedAssetPath, restoredText ) == false )
            return;
        const string before = captureDocumentText();
        if ( restoreDocumentFromUndo( restoredText ) == false )
        {
            SW_LOG_WARNING_ID( "EditorDocumentPanel.AutosaveCopyNotApplied", "%# could not apply the autosave copy of '%#' - the document is left as it was", getPanelTitle(), _loadedAssetPath );
            return;
        }
        _pTextHistory->recordEdit( before, restoredText, "Restore Autosave Copy" ); // 글이 같으면 올리지 않는다
    }

    DocumentAutosaveResult EditorDocumentPanel::takeAutosaveCopies( vector<EditorDocumentAutosaveEntry>& inoutListEntry )
    {
        const bool bHasUnsavedDocument = isDocumentDirty() && _bLoadFailed != SW_TRUE && _loadedAssetPath.empty() == false;
        if ( bHasUnsavedDocument == false )
            return DocumentAutosaveResult::Nothing;
        if ( _pTextHistory->isHolding() || EditorWidgets::getEditInteraction() == EditInteraction::Continuous )
            return DocumentAutosaveResult::Deferred; // 끄는 중간 상태를 사본으로 두지 않는다 — 다음 프레임에 다시 묻는다
        string       text     = captureDocumentText();
        const uint64 textHash = text.empty() ? 0u : ContentHash::computeBytesHash( { reinterpret_cast<const uint8*>( text.data() ), text.size() } );
        if ( textHash == 0 || textHash == _lastCopyTextHash )
            return DocumentAutosaveResult::Nothing; // 문서 글이 없는 패널이거나 디스크의 사본과 같다
        EditorDocumentAutosaveEntry entry{};
        entry._documentPath = _loadedAssetPath;
        entry._text         = std::move( text );
        entry._textHash     = textHash;
        inoutListEntry.push_back( std::move( entry ) );
        return DocumentAutosaveResult::Ready;
    }

    void EditorDocumentPanel::confirmAutosaveCopy( string_view documentPath, uint64 textHash )
    {
        if ( documentPath == string_view( _loadedAssetPath ) )
            _lastCopyTextHash = textHash;
    }

    void EditorDocumentPanel::markDocumentLoadFailed( string_view reason, string_view path )
    {
        _bLoaded     = SW_TRUE;
        _bLoadFailed = SW_TRUE;
        clearDocumentDirty();
        SW_LOG_WARNING_ID( "EditorDocumentPanel.CouldNotLoadSaving", "%# could not load '%#' (%#) - saving is disabled so the file is not overwritten", getPanelTitle(), path,
                           reason );
    }

    bool EditorDocumentPanel::isDocumentLoaded() const
    {
        return _bLoaded == SW_TRUE;
    }

    void EditorDocumentPanel::reloadDocument()
    {
        // 읽을 경로는 여기서 한 번 정해 파생에 넘긴다. 열린 경로는 읽기 결과를 본 뒤에만 바꾼다.
        // 첫 읽기(`EditorDocumentLoadPolicy::OnOpen`) · 그리기 전 Reload 도 포커스 문서를 연다(작업 공간 없는 패널 테스트는 포커스도 없다).
        const bool bNoDocument = _loadedAssetPath.empty() && _acceptedAssetPath.empty();
        if ( bNoDocument && editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>() != nullptr )
            acceptFocusedDocument();
        string path = _acceptedAssetPath.empty() ? _loadedAssetPath : std::move( _acceptedAssetPath );
        _acceptedAssetPath.clear();
        if ( path.empty() )
            path = getDefaultDocumentPath();
        // 저장이 덮을 연 파일은 이것 하나다 — 다른 자리에 쓰는 저장은 빈 자리에만 만든다(`validateSaveAsTarget`).
        vector<DiskPath> listPath;
        appendFileToSave( path, listPath );
        vector<AssetReadBaseline> listBaseline;
        for ( const DiskPath& diskPath : listPath )
        {
            listBaseline.emplace_back( diskPath );
        }
        const ReadResult result = loadDocument( path );
        if ( result == ReadResult::Invalid )
        {
            const bool bKeepPrevious = _loadedAssetPath.empty() == false && _loadedAssetPath != path;
            if ( bKeepPrevious == false )
                _loadedAssetPath = path; // 되돌릴 앞 문서가 없다 — Reload 가 이 파일을 다시 읽는다
            markDocumentLoadFailed( "malformed or newer format", path );
            // 파생이 읽기 앞에 상태를 비웠을 수 있어 저장은 막은 채 둔다. 포커스도 앞 문서로 되돌린다 — 남기면 다음 그리기가 같은 파일을 새 포커스로 보고 다시 읽는다
            // (작업 공간 없는 패널 테스트는 포커스도 없다).
            if ( bKeepPrevious )
            {
                if ( EditorWorkspaceSubsystem* const pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>() )
                    EditorDocumentPanel::restoreWorkspaceFocusAfterCancel( *pWorkspace, _loadedAssetPath );
            }
            return;
        }
        if ( path != _loadedAssetPath )
        {
            _loadedAssetPath = path;
            EditorDocumentPanel::rememberRecent( _listRecentPath, _loadedAssetPath, kMaxRecentDocumentCount );
        }
        markDocumentLoaded( listBaseline );
    }

    void EditorDocumentPanel::ensureDocumentLoaded()
    {
        if ( isDocumentLoaded() == false )
            reloadDocument();
    }

    void EditorDocumentPanel::resetDocumentHistory()
    {
        getDocumentCommandStack().clear();
    }

    bool EditorDocumentPanel::hasUnsavedEditsOutsideStack() const
    {
        return _pTextHistory->isHolding();
    }

    void EditorDocumentPanel::flushDocumentInteraction()
    {
        _pTextHistory->flush(); // 위젯을 놓은 프레임에 쥔 구간을 한 단계로 올린다(감사 P0-1)
    }

    void EditorDocumentPanel::syncDocumentUndoBaseline()
    {
        _lastSavedDocumentText = captureDocumentText();
        _pTextHistory->resetBaseline(); // 문서를 다시 읽었거나 저장했다 — 쥔 구간의 기준선이 없다
    }

    bool EditorDocumentPanel::restoreDocumentFromUndo( string_view text )
    {
        const bool bApplied = applyDocumentText( text );
        _pTextHistory->resetBaseline(); // 미저장은 스택의 판이 정한다 — 되돌리기로 저장한 판에 오면 깨끗하다
        return bApplied;
    }

    expected<void> EditorDocumentPanel::validateUndoRoundTrip()
    {
        if ( isDocumentLoaded() == false || isDocumentLoadFailed() )
            return unexpected( Error{ Error::Type::NotFound, "no document is loaded in the panel", getPanelTitle() } );
        const string before = captureDocumentText();
        if ( before.empty() )
            return unexpected( Error{ Error::Type::Unsupported, "the panel has no document text undo (captureDocumentText is empty)", getPanelTitle() } );
        if ( restoreDocumentFromUndo( before ) == false ) // 되돌리기 단계가 부르는 그 길이다
            return unexpected( Error{ Error::Type::InvalidArgument, "the panel could not apply its own document text - undo would fail", _loadedAssetPath } );
        if ( captureDocumentText() != before )
            return unexpected( Error{ Error::Type::InvalidArgument, "applying the document text and capturing it again gives other text - undo would not restore the document", _loadedAssetPath } );
        return {};
    }

    void EditorDocumentPanel::collectCandidates( const vector<EditorAssetIndexEntry>& listEntry, const EditorAssetType& type, const Delegate<bool( string_view )>& accept, vector<string>& outListPath )
    {
        outListPath.clear();
        for ( const EditorAssetIndexEntry& entry : listEntry )
        {
            if ( entry._type == type && accept( string_view{ entry._path } ) )
                outListPath.push_back( entry._path );
        }
        VectorUtil::sortUnique( outListPath );
    }

    void EditorDocumentPanel::rememberRecent( vector<string>& inoutListPath, string_view assetPath, size_t maxCount )
    {
        if ( assetPath.empty() )
            return;
        string path{ assetPath }; // 지우기 전에 복사한다 — @p assetPath 가 목록 안의 글을 가리킬 수 있다
        VectorUtil::removeValue( inoutListPath, path );
        inoutListPath.insert( inoutListPath.begin(), std::move( path ) );
        if ( inoutListPath.size() > maxCount )
            inoutListPath.resize( maxCount );
    }

    bool EditorDocumentPanel::isNewFocus( string_view focused, string_view loaded )
    {
        return focused.empty() == false && focused != loaded;
    }

    string_view EditorDocumentPanel::chooseDocumentToAccept( string_view pending, string_view focused )
    {
        return pending.empty() ? focused : pending;
    }

    bool EditorDocumentPanel::applyAssetMove( const EditorAssetMoveEvent& event, string& inoutLoaded, vector<string>& inoutListRecent )
    {
        for ( const EditorAssetMoveEvent::IDMove& move : event._listMove )
        {
            if ( inoutLoaded == move._oldID )
                inoutLoaded = move._newID;
            for ( string& recentPath : inoutListRecent )
            {
                if ( recentPath == move._oldID )
                    recentPath = move._newID;
            }
        }
        return inoutLoaded.empty() == false && VectorUtil::contains( event._listRewrittenID, inoutLoaded );
    }

    void EditorDocumentPanel::restoreWorkspaceFocusAfterCancel( EditorWorkspaceSubsystem& workspace, const string& loaded )
    {
        workspace.setFocusedAssetPath( loaded.c_str() );
    }
} // namespace sw::editor
