/**
 * @file ScheduleDebugPanel.cpp
 * @brief NPC 하루 일정 디버그 창입니다. 살아 있는 `ScheduleSimulation` 의 NPC 를 골라 오늘 타임라인 표와 "지금 왜 이 행동인가"(`explainNPC`) 글을 보입니다.
 * @details 언리얼 Mass/StateTree 디버거 · 유니티 Timeline 디버그 창의 자리다. 일정 시스템을 바꾸지 않는다 — 읽기 질의(`getPlan` · `getNPCView` · `explainNPC` · `dumpTimeline`)만 쓴다.
 *          하루 시간축(`EditorTimeline` 눈금자 · 계획 트랙)은 시뮬레이션을 돌리지 않고 오늘 계획에서 그 시각을 덮는 칸을 짚어 보일 뿐이다. 시스템은 매 프레임 `ScheduleSimulation::collectLiveSystems` 로 다시 찾는다(포인터를 프레임 너머로 들고 있지 않는다).
 *          고름 · 미리 볼 시각 · 행 · 설명 글 · 게시 값은 `ScheduleDebugViewModel`(Model/, ImGui 없음)이 들고, 이 창은 그 값(`ScheduleDebugViewState`)만 그리고 의도를 명령으로 넘긴다.
 */
#include "pch.h"

#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Commands/EditorCommandIDs.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorCommandGUI.h"
#include "Editor/Common/Widgets/EditorTimeline.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Localization/LocalizedText.h"

