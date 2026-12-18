/**
 * @file SourceControlChangesPanel.cpp
 * @brief 버전 관리 변경 목록 창입니다 — 바뀐 파일 · 고른 파일의 diff · 이력 · 되돌리기(git, 외부 계정 없음).
 * @details 상태와 명령은 `EditorSourceControlSubsystem`(Common/SourceControl, ImGui 없음)이 들고, 이 창은 그리기와 확인만 한다. 언리얼 View Changes(Changelists) 창과
 *          같은 자리이고, 커밋 · 푸시 · 브랜치는 쓰는 사람의 git 도구에 둔다(지원 범위를 툴바 툴팁에 적는다).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorFontSetup.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/SourceControl/EditorSourceControlSubsystem.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/SourceControl/Model/SourceControlChangesViewModel.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    /** @brief 바뀐 파일 표 · 상세(diff · 이력) · 되돌리기 확인을 그리는 도구 창입니다. */
    class SourceControlChangesPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다(`SW_EDITOR_PANEL`). */
        static constexpr const utf8* kPanelID = "source_control_changes";

        /** @brief 창을 만듭니다(닫힌 채 시작한다). */
        SourceControlChangesPanel();

        /** @brief 창 제목입니다. */
        const utf8* getPanelTitle() const override { return "Changes"; }
        /** @brief 툴바 · 표 · 상세를 그립니다. */
        void drawContent() override;
        /** @brief 필요할 때 여는 도구라 닫힌 채 시작합니다. */

    private:
        /** @brief 고른 파일의 Diff · History · Revert 단추와 상세 줄을 그립니다. */
        void drawSelectedDetail();
        /** @brief 되돌리기 확인 모달입니다(저장하지 않은 변경을 버린다). */
        void drawRevertConfirm();

    private:
        string                 _selectedPath;    ///< 고른 파일(저장소 기준 경로). 비었으면 없다
        string                 _revertPath;      ///< 확인을 기다리는 되돌리기
        uint8                  _bOpenRevert : 1; ///< 다음 그리기에서 되돌리기 확인 모달을 연다
        uint8                  _bRequested  : 1; ///< 창을 처음 그릴 때 변경 목록을 청했다
        [[maybe_unused]] uint8 _reserved    : 6;
    };

    namespace
    {
        struct SourceControlChangesPanelInternal
        {
            static constexpr const utf8* kRevertPopupName = "Revert File##SourceControlRevert";

            static const SourceControlChange* findChange( string_view path )
            {
                for ( const SourceControlChange& change : SourceControlChangesViewModel::getSourceControl().getChanges() )
                {
                    if ( change._path == path )
                        return &change;
                }
                return nullptr;
            }

            /** @brief 감시 값 `Editor.SourceControlChangeCount` — 바뀐 파일 수입니다. 아직 목록을 읽지 못했으면 -1 입니다. */
            [[nodiscard]] static bool readChangeCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                if ( SourceControlChangesViewModel::findSourceControl() == nullptr )
                    return false;
                const EditorSourceControlSubsystem& sourceControl = SourceControlChangesViewModel::getSourceControl();
                outValue                                          = sourceControl.hasStatus() ? static_cast<float64>( sourceControl.getChanges().size() ) : -1.0;
                return true;
            }

            /** @brief 감시 값 `Editor.SourceControlTracksChanges` — 공급자가 변경 목록을 다루면(git) 1 입니다. */
            [[nodiscard]] static bool readTracksChanges( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                if ( SourceControlChangesViewModel::findSourceControl() == nullptr )
                    return false;
                outValue = SourceControlChangesViewModel::getSourceControl().getProvider().canTrackChanges() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Editor.SourceControlDetailLines` — 지난 diff · 이력의 줄 수입니다. */
            [[nodiscard]] static bool readDetailLines( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                if ( SourceControlChangesViewModel::findSourceControl() == nullptr )
                    return false;
                outValue = static_cast<float64>( SourceControlChangesViewModel::getSourceControl().getDetailLines().size() );
                return true;
            }
        };
    } // namespace

    SW_EDITOR_PANEL( SourceControlChangesPanel, SourceControlChangesPanel::kPanelID, EditorPanelCategory::Tool, 2047 );
    SW_AUTOMATION_WATCH( editorSourceControlChangeCount, "Editor.SourceControlChangeCount", "Files the Changes window lists (-1 before the first listing)",
                         &SourceControlChangesPanelInternal::readChangeCount, Simulation );
    SW_AUTOMATION_WATCH( editorSourceControlTracksChanges, "Editor.SourceControlTracksChanges", "1 when the source control provider lists changes (git found)",
                         &SourceControlChangesPanelInternal::readTracksChanges, Simulation );
    SW_AUTOMATION_WATCH( editorSourceControlDetailLines, "Editor.SourceControlDetailLines", "Lines of the last diff or history the Changes window read",
                         &SourceControlChangesPanelInternal::readDetailLines, Simulation );

    SourceControlChangesPanel::SourceControlChangesPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _selectedPath{}
        , _revertPath{}
        , _bOpenRevert{ SW_FALSE }
        , _bRequested{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void SourceControlChangesPanel::drawContent()
    {
        EditorSourceControlSubsystem& sourceControl = SourceControlChangesViewModel::getSourceControl();
        if ( _bRequested == SW_FALSE )
        {
            (void)sourceControl.requestStatus(); // git 이 없으면 아래 빈 칸 글이 이유를 말한다
            _bRequested = SW_TRUE;
        }

        if ( const EditorChromeScope toolbar = EditorChrome::beginToolbar( "##scc_toolbar" ) )
        {
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Refresh" ) } ) )
                (void)sourceControl.requestStatus();
            EditorAutomationMarks::record( "sourceControl.refresh" );
            ImGui::SameLine();
            fixed_string<constant::buffer::kMax256> text;
            text.assignFormatTruncated( "%# - %#", sourceControl.getProvider().getName(), sourceControl.isBusy() ? "working..." : "idle" );
            ImGui::TextDisabled( "%s", text.c_str() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSourceControlSubsystem", "ScopeTooltip" ) );
        }

        if ( sourceControl.getProvider().canTrackChanges() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSourceControlSubsystem", "NoGit" ) );
            return;
        }
        if ( sourceControl.getLastError().empty() == false )
        {
            // 공급자 오류를 로그에만 두지 않는다 — 무엇이 졌는지 창에 적는다(색과 글)
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", sourceControl.getLastError().c_str() );
        }
        if ( sourceControl.hasStatus() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSourceControlSubsystem", "Listing" ) );
            return;
        }
        const vector<SourceControlChange>& listChange = sourceControl.getChanges();
        if ( listChange.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSourceControlSubsystem", "NoChanges" ) );
            return;
        }

        // 표는 위, 상세는 아래 — 줄은 선과 정렬로만 나눈다(얼룩 줄 없음)
        const float32             tableHeight = ImGui::GetContentRegionAvail().y * 0.45f;
        constexpr ImGuiTableFlags kFlags      = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp; // 줄 전체가 고르기다 — 몸의 칸 경계가 누름을 먹지 않게 칸 폭은 머리에서만 끈다
        if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "##scc_changes",
                                                                             {
                                                                                 EditorTableColumn::fixed( "Status", EditorWidth::px( EditorPx{ 120.0f }
                                                                                    ) ),
                                                                                 { "Path", ImGuiTableColumnFlags_WidthStretch },
                                                                                 EditorTableColumn::fixed( "Staged", EditorWidth::px( EditorPx{ 60.0f }
                                                                                    ) )
        },
                                                                             kFlags, EditorSize{ EditorWidth::inherit(), EditorHeight::measured( tableHeight ) } ) )
        {
            EditorVirtualList virtualList( static_cast<int32>( listChange.size() ) ); // 에셋을 한꺼번에 가져오면 바뀐 파일이 수천 줄이다 — 보이는 줄만 그린다
            while ( virtualList.step() )
            {
                for ( int32 rowPosition = virtualList.getBegin(); rowPosition < virtualList.getEnd(); ++rowPosition )
                {
                    const uint32               rowIndex = static_cast<uint32>( rowPosition );
                    const SourceControlChange& change   = listChange[rowIndex];
                    const EditorIDScope        idScope( rowPosition );
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex( 0 );
                    if ( EditorWidgets::drawSelectable( { LocalizedText::findEnum( change._kind ), change._path == _selectedPath, EditorSelectableFlags::SpanAllColumns } ) )
                    {
                        _selectedPath = change._path;
                        (void)sourceControl.requestDiff( change._path );
                    }
                    EditorAutomationMarks::recordFormat( "sourceControl.row.%#", rowIndex );
                    ImGui::TableSetColumnIndex( 1 );
                    if ( change._originalPath.empty() )
                        ImGui::TextUnformatted( change._path.c_str() );
                    else
                        ImGui::Text( "%s  <-  %s", change._path.c_str(), change._originalPath.c_str() );
                    ImGui::TableSetColumnIndex( 2 );
                    ImGui::TextDisabled( "%s", change._bStaged ? "yes" : "-" );
                }
            }
        }
        drawSelectedDetail();
        drawRevertConfirm();
    }

    void SourceControlChangesPanel::drawSelectedDetail()
    {
        using Internal                              = SourceControlChangesPanelInternal;
        EditorSourceControlSubsystem& sourceControl = SourceControlChangesViewModel::getSourceControl();
        const SourceControlChange*    pSelected     = Internal::findChange( _selectedPath );
        if ( pSelected == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSourceControlSubsystem", "PickAFile" ) );
            return;
        }
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdButton", "Diff" ) } ) )
            (void)sourceControl.requestDiff( pSelected->_path );
        EditorAutomationMarks::record( "sourceControl.diff" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdButton", "History" ) } ) )
            (void)sourceControl.requestHistory( pSelected->_path );
        EditorAutomationMarks::record( "sourceControl.history" );
        ImGui::SameLine();
        const bool bCanRevert = GitChangeCommands::canRevert( *pSelected );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bCanRevert == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdButton", "Revert" ) } ) )
            {
                _revertPath  = pSelected->_path;
                _bOpenRevert = SW_TRUE;
            }
        }
        EditorAutomationMarks::record( "sourceControl.revert" );
        EditorWidgets::drawTooltip( bCanRevert ? SW_LOCKEY( "EditorSourceControlSubsystem", "RevertTooltip" ) : SW_LOCKEY( "EditorSourceControlSubsystem", "CannotRevertTooltip" ) );
        ImGui::Separator();

        // 상세: diff 는 +/- 줄을 상태 색으로(글자 머리는 그대로 남는다), 이력은 보통 줄. 코드라 고정폭이다
        editor::EditorSectionDesc detailDesc{};
        detailDesc._pID   = "##scc_detail";
        detailDesc._flags = editor::EditorSectionFlags::FillRemaining;
        if ( const EditorChildScope detail = EditorChrome::beginSection( detailDesc ) )
        {
            if ( sourceControl.getDetailPath() != pSelected->_path || sourceControl.getDetailLines().empty() )
            {
                EditorWidgets::drawEmptyHint( pSelected->_kind == SourceControlChangeKind::Untracked ? SW_LOCKEY( "EditorSourceControlSubsystem", "UntrackedNoDiff" )
                                                                                                     : SW_LOCKEY( "EditorSourceControlSubsystem", "NoDetail" ) );
            }
            else
            {
                const EditorStyleScope monoFont( EditorFontSetup::getMonoFont() );
                const bool             bDiff = sourceControl.getDetailOperation() == SourceControlOperation::Diff;
                for ( const string& line : sourceControl.getDetailLines() )
                {
                    const bool bAdded   = bDiff && line.empty() == false && line.front() == '+' && StringUtil::startsWith( line, "+++" ) == false;
                    const bool bRemoved = bDiff && line.empty() == false && line.front() == '-' && StringUtil::startsWith( line, "---" ) == false;
                    if ( bAdded )
                        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "%s", line.c_str() );
                    else if ( bRemoved )
                        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", line.c_str() );
                    else
                        ImGui::TextUnformatted( line.c_str() );
                }
            }
        }
    }

    void SourceControlChangesPanel::drawRevertConfirm()
    {
        using Internal = SourceControlChangesPanelInternal;
        if ( _bOpenRevert == SW_TRUE )
        {
            EditorInputGUI::openPopup( Internal::kRevertPopupName );
            _bOpenRevert = SW_FALSE;
        }
        const EditorPopupScope popupScope = EditorWidgets::beginCenteredModal( Internal::kRevertPopupName );
        if ( popupScope.isOpen() == false )
            return;
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "RevertFileToHead", TextArgumentList().addText( "file", _revertPath.c_str() ) ).c_str() );
        ImGui::Separator();
        const bool bConfirmed = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdButton", "Revert" ) } );
        EditorAutomationMarks::record( "sourceControl.revert.confirm" );
        if ( bConfirmed )
        {
            const SourceControlChange* pChange = Internal::findChange( _revertPath );
            if ( pChange != nullptr )
                (void)SourceControlChangesViewModel::getSourceControl().requestRevert( *pChange ); // 결과와 실패 이유는 창 머리 · 로그에 남는다
            _revertPath.clear();
            ImGui::CloseCurrentPopup();
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Cancel" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Cancel" ) } ) || EditorInputGUI::wasCancelPressed() )
        {
            _revertPath.clear();
            ImGui::CloseCurrentPopup();
        }
    }
} // namespace sw::editor
