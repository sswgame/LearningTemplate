/**
 * @file PackagingPanel.cpp
 * @brief 패키징 창입니다. 플랫폼 · 타깃 · 백엔드 · 산출 폴더를 고르고 `Scripts/packaging/build_package.py` 를 새 프로세스로 띄웁니다(언리얼 Package Project).
 * @details 설정 · 실행 잡 · 진행 · 로그 줄은 `PackagingViewModel`(Model/, ImGui 없음)이 들고, 이 창은 그리기만 한다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Panels/Session/Packaging/Model/PackagingViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kOutputFolderColumns = 43.0f; ///< 글자 칸 수
    } // namespace

    /** @brief 배포 패키지를 만드는 도구 창입니다. 진행은 진입점의 `[package]` 줄로 읽습니다. */
    class PackagingPanel : public EditorPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 96.0f, 27.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        /** @brief 짧은 이름 콤보(플랫폼 · 타깃)의 폭입니다(DPI 배율 전). */
        static constexpr float32 kShortComboColumns = 17.0f;
        static constexpr float32 kRHIComboColumns   = 21.0f; ///< 가장 긴 백엔드 이름("Vulkan · D3D12" 류)이 들어가는 칸 수

    public:
        // 감시 값(`SW_AUTOMATION_WATCH`)은 이름 공간 범위에서 이 함수의 주소를 잡는다.
        /** @brief 패키징 감시 값의 활동 수 — 이번 실행에서 받은 자식 출력 줄 수입니다(프로세스 층 정지 시한이 로그 길이를 보는 것과 같다). */
        [[nodiscard]] static uint64 getPackagingActivity( const GameObjectManager* /*pManager*/ )
        {
            const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
            const PackagingPanel* const                 pPanel  = pPanels != nullptr ? pPanels->findPanel<PackagingPanel>() : nullptr;
            return pPanel != nullptr ? pPanel->getLiveLineCount() : 0u;
        }

        /** @brief 패널 id 입니다. */
        static constexpr const utf8* kPanelID = "packaging";

        /** @brief 패키징 창을 만듭니다(닫힌 채 시작한다). */
        PackagingPanel();

        /** @brief 창 제목입니다. */
        const utf8* getPanelTitle() const override { return "Packaging"; }
        /** @brief 도는 패키징을 끝냅니다(모듈이 언로드되기 전). */
        void shutdown() override;

        /** @brief 지금 패키징 상태입니다(감시 값 `Editor.PackagingState`). */
        RunState getState() const { return _model.getState(); }
        /** @brief 이번 실행에서 끝나기 전에 받은 출력 줄 수입니다(감시 값 `Editor.PackagingLiveLineCount`). */
        uint32 getLiveLineCount() const { return _model.getLiveLineCount(); }

    protected:
        /** @brief 설정 · 진행 · 로그를 그립니다. */
        void drawContent() override;

    private:
        /** @brief 타깃 · 게임 · RHI 콤보, 출력 폴더, 건너뛰기 체크칸입니다. 패키징이 도는 동안은 막습니다. */
        void drawOptionRows( bool bBusy );
        /** @brief 패키징 시작과 출력 폴더 열기 단추입니다. */
        void drawActionRow( bool bBusy );
        /** @brief 진행 막대와 실패 · 성공 안내입니다. */
        void drawProgressBar();
        /** @brief 최근 로그 줄을 그립니다(오류처럼 보이는 줄은 빨강). */
        void drawLogList();
        /** @brief 지금 상태의 다음 행동 한 줄입니다 — 첫 패키징, 게임 설정이 없을 때, 실패 뒤. 도는 중 · 성공 뒤는 그리지 않는다(진행 막대 · 폴더 단추가 있다). */
        void drawNextAction();

    private:
        PackagingViewModel _model; ///< 소멸자가 도는 패키징을 끝내고 기다린다
    };

    SW_EDITOR_PANEL( PackagingPanel, PackagingPanel::kPanelID, EditorPanelCategory::Tool, Packaging );
    // 패키징은 창을 닫아도 자식 프로세스가 돈다 — 닫힌 창도 읽는다(`readGetter` 의 bOpenOnly = false).
    SW_AUTOMATION_WALL_WATCH( editorPackagingState, "Editor.PackagingState", "RunState name of the Packaging window",
                              (&EditorPanelWatch::readGetter<PackagingPanel, &PackagingPanel::getState, false>), &PackagingPanel::getPackagingActivity, Simulation );
    SW_AUTOMATION_WALL_WATCH( editorPackagingLiveLineCount, "Editor.PackagingLiveLineCount", "Packaging window: output lines received this run before the packaging finished",
                              (&EditorPanelWatch::readGetter<PackagingPanel, &PackagingPanel::getLiveLineCount, false>), &PackagingPanel::getPackagingActivity, Simulation );

    PackagingPanel::PackagingPanel()
        : EditorPanel( EditorPanelOpenState::Closed, kInitialSize ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _model{}
    {
    }

    void PackagingPanel::shutdown()
    {
        _model.cancelAndWait();
    }

    void PackagingPanel::drawContent()
    {
        _model.update();
        const bool bBusy = _model.isBusy();

        drawOptionRows( bBusy );
        drawActionRow( bBusy );
        drawProgressBar();
        drawLogList();
    }

    void PackagingPanel::drawOptionRows( bool bBusy )
    {

        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bBusy );
            EditorWidth::columns( kShortComboColumns ).applyToNextItem();
            (void)EditorWidgets::comboIndex( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Platform" ), "Platform" ), PackagingViewModel::getPlatformName( _model.getPlatformIndex() ),
                                             PackagingViewModel::getPlatformCount(), []( uint32 index )
            { return PackagingViewModel::getPlatformName( index ); }, _model.editPlatformIndex() );
            EditorAutomationTags::record( "packaging.platform" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorPackaging", "Platform" ) );
            ImGui::SameLine();
            const bool bDesktop = _model.isDesktopPlatform();
            {
                const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( bDesktop == false ); // 웹 · Android 는 클라이언트뿐이다
                EditorWidth::columns( kShortComboColumns ).applyToNextItem();
                (void)EditorWidgets::comboIndex( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Target" ), "Target" ), bDesktop ? PackagingViewModel::getTargetName( _model.getTargetIndex() ) : PackagingViewModel::getTargetName( 0 ), PackagingViewModel::getTargetCount(),
                                                 []( uint32 index )
                { return PackagingViewModel::getTargetName( index ); }, _model.editTargetIndex() );
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorPackaging", "Target" ) );
            ImGui::SameLine();
            {
                const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( bDesktop == false ); // 다른 플랫폼의 백엔드는 그 프리셋이 정한다
                EditorWidth::columns( kRHIComboColumns ).applyToNextItem();
                (void)EditorWidgets::comboIndex( "RHI", PackagingViewModel::getBackendName( bDesktop ? _model.getRHIIndex() : 0u ), PackagingViewModel::getBackendCount(),
                                                 []( uint32 index )
                { return PackagingViewModel::getBackendName( index ); }, _model.editRHIIndex() );
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorPackaging", "RHIBackend" ) );

            EditorChrome::setNextItemWidthColumns( kOutputFolderColumns );
            (void)EditorWidgets::drawTextField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "OutputFolder" ), "Output Folder" ), _model.editOutputFolder() ); // 바뀐 값은 다음 Package 가 쓴다
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorPackaging", "OutputFolder" ) );

            (void)EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "SkipBuild" ) }, _model.editSkipBuild() ); // 바뀐 값은 다음 Package 가 쓴다
            EditorAutomationTags::record( "packaging.skipBuild" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorPackaging", "SkipBuild" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "SkipCook" ) ) );
            (void)EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "SkipCook" ) }, _model.editSkipCook() );
            EditorAutomationTags::record( "packaging.skipCook" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorPackaging", "SkipCook" ) );
        }
    }

    void PackagingPanel::drawActionRow( bool bBusy )
    {
        bool bPackage = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bBusy );
            bPackage                               = EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "BuildAll" ), SW_LOCKEY( "EdButton", "Package" ), "Package" ) } );
        }
        EditorAutomationTags::record( "packaging.package" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorPackaging", "Package" ) );
        if ( bPackage )
            (void)_model.startPackaging(); // 이미 돌면 단추가 꺼져 있다
        ImGui::SameLine();
        const PackagingViewModel::Progress& progress   = _model.getProgress();
        const bool                          bHasFolder = progress._state == RunState::Succeeded && progress._outputFolder.empty() == false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bHasFolder == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "FolderOpen" ), SW_LOCKEY( "EdButton", "OpenFolder" ), "Open Folder" ) } ) )
                (void)_model.openOutputFolder(); // 탐색기를 못 띄우면 경고가 남는다
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorPackaging", "OpenFolder" ) );
    }

    void PackagingPanel::drawProgressBar()
    {
        // 진행 — 단계 줄(`[package] step k/n`)이 도는 동안 오면 진행도가 따라가고, 그 전에는 움직이는 막대다.
        const PackagingViewModel::Progress&     progress = _model.getProgress();
        fixed_string<constant::buffer::kMax256> overlay;
        float32                                 fraction = progress.computeFraction();
        switch ( progress._state )
        {
            case RunState::Idle:
            {
                formatstring( overlay, "Idle" );
                break;
            }
            case RunState::Running:
            {
                fraction = static_cast<float32>( -ImGui::GetTime() );
                formatstring( overlay, "Packaging..." );
                break;
            }
            case RunState::Succeeded:
            {
                formatstring( overlay, "Done - %#", StringUtil::formatByteSize( progress._byteCount ) );
                break;
            }
            case RunState::Failed:
            {
                formatstring( overlay, "Failed at %#", progress._stepName.c_str() );
                break;
            }
            case RunState::Count:
            {
                break;
            }
        }
        EditorWidgets::progressBar( fraction, EditorSize{ EditorWidth::fill(), EditorHeight::inherit() }, overlay.c_str() );
        if ( progress._state == RunState::Failed && progress._failure.empty() == false )
            EditorThemeUtil::textError( progress._failure.c_str() );
        else if ( progress._state == RunState::Succeeded )
            ImGui::TextDisabled( "%s", progress._outputFolder.c_str() );
    }

    void PackagingPanel::drawNextAction()
    {
        // 첫 패키징 · 실패 뒤의 다음 행동 — 진행 줄이 없는 빈 로그 상자만 두지 않는다.
        const PackagingViewModel::Progress& progress = _model.getProgress();
        if ( progress._state == RunState::Failed )
        {
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorPackaging", "NextActionFailed" ) );
            return;
        }
        if ( progress._state != RunState::Idle || _model.getLines().empty() == false )
            return;
        EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorPackaging", "FirstPackage" ) );
    }

    void PackagingPanel::drawLogList()
    {
        ImGui::Separator();
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##packaging_log", EditorSize::inherit(), ImGuiChildFlags_Borders ) )
        {
            const vector<string>& listLine = _model.getLines();
            drawNextAction();
            const size_t firstLine = listLine.size() > PackagingViewModel::kVisibleLineCount ? listLine.size() - PackagingViewModel::kVisibleLineCount : 0;
            // 최대 400 줄을 프레임마다 모두 그리고 줄마다 오류 판정(줄 해석 + 문자열 탐색 셋)을 하던 것을 보이는 줄만 한다.
            EditorVirtualList virtualList( static_cast<int32>( listLine.size() - firstLine ) );
            while ( virtualList.step() )
            {
                for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                {
                    const string& line = listLine[firstLine + static_cast<size_t>( rowIndex )];
                    if ( PackagingViewModel::isErrorLine( line ) )
                        EditorThemeUtil::textError( line.c_str() );
                    else
                        ImGui::TextUnformatted( line.c_str() );
                }
            }
        }
    }
} // namespace sw::editor
