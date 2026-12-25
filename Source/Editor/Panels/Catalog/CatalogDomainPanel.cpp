#include "pch.h"

#include "Editor/Panels/Catalog/CatalogDomainPanel.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumInfo.h"

#include <imgui.h>

namespace sw::editor
{
    CatalogDomainPanel::CatalogDomainPanel( const CatalogPanelDesc& desc )
        : CatalogPanelBase( desc )
        , _pMarkPrefix{ desc._pMarkPrefix }
        , _listFieldRow{}
        , _fieldEdit{}
        , _fieldDraft{}
    {
    }

    CatalogValidationState CatalogDomainPanel::getValidationState() const
    {
        return getDomainModel().getSession().getValidationState();
    }

    void CatalogDomainPanel::reportEdit( bool bEdited )
    {
        editDomainModel().reportEdit( bEdited );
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
        if ( model.hasRowMismatch() )
        {
            ImGui::TextColored( color, "%s", SW_LOCKEY( "EdStatus", "CatalogConditionMismatch" ) );
            return true;
        }
        return false;
    }

    void CatalogDomainPanel::drawFieldRows( const utf8* pGroup, int32 element, const TypeInfo& type, const void* pValue )
    {
        getDomainModel().collectFieldRows( element, type, pValue, _listFieldRow );
        // 원소 번호가 칸 id 에 든다 — 다른 항목을 고르면 치던 글이 새 항목의 칸으로 확정되지 않는다
        const ScopedEditorID groupID( pGroup );
        const ScopedEditorID elementID( element );
        for ( const CatalogFieldRow& row : _listFieldRow )
        {
            const ScopedEditorID rowID( row._name.c_str() );
            EditorWidgets::drawPropertyRowLabel( row._name.c_str(), row._tooltip.empty() ? nullptr : row._tooltip.c_str() );
            string     entered;
            const bool bEntered = drawFieldValue( row, entered );
            EditorAutomationTags::recordFormat( "%#.%#.%#", _pMarkPrefix, pGroup, row._name );
            if ( bEntered )
                _fieldEdit = FieldEdit{ element, getCatalogDocument().getGeneration(), row, std::move( entered ) };
        }
    }

    void CatalogDomainPanel::drawItemList( const CatalogItemListDesc& desc, uint32& inoutSelected )
    {
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##catalogItems", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            string label;
            for ( uint32 index = 0; index < desc._count; ++index )
            {
                const ScopedEditorID itemID( static_cast<int32>( index ) );
                desc._makeLabel( index, label );
                if ( EditorWidgets::drawSelectable( { label.c_str(), inoutSelected == index } ) )
                    inoutSelected = index;
                EditorAutomationTags::recordFormat( "%#.item.%#", _pMarkPrefix, index ); // 시나리오가 항목을 고른다
            }
        }
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( inoutSelected >= desc._count );
        const bool               bAdd          = EditorWidgets::drawButton( { EditorButtonKind::Text, desc._pAddLabel } );
        EditorAutomationTags::recordFormat( "%#.add%#", _pMarkPrefix, desc._pItemName );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonKind::Text, desc._pRemoveLabel } );
        EditorAutomationTags::recordFormat( "%#.remove%#", _pMarkPrefix, desc._pItemName );
        if ( bAdd )
        {
            const bool bAdded = desc._add( inoutSelected );
            reportEdit( bAdded );
            if ( bAdded )
                ++inoutSelected;
        }
        else if ( bRemove )
        {
            const bool bRemoved = desc._remove( inoutSelected );
            reportEdit( bRemoved );
            if ( bRemoved && inoutSelected > 0 )
                --inoutSelected;
        }
    }

    bool CatalogDomainPanel::drawFieldValue( const CatalogFieldRow& row, string& outEntered )
    {
        switch ( row._kind )
        {
            case CatalogFieldKind::Flag:
            {
                bool bOn = row._value != 0;
                if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, "##value", &bOn } ) == false )
                    return false;
                outEntered = bOn ? "true" : "false";
                return true;
            }
            case CatalogFieldKind::Enum:
            {
                int64 value = row._value;
                if ( EditorWidgets::comboEnum( SW_WIDGET_ID( "##value" ), row._pEnum, value ) == false || value == row._value )
                    return false;
                outEntered = row._pEnum->toString( value );
                return true;
            }
            case CatalogFieldKind::Asset:
            {
                EditorWidgets::drawAssetKindIcon( row._text );
                bool             bEntered = EditorWidgets::drawCommittedText( "##value", _fieldDraft, row._text, outEntered, EditorWidth::inherit() );
                EditorDropResult drop{};
                if ( EditorInputGUI::acceptDrop( EditorDropTargetDesc{ EditorPayloadKindSet{ EditorPayloadKind::Asset } }, drop ) )
                {
                    outEntered = drop._name;
                    bEntered   = true;
                }
                return bEntered;
            }
            case CatalogFieldKind::Text:
            {
                return EditorWidgets::drawCommittedText( "##value", _fieldDraft, row._text, outEntered );
            }
        }
        return false;
    }

    bool CatalogDomainPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, getDomainModel().getKind() );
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
        if ( _fieldEdit.has_value() == false )
            return;
        const FieldEdit edit = std::move( *_fieldEdit );
        _fieldEdit.reset();
        if ( edit._generation != getCatalogDocument().getGeneration() )
            return;
        reportEdit( editDomainModel().commitField( edit._element, edit._row, edit._entered ) );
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
