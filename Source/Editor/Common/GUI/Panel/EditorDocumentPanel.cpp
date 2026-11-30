// 문서 패널의 그리기(열기 막대 · 열기 팝업 · 문서 바꾸기 확인)입니다 — MVVM View. 문서 상태 · 읽기 · 되돌리기는 `Model/EditorDocumentPanelLifecycle.cpp` 다.
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorDocumentPanel.h"

#include "Core/File/FileUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/SelfTest/EditorSelfTestInput.h"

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
            EditorInputGUI::openPopup( "##DocumentOpen" );
        }
        EditorSelfTestMarks::recordFormat( "%#.open", pMarkPrefix );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "DocumentOpen" ) );
        drawOpenDocumentPopup( pMarkPrefix );

        ImGui::SameLine();
        const utf8* pPreview = _loadedAssetPath.empty() ? SW_LOCKEY( "EdCommon", "NoDocument" ) : _loadedAssetPath.c_str();
        ImGui::SetNextItemWidth( -1.0f );
        if ( EditorWidgets::beginCombo( "##RecentDocuments", pPreview ) )
        {
            if ( _listRecentPath.empty() )
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoRecentDocuments" ) );
            string openPath;
            for ( const string& path : _listRecentPath )
            {
                if ( EditorWidgets::drawSelectable( { path.c_str(), path == _loadedAssetPath } ) )
                    openPath = path;
            }
            ImGui::EndCombo();
            if ( openPath.empty() == false )
                requestOpenDocument( openPath );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "RecentDocuments" ) );
    }

    bool EditorDocumentPanel::drawDocumentFileButton( EditorDocumentFileAction action, const utf8* pMarkPrefix, const utf8* pTooltip )
    {
        // 패널마다 단추 · 동작 · 표지 · 툴팁을 따로 적으면 저장 단추 하나가 저장 길을 건너뛰기 쉽다(못 읽은 문서 덮어쓰기). 언리얼 FAssetEditorToolkit 의 Save · Reload 도구 줄 자리다.
        const bool  bSave  = action == EditorDocumentFileAction::Save;
        const utf8* pLabel = bSave ? SW_LOCKEY( "EdVerb", "Save" ) : SW_LOCKEY( "EdVerb", "Reload" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( pLabel ) );
        const bool bPressed = EditorWidgets::drawButton( { EditorButtonShape::Text, pLabel } );
        EditorSelfTestMarks::recordFormat( bSave ? "%#.save" : "%#.reload", pMarkPrefix );
        if ( pTooltip != nullptr )
            EditorWidgets::drawTooltip( pTooltip );
        if ( bPressed )
            applyDocumentFileAction( action );
        return bPressed;
    }

    bool EditorDocumentPanel::drawDocumentFileIconButton( EditorDocumentFileAction action, const utf8* pMarkPrefix, const utf8* pTooltip )
    {
        const bool bSave = action == EditorDocumentFileAction::Save;
        EditorChrome::sameLineIfFits( ImGui::GetFrameHeight() ); // 아이콘 단추는 줄 높이의 정사각형이다(`EditorButtonShape::Icon`)
        const bool bPressed = EditorWidgets::drawButton( { EditorButtonShape::Icon, bSave ? "##documentSave" : "##documentReload", false, bSave ? SW_EDITOR_ICON( "Save" ) : SW_EDITOR_ICON( "Refresh" ), pTooltip } );
        EditorSelfTestMarks::recordFormat( bSave ? "%#.save" : "%#.reload", pMarkPrefix );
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
        fixed_string<constant::buffer::kMax128> markPrefix;
        formatstring( markPrefix.data(), markPrefix.capacity(), "%#.open.", pMarkPrefix );
        if ( ImGui::IsWindowAppearing() )
            ImGui::SetKeyboardFocusHere();
        fixed_string<constant::buffer::kMax256> searchMark;
        formatstring( searchMark.data(), searchMark.capacity(), "%#search", markPrefix );
        EditorWidgets::drawSearchField( "##DocumentOpenSearch", _openFilter, SW_LOCKEY( "EdCommon", "SearchAssetsHint" ), 360.0f * EditorThemeUtil::getDPIScale(), false, searchMark.c_str() );

        const EditorListFilter filter{ _openFilter.c_str() };
        string                 openPath;
        uint32                 shownCount{ 0 };
        for ( const string& path : _listOpenCandidate )
        {
            if ( filter.matchesAny( { string_view{ path } } ) == false )
                continue;
            ++shownCount;
            if ( EditorWidgets::drawSelectable( { path.c_str(), path == _loadedAssetPath } ) )
                openPath = path;
            EditorSelfTestMarks::recordFormat( "%#%#", markPrefix, PathText::getFileNamePart( path ) );
        }
        if ( shownCount == 0 )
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
        const EditorUnsavedChoice choice =
            EditorWidgets::drawUnsavedChangesModal( "##UnsavedDocumentSwitch",
                                                    "This document has unsaved changes. Switch anyway?" );
        if ( choice == EditorUnsavedChoice::None )
            return;

        if ( EditorSessionPolicy::shouldSaveBeforeAction( choice ) )
        {
            // 저장 순서는 기반 클래스가 정한다. 성공했을 때만 dirty 가 지워진다.
            if ( saveDocumentAndClearDirty() == false )
            {
                _bConfirmSwitch = SW_FALSE;
                _pendingFocusPath.clear();
                return;
            }
        }
        if ( EditorSessionPolicy::shouldClearDirtyWithoutSave( choice ) )
            clearDocumentDirty();

        if ( EditorSessionPolicy::shouldProceedWithAction( choice ) )
        {
            acceptFocusedDocument();
            return;
        }

        _bConfirmSwitch = SW_FALSE;
        _pendingFocusPath.clear();
        restoreFocusAfterCancel();
    }

    bool EditorDocumentPanel::isWidgetInteractionActive()
    {
        return ImGui::GetCurrentContext() != nullptr && ImGui::IsAnyItemActive();
    }
} // namespace sw::editor