#include "GameFramework/Plugin/Editor/GameplayTools/Schedule/Model/ScheduleDebugViewModel.h"
#include "GameFramework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class ScheduleDebugPanel
     * @brief NPC 일정 타임라인 · 설명 창입니다.
     */
    class ScheduleDebugPanel final : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "npc_schedule";

        ScheduleDebugPanel();

        const utf8* getPanelTitle() const override { return "NPC Schedule"; }
        void        drawContent() override;

        /** @brief 자동화 감시 값이 읽는 값입니다(모델이 그리기마다 게시한다). */
        const ScheduleDebugPublished& getPublished() const { return _model.getPublished(); }

    private:
        void drawNPCList();
        void drawTimeline();
        void drawExplanation();

    private:
        ScheduleDebugViewModel _model;
        ScheduleDebugViewState _state;         ///< 이번 프레임 값(`_model.gather`) — 멤버라 벡터 자리를 다시 쓴다
        EditorTimelineState    _timelineState; ///< 하루 시간축(눈금자 · 계획 트랙)의 입력 칸 · 구간 상태
    };

    namespace
    {
        struct ScheduleDebugPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 120.0f, 33.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            /** @brief 감시 값이 읽는 값 하나입니다 — 패널 인스턴스가 게시한 값 중 @p pField 를 @p outValue 에 씁니다. 패널이 없으면 false 입니다. */
            [[nodiscard]] static bool readPublished( uint32 ScheduleDebugPublished::* pField, float64& outValue )
            {
                const EditorPanelRegistrySubsystem* pManager = EditorPanelRegistrySubsystem::findInEditorScope();
                const ScheduleDebugPanel*           pPanel   = pManager != nullptr ? pManager->findPanel<ScheduleDebugPanel>() : nullptr;
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getPublished().*pField );
                return true;
            }

            [[nodiscard]] static bool readNPCCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readPublished( &ScheduleDebugPublished::_npcCount, outValue );
            }
            [[nodiscard]] static bool readTimelineRowCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readPublished( &ScheduleDebugPublished::_timelineRowCount, outValue );
            }

            /** @brief 시계 눈금 걸음(분)입니다. 60 진수라 1 · 2 · 5 × 10^n 대신 이것을 쓴다. */
            using ClockTickStepList                              = float64[9];
            static constexpr ClockTickStepList kClockTickStep    = { 1.0, 5.0, 15.0, 30.0, 60.0, 120.0, 180.0, 360.0, 720.0 };
            static constexpr float32           kPlanRowLines     = 1.5f; ///< 계획 트랙 행 높이(글자 줄)
            static constexpr float32           kPastSectionAlpha = 0.4f; ///< 계획을 세우기 전에 끝난 칸의 불투명도(표의 흐린 글과 같다)

            /** @brief 눈금 글을 "HH:MM" 으로 씁니다(`EditorTimelineScale::FormatFn`). */
            static void formatClockTick( float64 minute, utf8* pOut, size_t capacity )
            {
                const string text = ScheduleTimelineRows::formatClock( static_cast<int32>( MathUtil::round( minute ) ) );
                formatstring( pOut, capacity, "%#", text.c_str() );
            }
        };

        /** @brief 고른 NPC 의 오늘 계획을 한 행의 구간으로 줍니다(언리얼 Sequencer 섹션 트랙 꼴). 누른 시각으로 가는 것은 위젯이 한다. */
        struct SchedulePlanTrack final : IEditorTimelineTrackSource
        {
            const vector<ScheduleTimelineRow>& _listRow;

            explicit SchedulePlanTrack( const vector<ScheduleTimelineRow>& listRow )
                : _listRow{ listRow }
            {
            }

            int32   getRowCount() const override { return 1; }
            float32 getRowHeightLines( int32 /*row*/ ) const override { return ScheduleDebugPanelInternal::kPlanRowLines; }
            void    drawRowLabel( int32 /*row*/, float32 /*width*/ ) override {}

            void collectRow( int32 /*row*/, vector<EditorTimelineKey>& /*outListKey*/, vector<EditorTimelineSection>& outListSection ) override
            {
                const uint32 color     = ImGui::GetColorU32( ImGuiCol_Header );
                const uint32 pastColor = ImGui::GetColorU32( ImGuiCol_Header, ScheduleDebugPanelInternal::kPastSectionAlpha );
                for ( const ScheduleTimelineRow& row : _listRow )
                {
                    outListSection.emplace_back( static_cast<float64>( row._startMinute ), static_cast<float64>( row._endMinute ), row._bPast ? pastColor : color, row._activity.c_str(),
                                                 row._bActive );
                }
            }

            void        onRowPressed( int32 /*row*/, const EditorTimelinePress& /*press*/ ) override {}
            void        recordRowMark( int32 /*row*/ ) const override { EditorAutomationMarks::record( "schedule.planTrack" ); }
            const utf8* findRowEmptyHint( int32 /*row*/ ) const override { return SW_LOCKEY( "EdSchedule", "EmptyPlan" ); }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    ScheduleDebugPanel::ScheduleDebugPanel()
        : EditorPanel( EditorPanelOpenState::Closed, ScheduleDebugPanelInternal::kInitialSize ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _model{}
        , _state{}
        , _timelineState{}
    {
    }

    void ScheduleDebugPanel::drawContent()
    {
        gatherViewState( _model, _state );
        if ( _state._bHasSystem == SW_FALSE )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdSchedule", "EmptyHint" ) );
            if ( _state._bPlayStopped != SW_FALSE )
                (void)EditorCommandGUI::drawCommandButton( editorcommand::kPlayStart ); // 다음 할 일 단추(Ability Debugger 와 같은 자리)
            return;
        }
        if ( _state._systemCount > 1 )
        {
            int32 systemIndex = _state._systemIndex;
            EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdSchedule", "SystemIndex" ) ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
            EditorChrome::setNextItemWidthColumns( 16.0f );
            if ( EditorWidgets::inputInt( SW_WIDGET_ID( "##SystemIndex" ), &systemIndex ) )
                _model.selectSystem( systemIndex ); // 다음 프레임부터 그 시스템을 보인다
        }

        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##NPCScheduleList", EditorChrome::measureTextExtent( EditorTextExtent::ofText( 27.0f, 0.0f ) ), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX ) )
            drawNPCList();
        ImGui::SameLine();

        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##ScheduleDetail" ) )
        {
            if ( _state._selectedNPC.has_value() == false )
            {
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdSchedule", "SelectNPCHint" ) );
            }
            else
            {
                drawTimeline();
                drawExplanation();
            }
        }
    }

    void ScheduleDebugPanel::drawNPCList()
    {
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdSchedule", "NPCListTitle" ) );
        ImGui::Separator();
        for ( size_t npcIndex = 0; npcIndex < _state._listNPC.size(); ++npcIndex )
        {
            const string&       npcID     = _state._listNPC[npcIndex];
            const bool          bSelected = _state._selectedNPC.has_value() && *_state._selectedNPC == static_cast<int32>( npcIndex );
            const EditorIDScope idScope( static_cast<int32>( npcIndex ) );
            if ( EditorWidgets::drawSelectable( { npcID.c_str(), bSelected } ) )
                _model.selectNPC( npcID );
            EditorAutomationMarks::recordFormat( "schedule.npc.%#", npcID ); // 자동화가 NPC 를 고를 자리
        }
    }

    void ScheduleDebugPanel::drawTimeline()
    {
        bool bFollowClock = _state._bFollowClock != SW_FALSE;
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdSchedule", "FollowClock" ), &bFollowClock } ) )
            _model.setFollowClock( bFollowClock );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s %s (day %d)", SW_LOCKEY( "EdSchedule", "GameTime" ), ScheduleTimelineRows::formatClock( _state._nowMinute ).c_str(), _state._day );

        // 하루 시간축: 눈금자와 계획 트랙. 누르거나 끌면 미리 볼 시각이 그리로 가고 시계 따라가기가 꺼진다. 보이는 범위는 하루로 고정한다.
        using Internal = ScheduleDebugPanelInternal;
        static constexpr EditorTimelineScale kClockScale{ &Internal::formatClockTick, Internal::kClockTickStep, static_cast<uint32>( SW_COUNT_OF( Internal::kClockTickStep ) ) };
        EditorTimeline                       timeline;
        timeline._pID      = "##scheduleDay";
        timeline._viewEnd  = static_cast<float64>( kScheduleMinutesPerDay );
        timeline._rangeEnd = static_cast<float64>( kScheduleMinutesPerDay - 1 );
        timeline._time     = static_cast<float64>( _state._previewMinute );
        timeline._snap     = 1.0; // 1 분
        timeline._pScale   = &kClockScale;
        timeline._pMark    = "schedule.previewMinute";
        SchedulePlanTrack           planTrack{ _state._listRow };
        const EditorTimelineResult  rulerResult = timeline.drawRuler( _timelineState );
        const EditorTimelineResult  trackResult = timeline.drawTracks( _timelineState, planTrack );
        const EditorTimelineResult& result      = rulerResult._bTimeChanged != SW_FALSE ? rulerResult : trackResult;
        if ( result._bTimeChanged != SW_FALSE )
            _model.setPreviewMinute( static_cast<int32>( MathUtil::round( result._time ) ) );

        const vector<ScheduleTimelineRow>& listRow = _state._listRow;
        const ImGuiTableFlags              flags   = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
        if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "##ScheduleTimeline",
                                                                             { { SW_LOCKEY( "EdSchedule", "ColumnTime" ) },
                                                                               { SW_LOCKEY( "EdSchedule", "ColumnTravel" ) },
                                                                               { SW_LOCKEY( "EdSchedule", "ColumnPlace" ) },
                                                                               { SW_LOCKEY( "EdSchedule", "ColumnActivity" ) },
                                                                               { SW_LOCKEY( "EdSchedule", "ColumnSource" ) } },
                                                                             flags, EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, 14.0f ) ) ) )
        {
            for ( const ScheduleTimelineRow& row : listRow )
            {
                ImGui::TableNextRow();
                if ( row._bActive )
                    ImGui::TableSetBgColor( ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32( ImGuiCol_Header ) );
                EditorStyleScope textColor;
                if ( row._bPast )
                    textColor.push( EditorStyleColor{ ImGuiCol_Text, SW_THEME_COLOR( "Base", "TextMuted" ) } );
                ImGui::TableSetColumnIndex( 0 );
                ImGui::TextUnformatted( row._time.c_str() );
                ImGui::TableSetColumnIndex( 1 );
                ImGui::TextUnformatted( row._travel.c_str() );
                ImGui::TableSetColumnIndex( 2 );
                ImGui::TextUnformatted( row._place.c_str() );
                ImGui::TableSetColumnIndex( 3 );
                ImGui::TextUnformatted( row._activity.c_str() );
                ImGui::TableSetColumnIndex( 4 );
                ImGui::TextUnformatted( row._source.c_str() );
            }
            if ( listRow.empty() )
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdSchedule", "EmptyPlan" ) );
            }
        }
    }

    void ScheduleDebugPanel::drawExplanation()
    {
        // 글은 지금 시각 기준이다 — 슬라이더 미리 보기와 상관없이 그대로 보인다. 머리의 열림을 모델에 알려 닫힌 글은 짓지 않는다.
        const EditorTreeNodeScope explanationShownHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSchedule", "WhyNow" ), EditorTreeNodeFlags::DefaultOpen } );
        const bool                bExplanationShown      = explanationShownHeader.isOpen();
        if ( bExplanationShown )
            ImGui::TextUnformatted( _state._explanation.c_str(), _state._explanation.c_str() + _state._explanation.size() );
        const EditorTreeNodeScope rawTimelineShownHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSchedule", "RawTimeline" ) } );
        const bool                bRawTimelineShown      = rawTimelineShownHeader.isOpen();
        if ( bRawTimelineShown )
            ImGui::TextUnformatted( _state._rawTimeline.c_str(), _state._rawTimeline.c_str() + _state._rawTimeline.size() );
        _model.setTextShown( bExplanationShown, bRawTimelineShown );
    }

    SW_EDITOR_PANEL( ScheduleDebugPanel, ScheduleDebugPanel::kPanelID, EditorPanelCategory::Custom, 9310 );

    SW_AUTOMATION_WATCH( editorNPCScheduleCount, "Editor.NPCScheduleCount", "NPCs of the schedule system the NPC Schedule window shows",
                         &ScheduleDebugPanelInternal::readNPCCount, Simulation );
    SW_AUTOMATION_WATCH( editorScheduleTimelineRowCount, "Editor.ScheduleTimelineRowCount", "Rows of today's timeline for the NPC picked in the NPC Schedule window",
                         &ScheduleDebugPanelInternal::readTimelineRowCount, Simulation );
} // namespace sw::editor
