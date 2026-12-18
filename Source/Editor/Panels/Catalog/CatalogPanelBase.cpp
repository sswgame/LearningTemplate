#include "pch.h"

#include "Editor/Panels/Catalog/CatalogPanelBase.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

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
        if ( const EditorChildScope list = EditorChrome::beginSection( listDesc ) )
            drawCatalogList();

        ImGui::SameLine();
        const EditorChromeScope groupScope = EditorChrome::beginGroup();
        if ( hasFile() )
            drawCatalogEditor();
        else
            EditorWidgets::drawEmptyHint( getNoFileHint() );
    }

    void CatalogPanelBase::drawToolbar()
    {
        drawToolbarLead();
        const EditorChromeScope disabledScope = EditorChrome::beginDisabled( hasFile() == false );
        (void)drawDocumentFileButton( EditorDocumentFileAction::Save, _pMarkPrefix, nullptr );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Revert" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Revert" ) } ) )
            revertToSavedText();
        EditorAutomationMarks::recordFormat( "%#.revert", _pMarkPrefix );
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
        const CatalogDocument& document = getCatalogDocument();
        if ( document.isParsed() == false )
        {
            setCatalogStatus( SW_LOCKEY( "EdStatus", "CatalogFixXMLBeforeSave" ) );
            return false;
        }
        const string&            assetID      = getLoadedAssetPath();
        const optional<DiskPath> absolutePath = getDocumentDiskPath();
        if ( absolutePath.has_value() == false )
        {
            SW_LOG_ERROR_ID( "CatalogPanel.CouldNotWriteCatalog", "Could not write catalog file '%#'", assetID.c_str() );
            setCatalogStatus( SW_LOCKEY( "EdStatus", "CatalogWriteFailed" ) );
            return false;
        }
        // 덮기 전 디스크의 글을 "이전 파일" 로 남긴다. 밖에서 바뀐 글을 모르고 덮어도 되쓸 수 있다. 작은 XML 한 번 읽기라 되쓰기를 안 하는 파생도 같은 차례를 탄다.
        string           replacedText;
        const ReadResult replacedRead = FileUtil::readOptionalTextFile( *absolutePath, replacedText );
        if ( replacedRead == ReadResult::Invalid )
        {
            // 못 읽은 글은 "이전 파일" 로 남길 수 없어 덮으면 되쓸 길이 없다. 이유는 읽기가 남겼다
            setCatalogStatus( SW_LOCKEY( "EdStatus", "CatalogDiskReadFailed" ) );
            return false;
        }
        if ( replacedRead == ReadResult::Missing )
            replacedText = document.getSavedText(); // 지워진 파일은 다시 만든다
        const AssetWriteResult written = writer.writeText( *absolutePath, document.getText() );
        if ( written == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "CatalogPanel.CouldNotWriteCatalog", "Could not write catalog file '%#'", assetID.c_str() );
            setCatalogStatus( SW_LOCKEY( "EdStatus", "CatalogWriteFailed" ) );
            return false;
        }
        onCatalogSaved( std::move( replacedText ) );
        SW_LOG_INFO_ID( "CatalogPanel.CatalogSaved", "Catalog saved %#", assetID.c_str() );
        validateSavedFile();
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
