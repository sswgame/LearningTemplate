#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Editor/ParkLayoutPanel.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Panels/Scene/Model/SceneViewModel.h"

#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Editor/ParkLayoutPreviewSubsystem.h"

#include <imgui.h>

namespace sw
{
    // ThemePark 키트의 글(엔진 현지화 폴더의 `editorplugins/themepark/`) — 이 모듈이 올라온 동안 조회 사슬에 든다. 에디터 모듈이라 배포 팩에 담지 않는다(언리얼 플러그인 현지화 타깃)
    SW_LOCALIZATION_PROJECT( ThemeParkKit, "engine/localization/editorplugins/themepark/themepark.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    namespace
    {
        struct ParkLayoutPanelInternal
        {
            /** @brief 읽힌 공원 배치의 놀이기구 수입니다(감시 값 `Editor.ParkLayoutRideCount`). 배치를 읽지 않았으면 값을 내지 않는다. */
            [[nodiscard]] static bool readRideCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ParkLayoutPreviewSubsystem* pPreview = ParkLayoutPreviewSubsystem::find();
                if ( pPreview == nullptr || pPreview->isLoaded() == false )
                    return false;
                outValue = static_cast<float64>( pPreview->getRides().size() );
                return true;
            }

            /** @brief 정문으로 카메라를 옮길 때 담을 반지름(m)입니다. 정문은 데이터에 크기가 없다. */
            static constexpr float32 kGateFocusRadius = 4.0f;

            /** @brief 표 칸의 오른쪽 끝에 글을 그립니다(표의 숫자는 오른쪽 정렬이다 — docs/agents/EditorUI.md). */
            static void drawRightAligned( const utf8* pText, bool bMuted )
            {
                const float32 textWidth = ImGui::CalcTextSize( pText ).x;
                ImGui::SetCursorPosX( ImGui::GetCursorPosX() + MathUtil::max( 0.0f, ImGui::GetContentRegionAvail().x - textWidth ) );
                if ( bMuted )
                    ImGui::TextDisabled( "%s", pText );
                else
                    ImGui::TextUnformatted( pText );
            }

            static void drawNumberCell( int32 value )
            {
                fixed_string<constant::buffer::kMax32> text;
                formatstring( text.data(), text.capacity(), "%#", value );
                drawRightAligned( text.c_str(), false );
            }

            /** @brief 놀이기구의 배치 문제를 한 줄로 만듭니다. */
            static string makeIssueText( const ParkLayoutViewModel& model, const ParkRidePreview& ride )
            {
                StringBuilder<constant::buffer::kMax512> text;
                for ( const ParkRideIssue& issue : ride._listIssue )
                {
                    if ( text.size() > 0 )
                        text.append( ", " );
                    const string& otherName = model.getRides()[issue._otherRide]._name;
                    switch ( issue._kind )
                    {
                        case ParkRideIssueKind::Overlap:
                            text.append( SW_LOCKEYFORMAT( "EdPluginParkLayout", "IssueOverlap", TextArgumentList().addText( "name", otherName ) ) );
                            break;
                        case ParkRideIssueKind::EntranceInsideFootprint:
                            text.append( SW_LOCKEY( "EdPluginParkLayout", "IssueEntrance" ) );
                            break;
                        case ParkRideIssueKind::DuplicateID:
                            text.append( SW_LOCKEYFORMAT( "EdPluginParkLayout", "IssueDuplicateID", TextArgumentList().addText( "name", otherName ) ) );
                            break;
                    }
                }
                return string( text.view() );
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorParkLayoutRideCount, "Editor.ParkLayoutRideCount", "Rides of the park layout the Park Layout preview read (fails while it has not read one)",
                         &ParkLayoutPanelInternal::readRideCount, Simulation );

    // [doc:panel-draw]
    ParkLayoutPanel::ParkLayoutPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _filter{}
    {
    }

    void ParkLayoutPanel::drawContent()
    {
        ParkLayoutPreviewSubsystem* pPreview = ParkLayoutPreviewSubsystem::find();
        if ( pPreview == nullptr )
            return; // 이 확장의 서브시스템이 아직 걸리지 않았다(프레임 앞 sync 전)
        ParkLayoutPreviewSubsystem& preview = *pPreview;
        bool                        bForce  = false;
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Refresh" ), SW_LOCKEY( "EdPluginButton", "Reload" ), "Reload" ) } ) )
            bForce = true;
        EditorAutomationMarks::record( "themepark.layout.reload" );
        // [/doc:panel-draw]
        const bool bReread = preview.refresh( bForce );
        if ( preview.isLoaded() == false )
        {
            const string hint = preview.isMissing() ? SW_LOCKEYFORMAT( "EdPluginParkLayout", "NoLayoutHint", TextArgumentList().addText( "path", preview.getLayoutPath() ) )
                                                    : SW_LOCKEYFORMAT( "EdPluginParkLayout", "ReadFailedHint", TextArgumentList().addText( "path", preview.getLayoutPath() ) );
            EditorWidgets::drawEmptyHint( hint.c_str() );
            return;
        }
        if ( bReread && bForce )
            SW_LOG_INFO_ID( "ParkLayoutPanel.ParkLayoutReloadedRequest", "Park layout reloaded on request" );

        ParkLayoutViewModel& model = preview.editModel();
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Map" ), SW_LOCKEY( "EdPluginParkLayout", "FocusGate" ), "FocusGate" ) } ) )
            (void)SceneViewModel::requestFocus( model.getGatePosition(), ParkLayoutPanelInternal::kGateFocusRadius ); // 씬 뷰가 닫혀 있으면 할 일이 없다
        EditorAutomationMarks::record( "themepark.layout.gate" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginParkLayout", "FocusGateTip" ) );

        // 정렬은 표를 연 뒤에야 알 수 있어 건수는 거르기로 먼저 센다(정렬은 건수를 바꾸지 않는다).
        const uint32           rideCount = static_cast<uint32>( model.getRides().size() );
        const EditorListFilter filter{ _filter.c_str() };
        vector<uint32>         listRow;
        model.collectRows( filter, ParkRideSortColumn::FileOrder, SortOrder::Ascending, listRow );
        (void)EditorWidgets::drawFilterBar( "##ParkRideFilter", _filter, nullptr, static_cast<uint32>( listRow.size() ), rideCount, nullptr, "themepark.layout.filter" );
        if ( listRow.empty() )
        {
            EditorWidgets::drawNoSearchResultHint( filter.getText() );
            return;
        }

        // 맨 아래 상태 줄 자리를 남긴다. 처음 정렬은 파일 순서다(SortTristate — 없으면 첫 칸으로 정렬된 채 시작한다).
        constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate;
        // 정렬 명세가 돌려줄 열 id 가 곧 정렬 기준이다
        const auto sortColumn = []( const utf8* pLabel, ParkRideSortColumn column )
        { return EditorTableColumn{ pLabel }.withUserID( static_cast<uint32>( column ) ); };
        if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "##ParkRides",
                                                                             {
                                                                                 sortColumn( SW_LOCKEY( "EdPluginParkLayout", "ColumnRide" ), ParkRideSortColumn::Name ),
                                                                                 sortColumn( SW_LOCKEY( "EdPluginParkLayout", "ColumnCost" ), ParkRideSortColumn::BuildCost ),
                                                                                 sortColumn( SW_LOCKEY( "EdPluginParkLayout", "ColumnCapacity" ), ParkRideSortColumn::Capacity ),
                                                                                 sortColumn( SW_LOCKEY( "EdPluginParkLayout", "ColumnTime" ), ParkRideSortColumn::Time ),
                                                                                 sortColumn( SW_LOCKEY( "EdPluginParkLayout", "ColumnPrice" ), ParkRideSortColumn::Price ),
                                                                                 { SW_LOCKEY( "EdPluginParkLayout", "ColumnCheck" ), ImGuiTableColumnFlags_NoSort }
        },
                                                                             kTableFlags, EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            const ImGuiTableSortSpecs* pSortState = ImGui::TableGetSortSpecs();
            if ( pSortState != nullptr && pSortState->SpecsCount > 0 )
            {
                model.collectRows( filter, static_cast<ParkRideSortColumn>( pSortState->Specs[0].ColumnUserID ),
                                   pSortState->Specs[0].SortDirection == ImGuiSortDirection_Descending ? SortOrder::Descending : SortOrder::Ascending, listRow );
            }

            const vector<ParkRidePreview>& listRide = model.getRides();
            for ( const uint32 rideIndex : listRow )
            {
                const ParkRidePreview& ride = listRide[rideIndex];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                {
                    const EditorIDScope idScope( static_cast<int32>( rideIndex ) );
                    if ( EditorWidgets::drawSelectable( { ride._name.c_str(), rideIndex == model.getSelectedRide(), EditorSelectableFlags::SpanAllColumns | EditorSelectableFlags::AllowDoubleClick } ) )
                        model.selectRide( rideIndex );
                    if ( EditorInputGUI::wasItemDoubleClicked() )
                        (void)SceneViewModel::requestFocus( ride.computeFocusCenter(), ride.computeFocusRadius() ); // 씬 뷰가 닫혀 있으면 할 일이 없다
                }
                fixed_string<constant::buffer::kMax64> mark;
                formatstring( mark.data(), mark.capacity(), "themepark.layout.ride.%#", rideIndex );
                EditorAutomationMarks::record( mark.c_str() ); // 시나리오가 줄을 두 번 눌러 카메라를 옮긴다 — 번호는 파일 순서라 정렬해도 그대로다
                ImGui::TableSetColumnIndex( 1 );
                ParkLayoutPanelInternal::drawNumberCell( ride._buildCost );
                ImGui::TableSetColumnIndex( 2 );
                ParkLayoutPanelInternal::drawNumberCell( ride._capacity );
                ImGui::TableSetColumnIndex( 3 );
                ParkLayoutPanelInternal::drawNumberCell( static_cast<int32>( ride._timeSeconds.toSeconds() ) );
                ImGui::TableSetColumnIndex( 4 );
                if ( ride._bCoaster )
                    ParkLayoutPanelInternal::drawRightAligned( "-", true ); // 코스터의 탑승료는 테스트 운행이 정한다
                else
                    ParkLayoutPanelInternal::drawNumberCell( ride._price );
                ImGui::TableSetColumnIndex( 5 );
                if ( ride._listIssue.empty() == false )
                    ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "%s", ParkLayoutPanelInternal::makeIssueText( model, ride ).c_str() );
            }
        }
        const string status = SW_LOCKEYFORMAT( "EdPluginParkLayout", "Summary",
                                               TextArgumentList()
                                                   .addInteger( "cost", model.computeTotalBuildCost() )
                                                   .addInteger( "cash", model.getStartingCash() )
                                                   .addInteger( "fee", model.getEntryFee() )
                                                   .addInteger( "issues", model.countIssues() ) );
        EditorWidgets::drawPanelStatus( status.c_str() );
    }

    // [doc:panel-register]
    SW_EDITOR_PANEL( ParkLayoutPanel, ParkLayoutPanel::kPanelID, EditorPanelCategory::Custom, 9000 );
    // [/doc:panel-register]
} // namespace sw::editor
