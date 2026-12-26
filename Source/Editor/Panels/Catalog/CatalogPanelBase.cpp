#include "pch.h"

#include "Editor/Panels/Catalog/CatalogPanelBase.h"

#include "Core/Log/Logger.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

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

        EditorSectionDesc listDesc{};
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
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdVerb", "Revert" ) } ) )
            revertToSavedText();
        EditorAutomationTags::recordFormat( "%#.revert", _pMarkPrefix );
        drawUndoRedoButtons( _pMarkPrefix, true ); // 표 · 항목 다시 짓기는 문서의 적용 콜백이 한다(파생 생성자)
        drawToolbarTail();
    }

    void CatalogPanelBase::drawResult()
    {
        const string& status = getCatalogStatus();
        if ( status.empty() == false )
            ImGui::TextDisabled( "%s", status.c_str() );
        const CatalogValidationState state = getValidationState();
        if ( state == CatalogValidationState::Passed )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "%s", SW_LOCKEY( "EdStatus", "CatalogValidationPassed" ) );
        }
        else if ( state == CatalogValidationState::Failed )
        {
            const vector<string>& listWarning = getValidationWarnings();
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
        // 쓰기 차례(깨진 원문 · 디스크의 앞 글 · 쓰기 문)는 세션의 것 하나다 — 세션을 들지 않은 파생(어빌리티 창)도 문서만 넘겨 같은 차례를 탄다.
        CatalogWriteResult written = CatalogFileSession::writeDocument( getCatalogDocument(), writer, getDocumentDiskPath(), getLoadedAssetPath() );
        if ( written._bWritten == false )
        {
            if ( written._pStatus != nullptr )
                setCatalogStatus( written._pStatus );
            return false;
        }
        onCatalogSaved( std::move( written._replacedText ) );
        validateSavedFile();
        return true;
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
        setCatalogStatus( SW_LOCKEY( "EdStatus", "CatalogReverted" ) );
        SW_LOG_INFO_ID( "Catalog.Reverted", "Catalog reverted %#", getLoadedAssetPath().c_str() );
    }

    void CatalogPanelBase::syncDocumentDirty()
    {
        if ( getCatalogDocument().isUnsaved() == false )
            clearDocumentDirty();
    }
} // namespace sw::editor
