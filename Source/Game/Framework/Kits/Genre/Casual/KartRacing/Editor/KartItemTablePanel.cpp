/**
 * @file KartItemTablePanel.cpp
 * @brief 카트 아이템 표 창입니다. 아이템 표(`*.kartitems.xml`)의 순위 구간을 골라 범위와 뽑기 줄(아이템 · 가중치)을 고치고, 줄마다 상자 하나에서 나올 확률을 봅니다.
 * @details 가중치는 같은 구간의 다른 줄과의 비라 수만 보고는 확률을 알 수 없다 — 마리오 카트식 순위별 아이템 표를 확률 열과 함께 보는 자리다(언리얼 DataTable 편집기에 행의 뜻을 더한다).
 *          코스(`*.karttracks.xml`)와 다른 파일이라 코스 창(`KartTrackPanel`)과 창이 따로다 — 문서 창 하나는 파일 하나를 연다.
 *          문서 · 되돌리기 · 저장 · 검증과 칸 그리기는 틀(`CatalogDomainPanel`)이, 행과 편집 명령은 `KartItemTableEditModel`(Model/, ImGui 없음)이 든다. 현지화 프로젝트는 `KartTrackPanel.cpp` 가 건다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Editor/Model/KartItemTableEditModel.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class KartItemTablePanel
     * @brief 파일 머리말 참고.
     */
    class KartItemTablePanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 110.0f, 34.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32         kListColumns = 28.0f;                                    ///< 순위 구간 목록 폭(글자 칸 수)

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "kart_item_table";

        KartItemTablePanel();

        const utf8* getPanelTitle() const override { return "Kart Item Table Editor"; }

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override;
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdKartItems", "NoFileHint" ); }

    private:
        uint32 getRankCount() const { return static_cast<uint32>( _model.getRankRows().size() ); }
        /** @brief 목록의 구간 한 줄(순위 범위와 줄 수)입니다. */
        void makeRankLabel( uint32 index, string& outLabel ) const;
        /** @brief 고른 구간의 줄(확률 · 아이템)과 더하기 · 빼기 단추, 고른 줄의 칸입니다. 명령을 불러 행이 다시 지어졌으면 true 입니다(부른 쪽은 앞서 읽은 행을 쓰지 않는다). */
        [[nodiscard]] bool drawEntries();

    private:
        KartItemTableEditModel _model;
        uint32                 _selectedRank;  ///< 고른 순위 구간의 번호
        uint32                 _selectedEntry; ///< 고른 줄의 번호(고른 구간 안)
    };

    SW_EDITOR_PANEL( KartItemTablePanel, KartItemTablePanel::kPanelID, EditorPanelCategory::Custom, Extension );

    KartItemTablePanel::KartItemTablePanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "kartItems", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _selectedRank{ 0 }
        , _selectedEntry{ 0 }
    {
    }

    void KartItemTablePanel::onDomainDocumentLoaded()
    {
        _selectedRank  = 0;
        _selectedEntry = 0;
    }

    void KartItemTablePanel::drawCatalogList()
    {
        CatalogItemListDesc desc{};
        desc._makeLabel    = SW_DELEGATE_METHOD( Delegate<void( uint32, string& )>, &KartItemTablePanel::makeRankLabel, this );
        desc._add          = SW_DELEGATE_METHOD( Delegate<bool( uint32 )>, &KartItemTableEditModel::addRank, &_model );
        desc._remove       = SW_DELEGATE_METHOD( Delegate<bool( uint32 )>, &KartItemTableEditModel::removeRank, &_model );
        desc._pItemName    = "Rank";
        desc._pAddLabel    = SW_LOCKEY( "EdKartItems", "AddRank" );
        desc._pRemoveLabel = SW_LOCKEY( "EdKartItems", "RemoveRank" );
        desc._count        = getRankCount();
        drawItemList( desc, _selectedRank );
    }

    void KartItemTablePanel::makeRankLabel( uint32 index, string& outLabel ) const
    {
        // 순위 범위와 줄 수 — 수만 적는다(칸 이름은 데이터 철자라 번역하지 않는다)
        const KartRankRangeDef                  range = _model.makeRange( index );
        StringBuilder<constant::buffer::kMax64> label;
        label.appendFormat( "%# - %#   (%#)", range._fromPlace, range._toPlace, _model.getRankRows()[index]._listEntry.size() );
        outLabel = label.toString();
    }

    void KartItemTablePanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        if ( _selectedRank >= getRankCount() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdKartItems", "PickRankHint" ) );
            return;
        }
        ImGui::SeparatorText( SW_LOCKEY( "EdKartItems", "Rank" ) );
        const KartRankRangeDef range = _model.makeRange( _selectedRank );
        drawFieldRows( "rank", _model.getRankRows()[_selectedRank]._element, *KartRankRangeDef::StaticType(), &range );

        ImGui::SeparatorText( SW_LOCKEY( "EdKartItems", "Entries" ) );
        if ( drawEntries() )
            return;

        // 루트의 칸(`places`)은 수 하나라 적지 않았을 때의 값이 정의의 기본값이다 — 기본 인스턴스로 읽는다
        ImGui::SeparatorText( SW_LOCKEY( "EdKartItems", "Table" ) );
        const KartItemsRootDef rootDefaults{};
        drawFieldRows( "table", _model.getDocument().getParsed().getRootIndex(), *KartItemsRootDef::StaticType(), &rootDefaults );
    }

    bool KartItemTablePanel::drawEntries()
    {
        constexpr float64 kPercent   = 100.0;
        const uint32      entryCount = static_cast<uint32>( _model.getRankRows()[_selectedRank]._listEntry.size() );
        _selectedEntry               = MathUtil::min( _selectedEntry, MathUtil::max( entryCount, 1u ) - 1 ); // 다른 구간 · 되돌리기로 줄이 줄었을 수 있다
        string label;
        for ( uint32 entry = 0; entry < entryCount; ++entry )
        {
            const ScopedEditorID entryID( static_cast<int32>( entry ) );
            ImGui::Text( "%5.1f %%", static_cast<float64>( _model.computeEntryChance( _selectedRank, entry ) ) * kPercent );
            ImGui::SameLine();
            label = _model.getEntryItem( _selectedRank, entry );
            if ( EditorWidgets::drawSelectable( { label.c_str(), _selectedEntry == entry } ) )
                _selectedEntry = entry; // 보기만 바꾼다 — 기록하지 않는다
            EditorAutomationTags::recordFormat( "kartItems.entry.%#", entry );
        }
        const bool bAdd = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdKartItems", "AddEntry" ) } );
        EditorAutomationTags::record( "kartItems.addEntry" );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdKartItems", "RemoveEntry" ) } );
        EditorAutomationTags::record( "kartItems.removeEntry" );
        if ( bAdd )
        {
            const bool bAdded = _model.addEntry( _selectedRank, _selectedEntry );
            reportEdit( bAdded );
            if ( bAdded )
                ++_selectedEntry; // 새 줄은 고른 줄의 바로 뒤다
            return true;
        }
        if ( bRemove )
        {
            reportEdit( _model.removeEntry( _selectedRank, _selectedEntry ) );
            return true;
        }

        // 줄의 칸(`item` · `weight`)은 글 · 수뿐이라 적지 않았을 때의 값이 정의의 기본값이다 — 기본 인스턴스로 읽는다
        const optional<int32> element = _model.findEntryElement( _selectedRank, _selectedEntry );
        if ( element.has_value() )
        {
            const WeightedItemParams entryDefaults{};
            drawFieldRows( "entry", *element, *WeightedItemParams::StaticType(), &entryDefaults );
        }
        return false;
    }
} // namespace sw::editor
