/**
 * @file SourceControlChangesPanel.cpp
 * @brief 버전 관리 변경 목록 창입니다 — 바뀐 파일 · 고른 파일의 diff · 이력 · 되돌리기(git, 외부 계정 없음).
 * @details 상태와 명령은 `EditorSourceControlSubsystem`(Base/SourceControl, ImGui 없음)이 들고, 이 창은 그리기와 확인만 한다. 언리얼 View Changes(Changelists) 창과
 *          같은 자리이고, 커밋 · 푸시 · 브랜치는 쓰는 사람의 git 도구에 둔다(지원 범위를 툴바 툴팁에 적는다).
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/SourceControl/EditorSourceControlSubsystem.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorFontSetup.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kTableHeightRatio  = 0.45f;  ///< 변경 표가 패널 높이에서 차지하는 비(아래는 상세)
        constexpr float32 kStatusColumnWidth = 120.0f; ///< 논리 px
        constexpr float32 kStagedColumnWidth = 60.0f;
    } // namespace

    /** @brief 바뀐 파일 표 · 상세(diff · 이력) · 되돌리기 확인을 그리는 도구 창입니다. */
    class SourceControlChangesPanel : public EditorPanel
    {
    private:
        static constexpr const utf8* kRevertPopupName = "Revert File##SourceControlRevert";

        static const SourceControlChange* findChange( string_view path )
        {
            return VectorUtil::findBy<&SourceControlChange::_path>( EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>().getChanges(), path );
        }

    public:
        // 감시 값(`SW_AUTOMATION_WATCH`)은 이름 공간 범위에서 이 함수의 주소를 잡는다.
        /** @brief 감시 값 `Editor.SourceControlChangeCount` — 바뀐 파일 수입니다. 아직 목록을 읽지 못했으면 -1 입니다. */
        [[nodiscard]] static bool tryGetChangeCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorSourceControlSubsystem* const pSourceControl = EditorSubsystem::findInEditorScope<EditorSourceControlSubsystem>();
            if ( pSourceControl == nullptr )
                return false;
            outValue = pSourceControl->hasStatus() ? static_cast<float64>( pSourceControl->getChanges().size() ) : -1.0;
            return true;
        }

        /** @brief 감시 값 `Editor.SourceControlTracksChanges` — 공급자가 변경 목록을 다루면(git) 1 입니다. */
        [[nodiscard]] static bool tryGetTracksChanges( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorSourceControlSubsystem* const pSourceControl = EditorSubsystem::findInEditorScope<EditorSourceControlSubsystem>();
            if ( pSourceControl == nullptr )
                return false;
            outValue = pSourceControl->getProvider().canTrackChanges() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 감시 값 `Editor.SourceControlDetailLines` — 지난 diff · 이력의 줄 수입니다. */
        [[nodiscard]] static bool tryGetDetailLines( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorSourceControlSubsystem* const pSourceControl = EditorSubsystem::findInEditorScope<EditorSourceControlSubsystem>();
            if ( pSourceControl == nullptr )
                return false;
            outValue = static_cast<float64>( pSourceControl->getDetailLines().size() );
            return true;
        }

        /** @brief 패널 id 입니다(`SW_EDITOR_PANEL`). */
        static constexpr const utf8* kPanelID = "source_control_changes";

        /** @brief 창을 만듭니다(닫힌 채 시작한다). */
        SourceControlChangesPanel();

        /** @brief 창 제목입니다. */
        const utf8* getPanelTitle() const override { return "Changes"; }

    protected:
        /** @brief 툴바 · 표 · 상세를 그립니다. */
        void drawContent() override;

    private:
        /** @brief 고른 파일의 Diff · History · Revert 단추와 상세 줄을 그립니다. */
        void drawSelectedDetail();
        /** @brief 되돌리기 확인 모달입니다(저장하지 않은 변경을 버린다). */
        void drawRevertConfirm();

    private:
        string                 _selectedPath;   ///< 고른 파일(저장소 기준 경로). 비었으면 없다
        string                 _revertPath;     ///< 확인을 기다리는 되돌리기
        EditorDeferredPopup    _openRevert;     ///< 다음 그리기에서 되돌리기 확인 모달을 연다
        uint8                  _bRequested : 1; ///< 창을 처음 그릴 때 변경 목록을 청했다
        [[maybe_unused]] uint8 _reserved   : 7;
    };

    SW_EDITOR_PANEL( SourceControlChangesPanel, SourceControlChangesPanel::kPanelID, EditorPanelCategory::Tool, SourceControlChanges );
    SW_AUTOMATION_WATCH( editorSourceControlChangeCount, "Editor.SourceControlChangeCount", "Files the Changes window lists (-1 before the first listing)",
                         &SourceControlChangesPanel::tryGetChangeCount, Simulation );
    SW_AUTOMATION_WATCH( editorSourceControlTracksChanges, "Editor.SourceControlTracksChanges", "1 when the source control provider lists changes (git found)",
                         &SourceControlChangesPanel::tryGetTracksChanges, Simulation );
    SW_AUTOMATION_WATCH( editorSourceControlDetailLines, "Editor.SourceControlDetailLines", "Lines of the last diff or history the Changes window read",
                         &SourceControlChangesPanel::tryGetDetailLines, Simulation );

    SourceControlChangesPanel::SourceControlChangesPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _selectedPath{}
        , _revertPath{}
        , _openRevert{}
        , _bRequested{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void SourceControlChangesPanel::drawContent()
    {
        EditorSourceControlSubsystem& sourceControl = EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>();
        if ( _bRequested == SW_FALSE )
        {
            (void)sourceControl.requestStatus(); // git 이 없으면 아래 빈 칸 글이 이유를 말한다
            _bRequested = SW_TRUE;
        }

        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Refresh" ) } ) )
                (void)sourceControl.requestStatus();
            EditorAutomationTags::record( "sourceControl.refresh" );
            ImGui::SameLine();
            fixed_string<constant::buffer::kMax256> text;
            formatstring( text, "%# - %#", sourceControl.getProvider().getName(), sourceControl.isBusy() ? "working..." : "idle" );
            ImGui::TextDisabled( "%s", text.c_str() );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSourceControlSubsystem", "ScopeTooltip" ) );
        }

        if ( sourceControl.getProvider().canTrackChanges() == false )
        {
            drawEmptyState( SW_LOCKEY( "EditorSourceControlSubsystem", "NoGit" ) );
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
            drawEmptyState( SW_LOCKEY( "EditorSourceControlSubsystem", "NoChanges" ) );
            return;
        }

        // 표는 위, 상세는 아래 — 줄은 선과 정렬로만 나눈다(얼룩 줄 없음)
        const float32             tableHeight = ImGui::GetContentRegionAvail().y * kTableHeightRatio;
        constexpr ImGuiTableFlags kFlags      = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp; // 줄 전체가 고르기다 — 몸의 칸 경계가 누름을 먹지 않게 칸 폭은 머리에서만 끈다
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##scc_changes",
                                                                              {
                                                                                  EditorWidgets::TableColumn::fixed( "Status", EditorWidth::px( EditorPx{ kStatusColumnWidth }
                                                                                     ) ),
                                                                                  { "Path", ImGuiTableColumnFlags_WidthStretch },
                                                                                  EditorWidgets::TableColumn::fixed( "Staged", EditorWidth::px( EditorPx{ kStagedColumnWidth }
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
                    const ScopedEditorID       idScope( rowPosition );
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex( 0 );
                    if ( EditorWidgets::drawSelectable( { LocalizedText::findEnum( change._type ), change._path == _selectedPath, EditorSelectableFlags::SpanAllColumns } ) )
                    {
                        _selectedPath = change._path;
                        (void)sourceControl.requestDiff( change._path );
                    }
                    EditorAutomationTags::recordFormat( "sourceControl.row.%#", rowIndex );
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
        EditorSourceControlSubsystem& sourceControl = EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>();
        const SourceControlChange*    pSelected     = findChange( _selectedPath );
        if ( pSelected == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSourceControlSubsystem", "PickAFile" ) );
            return;
        }
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "Diff" ) } ) )
            (void)sourceControl.requestDiff( pSelected->_path );
        EditorAutomationTags::record( "sourceControl.diff" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "History" ) } ) )
            (void)sourceControl.requestHistory( pSelected->_path );
        EditorAutomationTags::record( "sourceControl.history" );
        ImGui::SameLine();
        const bool bCanRevert = GitChangeCommands::canRevert( *pSelected );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanRevert == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "Revert" ) } ) )
            {
                _revertPath = pSelected->_path;
                _openRevert.request();
            }
        }
        EditorAutomationTags::record( "sourceControl.revert" );
        EditorWidgets::drawTooltip( bCanRevert ? SW_LOCKEY( "EditorSourceControlSubsystem", "RevertTooltip" ) : SW_LOCKEY( "EditorSourceControlSubsystem", "CannotRevertTooltip" ) );
        ImGui::Separator();

        // 상세: diff 는 +/- 줄을 상태 색으로(글자 머리는 그대로 남는다), 이력은 보통 줄. 코드라 고정폭이다
        editor::EditorChrome::SectionDesc detailDesc{};
        detailDesc._pID   = "##scc_detail";
        detailDesc._flags = editor::EditorSectionFlags::FillRemaining;
        if ( const ScopedEditorChild detail = EditorChrome::beginSection( detailDesc ) )
        {
            if ( sourceControl.getDetailPath() != pSelected->_path || sourceControl.getDetailLines().empty() )
            {
                EditorWidgets::drawEmptyHint( pSelected->_type == SourceControlChangeType::Untracked ? SW_LOCKEY( "EditorSourceControlSubsystem", "UntrackedNoDiff" )
                                                                                                     : SW_LOCKEY( "EditorSourceControlSubsystem", "NoDetail" ) );
            }
            else
            {
                const ScopedEditorStyle monoFont( EditorSubsystem::getInEditorScope<const EditorFontSetup>().getMonoFont() );
                const bool              bDiff    = sourceControl.getDetailOperation() == SourceControlOperation::Diff;
                const vector<string>&   listLine = sourceControl.getDetailLines();
                EditorVirtualList       virtualList( static_cast<int32>( listLine.size() ) ); // 큰 에셋의 diff 는 수만 줄이다 — 보이는 줄만 그린다(고정폭이라 줄 높이가 같다)
                while ( virtualList.step() )
                {
                    for ( int32 row = virtualList.getBegin(); row < virtualList.getEnd(); ++row )
                    {
                        const string& line     = listLine[static_cast<size_t>( row )];
                        const bool    bAdded   = bDiff && line.empty() == false && line.front() == '+' && StringUtil::startsWith( line, "+++" ) == false;
                        const bool    bRemoved = bDiff && line.empty() == false && line.front() == '-' && StringUtil::startsWith( line, "---" ) == false;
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
    }

    void SourceControlChangesPanel::drawRevertConfirm()
    {
        _openRevert.openIfRequested( kRevertPopupName );
        const ScopedEditorPopup popupScope = EditorWidgets::beginCenteredModal( kRevertPopupName );
        if ( popupScope.isOpen() == false )
            return;
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "RevertFileToHead", TextArgumentList().addText( "file", _revertPath.c_str() ) ).c_str() );
        ImGui::Separator();
        const optional<ConfirmDialogResult> choice = EditorWidgets::drawConfirmCancel( { SW_LOCKEY( "EdButton", "Revert" ), "sourceControl.revert.confirm" } );
        if ( choice == nullopt )
            return;
        const SourceControlChange* pChange = choice == ConfirmDialogResult::Accepted ? findChange( _revertPath ) : nullptr;
        if ( pChange != nullptr )
            (void)EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>().requestRevert( *pChange ); // 결과와 실패 이유는 창 머리 · 로그에 남는다
        _revertPath.clear();
    }
} // namespace sw::editor
