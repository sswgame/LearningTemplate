// 문서 패널의 그리기(열기 막대 · 열기 팝업 · 문서 바꾸기 확인)입니다 — MVVM View. 문서 상태 · 읽기 · 되돌리기는 `Model/EditorDocumentPanelLifecycle.cpp` 다.
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorDocumentPanel.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Workspace/Play/EditorSessionPolicy.h"

#include "Engine/Localization/LocalizedText.h"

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
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Open" ) } ) )
        {
            // 열 때 한 번 모은다 — 에디터의 에셋 색인에서 읽는다(디스크를 걷지 않는다).
            collectOpenCandidates();
            _openFilter.clear();
            _openShownFilter.reset();
            EditorInputGUI::openPopup( "##DocumentOpen" );
        }
        EditorAutomationMarks::recordFormat( "%#.open", pMarkPrefix );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "DocumentOpen" ) );
        drawOpenDocumentPopup( pMarkPrefix );

        ImGui::SameLine();
        const utf8* pPreview = _loadedAssetPath.empty() ? SW_LOCKEY( "EdCommon", "NoDocument" ) : _loadedAssetPath.c_str();
        ImGui::SetNextItemWidth( -1.0f );
        string openPath;
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##RecentDocuments", pPreview ) )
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

    bool EditorDocumentPanel::drawDocumentFileButton( EditorDocumentFileAction action, const utf8* pMarkPrefix, const utf8* pTooltip, EditorButtonShape shape )
    {
        // 패널마다 단추 · 동작 · 표지 · 툴팁을 따로 적으면 저장 단추 하나가 저장 길을 건너뛰기 쉽다(못 읽은 문서 덮어쓰기). 언리얼 FAssetEditorToolkit 의 Save · Reload 도구 줄 자리다.
        const bool bSave    = action == EditorDocumentFileAction::Save;
        const bool bIcon    = shape == EditorButtonShape::Icon;
        bool       bPressed = false;
        if ( bIcon )
            bPressed = EditorWidgets::drawInlineButton( { EditorButtonShape::Icon, bSave ? "##documentSave" : "##documentReload", false, bSave ? SW_EDITOR_ICON( "Save" ) : SW_EDITOR_ICON( "Refresh" ), pTooltip } );
        else
            bPressed = EditorWidgets::drawInlineButton( { EditorButtonShape::Text, bSave ? SW_LOCKEY( "EdVerb", "Save" ) : SW_LOCKEY( "EdVerb", "Reload" ) } );
        EditorAutomationMarks::recordFormat( bSave ? "%#.save" : "%#.reload", pMarkPrefix );
        if ( bIcon == false && pTooltip != nullptr )
            EditorWidgets::drawTooltip( pTooltip );
        if ( bPressed )
            applyDocumentFileAction( action );
        return bPressed;
    }

    void EditorDocumentPanel::applyDocumentFileAction( EditorDocumentFileAction action )
    {
        if ( action == EditorDocumentFileAction::Save )
            (void)saveDocumentAndClearDirty(); // 실패하면 dirty 가 남고 까닭은 상태 줄 · 로그에 있다
        else
            reloadDocument();
    }

    void EditorDocumentPanel::drawOpenDocumentPopup( const utf8* pMarkPrefix )
    {
        const EditorPopupScope popupScope = EditorInputGUI::beginPopup( "##DocumentOpen" );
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
                EditorAutomationMarks::recordFormat( "%#%#", markPrefix.view(), PathText::getFileNamePart( path ) );
            }
        }
        if ( _listOpenShown.empty() )
        {
            if ( filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoAssetsOfKind" ) );
        }
        if ( openPath.empty() == false )
        {
            requestOpenDocument( openPath );
            ImGui::CloseCurrentPopup();
        }
    }

    void EditorDocumentPanel::drawUnsavedDocumentPopup()
    {
        if ( ImGui::IsPopupOpen( "##UnsavedDocumentSwitch" ) == false )
            EditorInputGUI::openPopup( "##UnsavedDocumentSwitch" );
        const EditorUnsavedChoice choice = EditorWidgets::drawUnsavedChangesModal( "##UnsavedDocumentSwitch", SW_LOCKEY( "EdText", "DocumentHasUnsavedChangesSwitchAnyway" ) );
        if ( choice == EditorUnsavedChoice::None )
            return;

        // 저장 순서는 기반 클래스가 정한다. 성공했을 때만 dirty 가 지워진다.
        const bool bActionRun = EditorSessionPolicy::applyUnsavedChoice(
            choice, [this]()
        { return saveDocumentAndClearDirty(); }, [this]()
        { clearDocumentDirty(); }, [this]()
        { acceptFocusedDocument(); } );
        if ( bActionRun )
            return;
        _bConfirmSwitch = SW_FALSE;
        _pendingFocusPath.clear();
        if ( choice == EditorUnsavedChoice::Cancel )
            restoreFocusAfterCancel();
    }
} // namespace sw::editor
