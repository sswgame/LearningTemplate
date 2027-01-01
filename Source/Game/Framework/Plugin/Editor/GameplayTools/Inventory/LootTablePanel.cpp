/**
 * @file LootTablePanel.cpp
 * @brief 전리품 테이블 편집 창입니다. 테이블(`*.loot.xml`)을 골라 줄마다 한 번 뽑을 때의 몫을 막대로 보고, 가중치 · 확률을 고쳐 나올 확률이 어떻게 바뀌는지 그 자리에서 봅니다.
 * @details 가중치는 다른 줄과의 비라 수만 보고는 확률을 알 수 없다 — 디아블로식 드롭 표를 스프레드시트에서 확률 열로 보는 자리다. 줄 더하기 · 빼기와 개수(`min` · `max`)는 카탈로그 편집기가 한다.
 *          문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 행과 편집 명령은 `LootTableEditModel`(Model/, ImGui 없음)이 든다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Inventory/Model/LootTableEditModel.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class LootTablePanel
     * @brief 파일 머리말 참고.
     */
    class LootTablePanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize  = EditorTextExtent::ofText( 120.0f, 36.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns  = 28.0f;                                     ///< 테이블 목록 폭(글자 칸 수)
        static constexpr float32          kValueColumns = 10.0f;                                     ///< 가중치 · 확률 칸의 폭(글자 칸 수)
        static constexpr int32            kDecimalCount = 3;                                         ///< 가중치 · 확률 칸이 보이는 소수 자리(칸의 `%.3f`)

        /** @brief 이번 프레임에 확정한 값입니다. 줄을 다 그린 뒤 명령으로 넘긴다(그리는 중에 행을 다시 짓지 않는다). */
        struct ValueEdit
        {
            optional<uint32> _entry{}; ///< 고친 줄. 비면 "없음" 가중치다
            float32          _value{ 0.0f };
        };

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "loot_table";

        LootTablePanel();

        /** @brief 연 파일의 테이블 수입니다(감시 값 `Editor.LootTableCount`). */
        uint32 getTableCount() const { return static_cast<uint32>( _model.getTableRows().size() ); }
        /** @brief 고른 테이블 첫 줄의 한 번 뽑을 때 몫입니다(감시 값 `Editor.LootTableFirstShare`). 줄이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetFirstShare( float32& outValue ) const;
        /** @brief 고른 테이블 첫 줄이 한 번 굴릴 때 나올 확률입니다(감시 값 `Editor.LootTableFirstDropChance`). 줄이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetFirstDropChance( float32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override { _selectedTable = 0; }
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdLootTable", "NoFileHint" ); }

    private:
        /** @brief 고른 테이블의 첫 줄입니다. 없으면 nullptr 입니다. */
        const LootTableEditModel::Row::EntryRow* findFirstEntry() const;
        /** @brief 이름표 · 값 칸 · 확률 · 몫 막대 한 줄입니다. 새 값을 확정한 프레임이면 @p inoutValue 를 바꾸고 true 입니다. */
        [[nodiscard]] static bool drawShareRow( const utf8* pLabel, const utf8* pMark, float32 dropChance, float32 share, float32& inoutValue );

    private:
        LootTableEditModel _model;
        uint32             _selectedTable; ///< 고른 테이블의 번호
    };

    SW_EDITOR_PANEL( LootTablePanel, "Loot Table Editor", "Edits what drops from chests and enemies and simulates the odds", EditorPanelCategory::Gameplay, 1000, SW_EDITOR_ICON_NAME( "Table" ) );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLootTableCount, "Editor.LootTableCount", "Tables of the file open in the Loot Table Editor window", LootTablePanel, &LootTablePanel::getTableCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLootTableFirstShare, "Editor.LootTableFirstShare", "Share of one pick (0-1) of the first entry of the table selected in the Loot Table Editor window", LootTablePanel,
                                   &LootTablePanel::tryGetFirstShare, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLootTableFirstDropChance, "Editor.LootTableFirstDropChance", "Drop chance (0-1) of the first entry when the table selected in the Loot Table Editor window is rolled once",
                                   LootTablePanel, &LootTablePanel::tryGetFirstDropChance, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorLootTableValidation, "Editor.LootTableValidation", "CatalogValidationState name of the last game-loader check of the Loot Table Editor window", LootTablePanel,
                                   &LootTablePanel::getValidationState, Simulation );

    LootTablePanel::LootTablePanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "lootTable", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _selectedTable{ 0 }
    {
    }

    const LootTableEditModel::Row::EntryRow* LootTablePanel::findFirstEntry() const
    {
        const bool bFound = _selectedTable < getTableCount() && _model.getTableRows()[_selectedTable]._listEntry.empty() == false;
        return bFound ? &_model.getTableRows()[_selectedTable]._listEntry.front() : nullptr;
    }

    bool LootTablePanel::tryGetFirstShare( float32& outValue ) const
    {
        const LootTableEditModel::Row::EntryRow* pEntry = findFirstEntry();
        if ( pEntry == nullptr )
            return false;
        outValue = pEntry->_share;
        return true;
    }

    bool LootTablePanel::tryGetFirstDropChance( float32& outValue ) const
    {
        const LootTableEditModel::Row::EntryRow* pEntry = findFirstEntry();
        if ( pEntry == nullptr )
            return false;
        outValue = pEntry->_dropChance;
        return true;
    }

    void LootTablePanel::drawCatalogList()
    {
        for ( uint32 table = 0; table < getTableCount(); ++table )
        {
            const hashed_string& id = _model.getCatalog().getAt( table )._id;
            const ScopedEditorID idScope( static_cast<int32>( table ) );
            if ( EditorWidgets::drawSelectable( { id.c_str(), _selectedTable == table } ) )
                _selectedTable = table;
            EditorAutomationTags::recordFormat( "lootTable.item.%#", id.c_str() ); // 시나리오가 테이블을 고른다(editor/loot_table_edit)
        }
    }

    bool LootTablePanel::drawShareRow( const utf8* pLabel, const utf8* pMark, float32 dropChance, float32 share, float32& inoutValue )
    {
        float32 value = inoutValue;
        EditorWidgets::drawPropertyRowLabel( pLabel );
        EditorChrome::setNextItemWidthColumns( kValueColumns );
        const bool bEntered = EditorWidgets::inputFloat( SW_WIDGET_ID( "##value" ), &value, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue );
        EditorAutomationTags::record( pMark );
        ImGui::SameLine();
        ImGui::Text( "%6.2f %%", static_cast<float64>( dropChance ) * constant::ratio::kPercent<float64> );
        ImGui::SameLine();
        EditorWidgets::progressBar( share, EditorSize{ EditorWidth::fill(), EditorHeight::inherit() } );
        if ( bEntered == false || LootTableEditModel::isNewEntry( value, inoutValue, kDecimalCount ) == false )
            return false;
        inoutValue = value;
        return true;
    }

    void LootTablePanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        if ( _selectedTable >= getTableCount() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLootTable", "PickTableHint" ) );
            return;
        }
        const LootTableDef&            def = _model.getCatalog().getAt( _selectedTable );
        const LootTableEditModel::Row& row = _model.getTableRows()[_selectedTable];
        ImGui::Text( "%s   rolls %d - %d", def._id.c_str(), def._minRolls, def._maxRolls ); // 칸 이름은 데이터 철자다
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdLootTable", "ColumnHint" ) );

        optional<ValueEdit> edit;
        bool                bAlwaysHeader = false;
        for ( uint32 entry = 0; entry < static_cast<uint32>( row._listEntry.size() ); ++entry )
        {
            const LootTableEditModel::Row::EntryRow& item = row._listEntry[entry];
            if ( item._bAlways && bAlwaysHeader == false )
            {
                ImGui::SeparatorText( SW_LOCKEY( "EdLootTable", "Always" ) );
                bAlwaysHeader = true;
            }
            const ScopedEditorID                   entryID( static_cast<int32>( entry ) );
            fixed_string<constant::buffer::kMax64> mark;
            formatstring( mark, "lootTable.entry.%#", entry );
            float32 value = item._value;
            if ( drawShareRow( item._label.c_str(), mark.c_str(), item._dropChance, item._share, value ) )
                edit = ValueEdit{ entry, value };
        }

        ImGui::Separator();
        const ScopedEditorID noneID( "none" );
        float32              noneWeight = def._noneWeight;
        if ( drawShareRow( "none", "lootTable.none", row._noneShare, row._noneShare, noneWeight ) )
            edit = ValueEdit{ nullopt, noneWeight };

        if ( edit.has_value() == false )
            return;
        reportEdit( edit->_entry.has_value() ? _model.setEntryValue( _selectedTable, *edit->_entry, edit->_value ) : _model.setNoneWeight( _selectedTable, edit->_value ) );
    }
} // namespace sw::editor
