#include "pch.h"

#include "Editor/Panels/Catalog/CatalogDomainPanel.h"

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Panels/Catalog/Model/CatalogDomainEditModel.h"

#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    CatalogDomainPanel::CatalogDomainPanel( const CatalogPanelDesc& desc, const AssetTypeDesc& kind )
        : CatalogPanelBase( desc )
        , _kind{ kind }
        , _pMarkPrefix{ desc._pMarkPrefix }
    {
    }

    CatalogValidationState CatalogDomainPanel::getValidationState() const
    {
        return getDomainModel().getSession().getValidationState();
    }

    void CatalogDomainPanel::reportEdit( bool bEdited )
    {
        CatalogFileSession& session = editDomainModel().editSession();
        if ( bEdited )
        {
            // 고친 글은 아직 검증하지 않았다 — 앞 저장의 결과를 그대로 두면 지금 글의 판정처럼 읽힌다
            session.clearValidation();
            session.clearStatus();
        }
        else if ( session.getDocument().getError().empty() == false )
        {
            session.setStatus( session.getDocument().getError() );
        }
    }

    bool CatalogDomainPanel::drawLoadFailure()
    {
        const CatalogDomainEditModel& model = getDomainModel();
        const ImVec4                  color = EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) );
        if ( isDocumentLoadFailed() )
        {
            // 모델은 앞 파일의 것이다 — 이 경로의 행처럼 보이지 않게 까닭만 보인다(저장도 기반이 막았다)
            ImGui::TextColored( color, "%s", model.getSession().getStatus().c_str() );
            return true;
        }
        if ( model.getDocument().isParsed() == false )
        {
            ImGui::TextColored( color, "%s", model.getDocument().getError().c_str() );
            return true;
        }
        if ( model.isRuntimeLoaded() == false )
        {
            ImGui::TextColored( color, "%s", SW_LOCKEY( "EdStatus", "CatalogGameCannotLoad" ) );
            return true;
        }
        return false;
    }

    bool CatalogDomainPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, _kind );
    }

    const CatalogDocument& CatalogDomainPanel::getCatalogDocument() const
    {
        return getDomainModel().getDocument();
    }

    CatalogDocument& CatalogDomainPanel::editCatalogDocument()
    {
        return editDomainModel().editSession().editDocument();
    }

    const string& CatalogDomainPanel::getCatalogStatus() const
    {
        return getDomainModel().getSession().getStatus();
    }

    void CatalogDomainPanel::setCatalogStatus( string_view status )
    {
        editDomainModel().editSession().setStatus( status );
    }

    const vector<string>& CatalogDomainPanel::getValidationWarnings() const
    {
        return getDomainModel().getSession().getWarnings();
    }

    void CatalogDomainPanel::validateSavedFile()
    {
        editDomainModel().editSession().validateSavedFile( getLoadedAssetPath() );
    }

    void CatalogDomainPanel::onCatalogSaved( string replacedText )
    {
        editDomainModel().editSession().onSaved( std::move( replacedText ) );
    }

    void CatalogDomainPanel::onCatalogTextReplaced()
    {
        editDomainModel().rebuild();
    }

    void CatalogDomainPanel::updateCatalog()
    {
        editCatalogDocument().flushEdit();
    }

    void CatalogDomainPanel::drawToolbarLead()
    {
        drawDocumentOpenBar( _pMarkPrefix );
    }

    ToolAssetLoadResult CatalogDomainPanel::loadDocument( string_view path )
    {
        // 읽지 못하면 저장을 막는다(`Malformed`). 열린 문서 · 행 · 고름은 앞 문서 그대로다.
        const ToolAssetLoadResult result = editDomainModel().loadDocument( path );
        if ( result != ToolAssetLoadResult::Malformed )
            onDomainDocumentLoaded();
        return result;
    }
} // namespace sw::editor
