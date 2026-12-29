#include "pch.h"

#include "Editor/Panels/Asset/Catalog/CatalogPanelBase.h"

#include "Core/Log/Logger.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    CatalogPanelBase::CatalogPanelBase( const CatalogPanelDesc& desc )
        : EditorDocumentPanel( EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus, desc._initialSize )
        , _inheritanceSource{}
        , _pMarkPrefix{ desc._pMarkPrefix }
        , _listWidth{ desc._listWidth }
    {
    }

    void CatalogPanelBase::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        updateCatalog();
        drawToolbar();
        drawResult();
        ImGui::Separator();

        EditorChrome::SectionDesc listDesc{};
        listDesc._pID       = "##CatalogList";
        listDesc._childSize = EditorSize{ _listWidth, EditorHeight::inherit() };
        listDesc._flags     = EditorSectionFlags::Border | EditorSectionFlags::ResizeX;
        if ( const ScopedEditorChild list = EditorChrome::beginSection( listDesc ) )
            drawCatalogList();

        ImGui::SameLine();
        const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
        if ( hasFile() )
            drawCatalogEditor();
        else
            drawEmptyState( getNoFileHint() );
    }

    void CatalogPanelBase::drawToolbar()
    {
        drawToolbarLead();
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( hasFile() == false );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Save, _pMarkPrefix, nullptr );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Revert" ) } ) )
            revertToSavedText();
        EditorAutomationTags::recordFormat( "%#.revert", _pMarkPrefix );
        drawUndoRedoButtons( _pMarkPrefix, true ); // 표 · 항목 다시 짓기는 문서의 적용 콜백이 한다(파생 생성자)
        drawToolbarTail();
    }

    void CatalogPanelBase::drawResult()
    {
        const CatalogFileSession& session = getCatalogSession();
        const string&             status  = session.getStatus();
        if ( status.empty() == false )
            ImGui::TextDisabled( "%s", status.c_str() );
        const CatalogValidationState state = session.getValidationState();
        if ( state == CatalogValidationState::Passed )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "%s", SW_LOCKEY( "EdStatus", "CatalogValidationPassed" ) );
        }
        else if ( state == CatalogValidationState::Failed )
        {
            const vector<string>& listWarning = session.getWarnings();
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s",
                                SW_LOCKEYFORMAT( "EdFormat", "ValidationFailedWarnings", TextArgumentList().addInteger( "warningCount", static_cast<int64>( listWarning.size() ) ) ).c_str() );
            drawValidationDetail();
            for ( const string& warning : listWarning )
            {
                ImGui::BulletText( "%s", warning.c_str() );
            }
        }
    }

    bool CatalogPanelBase::saveDocument( AssetWriter& writer )
    {
        if ( hasFile() == false )
            return false;
        // 쓰기 차례(깨진 원문 · 디스크의 앞 글 · 쓰기 문 · 저장 지점)는 세션의 것 하나다. 검증만 파생이 고른다.
        if ( editCatalogSession().writeDocument( writer, getDocumentDiskPath(), getLoadedAssetPath() ) == false )
            return false;
        validateSavedFile();
        return true;
    }

    void CatalogPanelBase::validateSavedFile()
    {
        editCatalogSession().validateSavedFile( getLoadedAssetPath() );
    }

    string CatalogPanelBase::captureDocumentText() const
    {
        return getCatalogDocument().getText();
    }

    bool CatalogPanelBase::applyDocumentText( string_view text )
    {
        editCatalogDocument().applyText( text ); // 표 · 항목 다시 짓기는 문서의 적용 콜백이 한다
        return true;
    }

    void CatalogPanelBase::revertToSavedText()
    {
        editCatalogDocument().revert();
        onCatalogTextReplaced();
        editCatalogSession().setStatus( SW_LOCKEY( "EdStatus", "CatalogReverted" ) );
        SW_LOG_INFO_ID( "Catalog.Reverted", "Catalog reverted %#", getLoadedAssetPath().c_str() );
    }

    void CatalogPanelBase::syncDocumentDirty()
    {
        if ( getCatalogDocument().isUnsaved() == false )
            clearDocumentDirty();
    }
} // namespace sw::editor
