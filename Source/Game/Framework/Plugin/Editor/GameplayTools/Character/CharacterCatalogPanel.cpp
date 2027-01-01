/**
 * @file CharacterCatalogPanel.cpp
 * @brief 캐릭터 카탈로그(`*.characters.xml`) 편집 창입니다. 캐릭터를 골라 칸을 고치고, 물려받은 크기 · 장비를 덮어쓰고, 씨앗으로 굴린 개체를 미리 보고, Dev 게임에서 무적을 켭니다.
 * @details 문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 행과 편집 명령은 `CharacterCatalogEditModel`(Model/, ImGui 없음)이 든다.
 *          무적은 파일에 적지 않는다(`ICharacterDebugSubsystem` — 게임이 도는 동안의 값이고 기본값은 dev 팩의 `*.characterdebug.xml`).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Character/Model/CharacterCatalogEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Character/ICharacterDebugSubsystem.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class CharacterCatalogPanel
     * @brief 파일 머리말 참고.
     */
    class CharacterCatalogPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 100.0f, 36.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns = 28.0f;                                     ///< 캐릭터 목록 폭(글자 칸 수)

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "character_catalog";

        CharacterCatalogPanel();

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override { _selected = 0; }
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdCharacterCatalog", "NoFileHint" ); }

    private:
        /** @brief 목록의 줄 글(`<id>` 또는 `<id> : <부모>`)입니다. */
        void makeLabel( uint32 row, string& outLabel ) const;
        /** @brief 크기 절을 그립니다. "덮어쓰기" · "빼기" 를 눌렀으면 true 입니다. */
        [[nodiscard]] bool drawScale( const CharacterCatalogEditModel::Row& row, const CharacterDef& def );
        /** @brief 장비 절을 그립니다. 누른 단추의 명령을 불렀으면 true 입니다. */
        [[nodiscard]] bool drawEquipment( const CharacterCatalogEditModel::Row& row, const CharacterDef& def );
        /** @brief 씨앗으로 굴린 개체를 그립니다. "다시 굴리기" 를 눌러 다시 굴렸으면 true 입니다. */
        [[nodiscard]] bool drawPreview( const CharacterCatalogEditModel::Row& row );
        /** @brief 도는 Dev 게임의 무적 체크 상자를 그립니다. */
        static void drawInvulnerable( const hashed_string& characterID );

    private:
        CharacterCatalogEditModel _model;
        uint32                    _selected; ///< 고른 캐릭터의 행 번호
    };

    SW_EDITOR_PANEL( CharacterCatalogPanel, "Character Catalog", "Edits characters: body, appearance, abilities, scale and equipment", EditorPanelCategory::Gameplay, 1000,
                     SW_EDITOR_ICON_NAME( "Character" ) );

    CharacterCatalogPanel::CharacterCatalogPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "characterCatalog", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _selected{ 0 }
    {
    }

    void CharacterCatalogPanel::makeLabel( uint32 row, string& outLabel ) const
    {
        const CharacterCatalogEditModel::Row& character = _model.getCharacterRows()[row];
        outLabel                                        = character._id.c_str();
        if ( character._base.empty() )
            return;
        outLabel += " : ";
        outLabel += character._base;
    }

    void CharacterCatalogPanel::drawCatalogList()
    {
        CatalogItemListDesc desc{};
        desc._makeLabel    = SW_DELEGATE_METHOD( Delegate<void( uint32, string& )>, &CharacterCatalogPanel::makeLabel, this );
        desc._add          = SW_DELEGATE_METHOD( Delegate<bool( uint32 )>, &CharacterCatalogEditModel::addCharacter, &_model );
        desc._remove       = SW_DELEGATE_METHOD( Delegate<bool( uint32 )>, &CharacterCatalogEditModel::removeCharacter, &_model );
        desc._pItemName    = "Character";
        desc._pAddLabel    = SW_LOCKEY( "EdCharacterCatalog", "Duplicate" );
        desc._pRemoveLabel = SW_LOCKEY( "EdCharacterCatalog", "RemoveCharacter" );
        desc._count        = static_cast<uint32>( _model.getCharacterRows().size() );
        drawItemList( desc, _selected );
    }

    void CharacterCatalogPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        const CharacterDef* const pDef = _model.findDef( _selected );
        if ( pDef == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCharacterCatalog", "PickHint" ) );
            return;
        }
        const CharacterCatalogEditModel::Row& row = _model.getCharacterRows()[_selected];
        if ( row._base.empty() == false )
            ImGui::TextDisabled( "_base %s", row._base.c_str() );
        drawFieldRows( "character", row._element, *CharacterDef::StaticType(), pDef );

        // 단추 명령은 행을 다시 지으므로 누른 절 뒤의 것은 이번 프레임에 그리지 않는다
        const bool bRowsRebuilt = drawScale( row, *pDef ) || drawEquipment( row, *pDef );
        if ( bRowsRebuilt || drawPreview( row ) )
            return;
        drawInvulnerable( row._id );
    }

    bool CharacterCatalogPanel::drawScale( const CharacterCatalogEditModel::Row& row, const CharacterDef& def )
    {
        const ScopedEditorID idScope( "scale" );
        ImGui::SeparatorText( "Scale" ); // 칸 이름은 데이터 철자다
        if ( row._scaleElement.has_value() )
        {
            drawFieldRows( "scale", *row._scaleElement, *CharacterScaleRange::StaticType(), &def._scale );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdCharacterCatalog", "RemoveOverride" ) } ) == false )
                return false;
            reportEdit( _model.removeChild( *row._scaleElement ) );
            return true;
        }
        ImGui::TextDisabled( "%.2f - %.2f", static_cast<float64>( def._scale._min ), static_cast<float64>( def._scale._max ) );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdCharacterCatalog", "Override" ) } ) == false )
            return false;
        reportEdit( _model.overrideScale( _selected ) );
        return true;
    }

    bool CharacterCatalogPanel::drawEquipment( const CharacterCatalogEditModel::Row& row, const CharacterDef& def )
    {
        const ScopedEditorID idScope( "equipment" );
        ImGui::SeparatorText( "Equipment" );
        for ( uint32 index = 0; index < static_cast<uint32>( def._listEquipment.size() ); ++index )
        {
            const CharacterEquipmentDef& equipment = def._listEquipment[index];
            const optional<int32>        element   = row._listEquipmentElement[index];
            const ScopedEditorID         itemID( static_cast<int32>( index ) );
            if ( element.has_value() )
            {
                drawFieldRows( "equipment", *element, *CharacterEquipmentDef::StaticType(), &equipment );
                if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdCharacterCatalog", "RemoveOverride" ) } ) )
                {
                    reportEdit( _model.removeChild( *element ) );
                    return true;
                }
                continue;
            }
            const bool bFixed = equipment._item.empty() == false;
            ImGui::TextDisabled( "%s: %s %s", equipment._slot.c_str(), bFixed ? "item" : "loot", bFixed ? equipment._item.c_str() : equipment._loot.c_str() );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdCharacterCatalog", "Override" ) } ) )
            {
                reportEdit( _model.overrideEquipment( _selected, index ) );
                return true;
            }
        }
        return false;
    }

    bool CharacterCatalogPanel::drawPreview( const CharacterCatalogEditModel::Row& row )
    {
        const ScopedEditorID idScope( "preview" );
        ImGui::SeparatorText( SW_LOCKEY( "EdCharacterCatalog", "Preview" ) );
        if ( row._previewScale.has_value() )
        {
            ImGui::Text( "seed %u   scale %.3f", _model.getPreviewSeed(), static_cast<float64>( *row._previewScale ) );
            for ( const CharacterEquipmentDef& worn : row._listPreviewEquipment )
            {
                ImGui::BulletText( "%s: %s", worn._slot.c_str(), worn._item.c_str() );
            }
        }
        const bool bReroll = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdCharacterCatalog", "Reroll" ) } );
        EditorAutomationTags::record( "characterCatalog.reroll" );
        if ( bReroll )
            _model.reroll();
        return bReroll;
    }

    void CharacterCatalogPanel::drawInvulnerable( const hashed_string& characterID )
    {
        ICharacterDebugSubsystem* const pRules        = GameInstanceSubsystem::findSubsystem<ICharacterDebugSubsystem>();
        bool                            bInvulnerable = pRules != nullptr && pRules->isInvulnerable( characterID );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdCharacterCatalog", "Invulnerable" ), SW_LOCKEY( "EdCharacterCatalog", "InvulnerableHint" ) );
        EditorWidgets::ToggleDesc toggle{ EditorToggleType::Checkbox, "##invulnerable", &bInvulnerable };
        toggle._pDisabledReason = pRules == nullptr ? SW_LOCKEY( "EdCharacterCatalog", "NoDebugRules" ) : nullptr;
        const bool bChanged     = EditorWidgets::drawToggle( toggle );
        EditorAutomationTags::record( "characterCatalog.invulnerable" );
        if ( bChanged && pRules != nullptr )
            pRules->setInvulnerable( characterID, bInvulnerable );
    }
} // namespace sw::editor
