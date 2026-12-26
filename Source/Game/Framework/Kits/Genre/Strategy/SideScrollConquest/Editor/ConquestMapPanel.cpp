/**
 * @file ConquestMapPanel.cpp
 * @brief 횡스크롤 정복의 거점 편집 창입니다. 거점(`*.conquest.xml` 의 `<Site>`)을 가로 줄 위에서 끌어 옮기고, 점령 반경과 주인을 눈으로 보며 고른 거점의 칸을 고칩니다.
 * @details 전장이 x 축 하나라 지도도 줄 하나다(킹덤 투 크라운식 전선). 플레이어가 왼쪽에서 오른쪽으로 쳐들어가므로 거점 사이의 거리와 주인의 차례가 곧 난이도다.
 *          문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 편집 명령은 `ConquestMapEditModel`(Model/, ImGui 없음)이 든다. 옮기기는 놓을 때 한 번 명령을 불러 한 번이 되돌리기 한 단계다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorPlaneCanvas.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Catalog/CatalogDomainPanel.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Editor/Model/ConquestMapEditModel.h"

#include <imgui.h>

namespace sw
{
    // SideScrollConquest 키트의 에디터 확장 글(에디터 현지화 폴더의 `plugins/side_scroll_conquest/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 에디터 모듈이라 배포 팩에 담지 않는다.
    SW_LOCALIZATION_PROJECT( SideScrollConquestKitEditor, "editor/localization/plugins/side_scroll_conquest/side_scroll_conquest.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    /**
     * @class ConquestMapPanel
     * @brief 파일 머리말 참고.
     */
    class ConquestMapPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorPanelSize kInitialSize   = EditorPanelSize::ofText( 130.0f, 40.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32         kListColumns   = 28.0f;                                    ///< 거점 목록 폭(글자 칸 수)
        static constexpr float32         kMapLines      = 12.0f;                                    ///< 전선 지도 높이(줄 수)
        static constexpr float32         kMapPadRatio   = 0.1f;                                     ///< 지도 가장자리 여유(전선 길이의 비) — 거점을 밖으로 끌어 낼 자리
        static constexpr float32         kMapMinExtent  = 10.0f;                                    ///< 거점이 한 자리에 모여도 보이는 범위의 최소 폭
        static constexpr float32         kFrontLineSize = 2.0f;                                     ///< 전선 줄의 굵기

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "conquest_map";

        ConquestMapPanel();

        const utf8* getPanelTitle() const override { return "Conquest Map Editor"; }

        /** @brief 연 파일의 거점 수입니다(감시 값 `Editor.ConquestMapSiteCount`). */
        uint32 getSiteCount() const { return static_cast<uint32>( _model.getSiteElements().size() ); }
        /** @brief 고른 거점의 자리입니다(감시 값 `Editor.ConquestMapSiteX`). 거점이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetSiteX( float32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override { _selectedSite = 0; }
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdConquestMap", "NoFileHint" ); }

    private:
        void drawFrontMap();

    private:
        ConquestMapEditModel   _model;
        EditorPlaneCanvasState _mapState;     ///< 전선 지도의 끄는 손잡이
        uint32                 _selectedSite; ///< 고른 거점의 번호
    };

    namespace
    {
        struct ConquestMapPanelInternal
        {
            /** @brief 주인 @p owner(팀 번호)의 점령 반경 색입니다. */
            static uint32 getOwnerColor( int32 owner )
            {
                if ( owner == kConquestPlayerTeam )
                    return ImGui::GetColorU32( ImGuiCol_CheckMark );
                return ImGui::GetColorU32( owner == kConquestEnemyTeam ? ImGuiCol_PlotLinesHovered : ImGuiCol_TextDisabled );
            }

            static const utf8* getOwnerName( int32 owner )
            {
                if ( owner == kConquestPlayerTeam )
                    return SW_LOCKEY( "EdConquestMap", "OwnerPlayer" );
                return owner == kConquestEnemyTeam ? SW_LOCKEY( "EdConquestMap", "OwnerEnemy" ) : SW_LOCKEY( "EdConquestMap", "OwnerNeutral" );
            }
        };
    } // namespace

    SW_EDITOR_PANEL( ConquestMapPanel, ConquestMapPanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorConquestMapSiteCount, "Editor.ConquestMapSiteCount", "Sites of the file open in the Conquest Map Editor window", ConquestMapPanel, &ConquestMapPanel::getSiteCount,
                                   Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorConquestMapSiteX, "Editor.ConquestMapSiteX", "X of the site selected in the Conquest Map Editor window", ConquestMapPanel, &ConquestMapPanel::tryGetSiteX, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorConquestMapValidation, "Editor.ConquestMapValidation", "CatalogValidationState name of the last game-loader check of the Conquest Map Editor window", ConquestMapPanel,
                                   &ConquestMapPanel::getValidationState, Simulation );

    ConquestMapPanel::ConquestMapPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "conquestMap", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _mapState{}
        , _selectedSite{ 0 }
    {
    }

    bool ConquestMapPanel::tryGetSiteX( float32& outValue ) const
    {
        if ( _selectedSite >= getSiteCount() )
            return false;
        outValue = _model.getCatalog().getSites()[_selectedSite]._x;
        return true;
    }

    void ConquestMapPanel::drawCatalogList()
    {
        for ( uint32 site = 0; site < getSiteCount(); ++site )
        {
            const ConquestSiteDef& def = _model.getCatalog().getSites()[site];
            const ScopedEditorID   idScope( static_cast<int32>( site ) );
            if ( EditorWidgets::drawSelectable( { def._id.c_str(), _selectedSite == site } ) )
                _selectedSite = site;
            EditorAutomationTags::recordFormat( "conquestMap.item.%#", def._id.c_str() ); // 시나리오가 거점을 고른다(side_scroll_conquest/editor/conquest_map_edit)
        }
    }

    void ConquestMapPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        if ( getSiteCount() == 0 )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdConquestMap", "NoSiteHint" ) );
            return;
        }
        _selectedSite = MathUtil::min( _selectedSite, getSiteCount() - 1 );
        drawFrontMap();
        // 지도의 명령은 카탈로그를 다시 읽는다 — 여기서 번호로 다시 찾는다
        const ConquestSiteDef& site = _model.getCatalog().getSites()[_selectedSite];
        ImGui::SeparatorText( site._id.c_str() );
        ImGui::TextDisabled( "%s", ConquestMapPanelInternal::getOwnerName( site._owner ) );
        drawFieldRows( "site", _model.getSiteElements()[_selectedSite], *ConquestSiteDef::StaticType(), &site );
    }

    void ConquestMapPanel::drawFrontMap()
    {
        const vector<ConquestSiteDef>& listSite = _model.getCatalog().getSites();
        const float2                   front    = _model.computeFrontRange();
        const float32                  pad      = MathUtil::max( front._y - front._x, kMapMinExtent ) * kMapPadRatio;
        float32                        halfView = pad; // 지도의 세로는 점령 반경의 원이 들어갈 만큼만 보인다
        for ( const ConquestSiteDef& site : listSite )
        {
            halfView = MathUtil::max( halfView, site._captureRadius + pad );
        }

        optional<uint32> movedSite;
        float32          movedX = 0.0f;
        {
            EditorPlaneCanvas canvas( "##conquestFront", EditorHeight::lines( kMapLines ), float2{ front._x - pad, -halfView }, float2{ front._y + pad, halfView }, _mapState );
            canvas.drawGrid( "conquestMap.map" );
            canvas.drawLine( float2{ front._x - pad, 0.0f }, float2{ front._y + pad, 0.0f }, ImGui::GetColorU32( ImGuiCol_PlotLines ), kFrontLineSize );
            for ( uint32 site = 0; site < static_cast<uint32>( listSite.size() ); ++site )
            {
                const ConquestSiteDef&        def    = listSite[site];
                const EditorPlaneHandleResult handle = canvas.drawHandle( static_cast<int32>( site ), float2{ def._x, 0.0f }, site == _selectedSite );
                EditorAutomationTags::recordFormat( "conquestMap.site.%#", def._id.c_str() ); // 시나리오가 거점을 끈다
                EditorWidgets::drawTooltip( def._id.c_str() );
                canvas.drawCircle( float2{ handle._position._x, 0.0f }, def._captureRadius, ConquestMapPanelInternal::getOwnerColor( def._owner ) );
                if ( handle._bPressed )
                    _selectedSite = site; // 보기만 바꾼다 — 기록하지 않는다
                if ( handle._bReleased )
                {
                    movedSite = site;
                    movedX    = handle._position._x; // 거점은 x 만 든다 — 세로로 끈 만큼은 버린다
                }
            }
        }
        if ( movedSite.has_value() )
            reportEdit( _model.setSitePosition( *movedSite, movedX ) );
    }
} // namespace sw::editor
