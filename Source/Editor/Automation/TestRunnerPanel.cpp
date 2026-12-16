#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/expected.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Tools/Client/Automation/Runner/TestRunOutputParser.h"

#include "Editor/Automation/EditorSelfTest.h"
#include "Editor/Automation/Model/EditorTestSelection.h"
#include "Editor/Common/Asset/EditorContentScan.h"
#include "Editor/Common/EditorSelfTestCase.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Job/EditorExternalToolJob.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Renderer/Frame/FrameRenderer.h"

#include "Framework/TestRunner.h"

#include <imgui.h>

namespace sw::editor
{
    class EditorExternalToolJob;

    /** @brief 테스트 목록 · 실행 · 결과를 한 창에 보이는 에디터 도구 창입니다. */
    class TestRunnerPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "test_runner";

        TestRunnerPanel();
        ~TestRunnerPanel() override;

        const utf8* getPanelTitle() const override { return "Test Runner"; }
        void        drawContent() override;

    private:
        /** @brief 에디터 자체 테스트 탭 — 레지스트리 목록(영역별 그룹) · 체크 · 검색 · Run Selected · Run All · 결과 색. */
        void drawSelfTestTab();
        /** @brief 시나리오 탭 — `Content/<영역>/automation/<이름>.scenario.xml` 목록, 고른 것을 새 프로세스로. */
        void drawScenarioTab();
        /** @brief 단위 테스트 탭 — 이 프로세스에 등록된 케이스 나무, 고른 케이스를 새 프로세스로. */
        void drawUnitTestTab();
        /** @brief 고른 케이스만 새 프로세스로 돌리는 단추를 그립니다. */
        void drawRunSelectedCasesButton( bool bBusy );
        /** @brief 케이스 나무(스위트별 접기 · 체크 · 마지막 결과)를 그립니다. */
        void drawUnitTestList();
        /** @brief 외부 실행이 끝났으면 결과를 가져옵니다. */
        void pollExternalRun();
        /** @brief 외부 실행 결과 줄 · 종료 코드를 그립니다(시나리오 · 단위 테스트가 같이 쓴다). */
        void drawExternalOutput();

    private:
        /** @brief 외부 실행이 무엇을 하는 중인지입니다. */
        enum class ExternalRunKind : uint8
        {
            None = 0,
            Scenario,
            UnitTestRun,
        };

        unique_ptr<EditorExternalToolJob>  _pJob;
        EditorTestSelection                _selfTests;          ///< 자체 테스트 목록 · 체크 · 검색
        EditorTestSelection                _unitTests;          ///< 단위 테스트 목록 · 체크
        EditorScenarioList                 _scenarios;          ///< 시나리오 목록 · 고른 것(에셋 id `engine/automation/…`)
        vector<TestRunCaseResult>          _listUnitTestResult; ///< 마지막 단위 테스트 실행의 결과
        unordered_map<string_view, uint32> _mapUnitTestResult;  ///< 케이스 이름 → `_listUnitTestResult` 번호(글은 그 목록을 가리킨다, 결과를 받을 때 채운다)
        unordered_map<string_view, uint32> _mapSelfTestResult;  ///< 이번 프레임 자체 테스트 결과의 이름 → 번호(그릴 때마다 다시 채운다, 용량은 남아 할당하지 않는다)
        vector<string>                     _listExternalLine;   ///< 마지막 외부 실행의 출력
        string                             _externalTitle;      ///< 마지막 외부 실행이 무엇이었는지
        utf8                               _arrFilter[constant::buffer::kMax128];
        optional<int32>                    _externalExitCode;   ///< 외부 실행의 종료 코드 — 기다리지 못했으면 없다
        uint32                             _externalErrorCount; ///< 출력의 `[Error]` 줄 수
        ExternalRunKind                    _externalRunKind;
        uint8                              _bScenarioListDirty : 1;
        uint8                              _bUnitTestListDirty : 1;
        uint8                              _bSelfTestListDirty : 1; ///< 자체 테스트 목록을 실행기 등록표에서 다시 읽는다(창을 처음 그릴 때)
        uint8                              _bExternalLaunched  : 1;
        [[maybe_unused]] uint8             _reserved           : 4;
    };

    namespace
    {
        struct TestRunnerPanelInternal
        {
            /** @brief 외부 실행 출력 가운데 보이는 끝 줄 수입니다. */
            static constexpr uint32 kVisibleTailLineCount = 40;

            static const ImVec4 kPassColor;
            static const ImVec4 kFailColor;

            /** @brief 이 실행 파일이 있는 폴더(Bin)입니다. 테스트 실행 파일 · 시나리오 실행의 작업 폴더입니다. */
            static string getBinFolder() { return string( PathText::getFolderPart( FileUtil::getExecutablePath().str() ) ); }

            /** @brief 지금 백엔드의 App 명령줄 플래그(`-dx12` …)입니다. 모르면 빈 글이라 App 이 설정의 기본 백엔드로 뜬다. */
            static string makeBackendArgument()
            {
                const FrameRenderer& renderer = editor::getSubsystem<FrameRenderer>();
                if ( renderer.getDevice() == nullptr )
                    return string{}; // 장치가 아직 없으면 플래그를 모른다
                const utf8* pFlag = RHIBackendInfoTable::findCommandLineName( renderer.getDevice()->getBackendType() );
                if ( pFlag == nullptr )
                    return string{};
                StringBuilder<constant::buffer::kMax32> flagBuilder;
                flagBuilder.appendFormat( " -%#", pFlag );
                return string( flagBuilder.view() );
            }
        };

        const ImVec4 TestRunnerPanelInternal::kPassColor{ 0.35f, 0.85f, 0.45f, 1.0f };
        const ImVec4 TestRunnerPanelInternal::kFailColor{ 1.0f, 0.4f, 0.35f, 1.0f };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( TestRunnerPanel, TestRunnerPanel::kPanelID, EditorPanelCategory::Tool, 2030 );

    TestRunnerPanel::TestRunnerPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _pJob{ make_unique<EditorExternalToolJob>() }
        , _selfTests{}
        , _unitTests{}
        , _scenarios{}
        , _listUnitTestResult{}
        , _mapUnitTestResult{}
        , _mapSelfTestResult{}
        , _listExternalLine{}
        , _externalTitle{}
        , _arrFilter{}
        , _externalExitCode{}
        , _externalErrorCount{ 0 }
        , _externalRunKind{ ExternalRunKind::None }
        , _bScenarioListDirty{ SW_TRUE }
        , _bUnitTestListDirty{ SW_TRUE }
        , _bSelfTestListDirty{ SW_TRUE }
        , _bExternalLaunched{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    TestRunnerPanel::~TestRunnerPanel() = default;

    void TestRunnerPanel::drawContent()
    {
        pollExternalRun();
        // 자체 테스트가 도는 동안은 이 창이 입력을 받지 않는다 — 테스트가 패널을 열고 닫고 누르므로 여기서 누르면 테스트 결과를 해친다.
        const bool bSelfTestRunning = EditorSelfTestRunner::isRunning();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bSelfTestRunning );
            if ( const EditorTabScope tabBar = EditorWidgets::beginTabBar( "TestRunnerTabs" ) )
            {
                if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "EditorSelfTests" ) ) )
                    drawSelfTestTab();
                if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Scenarios" ) ) )
                    drawScenarioTab();
                if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "UnitTests" ) ) )
                    drawUnitTestTab();
            }
        }
    }

    void TestRunnerPanel::drawSelfTestTab()
    {
        if ( _bSelfTestListDirty == SW_TRUE )
        {
            _bSelfTestListDirty = SW_FALSE;
            _selfTests.setCases( test::TestRunner::collectMatchingCaseNames( EditorSelfTestCase::kDefaultFilter, EditorSelfTestCase::kSourceFolder ) );
        }

        constexpr float32 kFilterColumns = 31.0f; ///< 글자 칸 수
        EditorChrome::setNextItemWidthColumns( kFilterColumns );
        (void)EditorWidgets::drawHintField( "##SelfTestFilter", _arrFilter, sizeof( _arrFilter ), "Filter tests...", "testRunner.filter" );
        _selfTests.setFilter( _arrFilter );

        ImGui::SameLine();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _selfTests.getSelectedPattern().empty() );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RunSelected" ) } ) )
                (void)EditorSelfTestRunner::requestRun( _selfTests.getSelectedPattern() ); // 버튼은 실행 중에 회색이다 — 거절될 일이 없다
            EditorAutomationMarks::record( "testRunner.runSelected" );
        }
        ImGui::SameLine();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _selfTests.getVisiblePattern().empty() );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RunAll" ) } ) )
                (void)EditorSelfTestRunner::requestRun( _selfTests.getVisiblePattern() ); // 위와 같다
        }
        ImGui::SameLine();
        if ( EditorSelfTestRunner::isRunning() )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "Running" ) );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "Tests", TextArgumentList().addInteger( "registryCount", static_cast<int64>( _selfTests.getCases().size() ) ) ).c_str() );

        // 줄마다 결과 목록을 처음부터 훑으면 줄 수 × 결과 수다. 결과는 도는 동안 늘어 프레임마다 이름표를 다시 채운다.
        const vector_reference<const EditorSelfTestResult> listResult = EditorSelfTestRunner::getResults();
        _mapSelfTestResult.clear();
        for ( uint32 resultIndex = 0; resultIndex < static_cast<uint32>( listResult.size() ); ++resultIndex )
        {
            _mapSelfTestResult[string_view( listResult[resultIndex]._id )] = resultIndex; // 같은 이름이 둘이면 뒤(마지막 실행)가 이긴다
        }
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##SelfTestList", EditorSize::inherit(), ImGuiChildFlags_Borders ) )
        {
            for ( const EditorTestGroup& group : _selfTests.getGroups() )
            {
                const EditorTreeNodeScope groupNode = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Node, group._name.c_str(), EditorTreeNodeFlags::DefaultOpen } );
                if ( groupNode.isOpen() == false )
                    continue;
                for ( const uint32 index : group._listCaseIndex )
                {
                    const string& id = _selfTests.getCases()[index];
                    // 묶음 아래 줄은 뒷이름만 — 묶음 이름을 되풀이하면("theme" 아래 "theme.palette") 줄이 길고 훑기 어렵다(uiaudit 30). 전체 이름은 툴팁과 ID 에 남는다.
                    StringBuilder<constant::buffer::kMax256> label; // `###` 뒤 ID 가 잘리면 줄끼리 ID 가 겹친다
                    label.appendFormat( "%###%#", EditorTestSelection::findLeafName( id ), id );
                    bool bSelected = _selfTests.isSelected( id );
                    if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, label.c_str(), &bSelected } ) )
                        _selfTests.setSelected( id, bSelected );
                    EditorWidgets::drawTooltip( id.c_str() );
                    EditorAutomationMarks::recordFormat( "testRunner.select.%#", id );
                    const auto itResult = _mapSelfTestResult.find( string_view( id ) );
                    if ( itResult != _mapSelfTestResult.end() )
                    {
                        const EditorSelfTestResult& result = listResult[itResult->second];
                        ImGui::SameLine();
                        ImGui::TextColored( result._bPassed ? TestRunnerPanelInternal::kPassColor : TestRunnerPanelInternal::kFailColor, "%s", SW_LOCKEYFORMAT( "EdFormat", "Frames2", TextArgumentList().addText( "result", result._bPassed ? "pass" : "fail" ).addInteger( "frameCount", static_cast<int64>( result._frameCount ) ).addText( "hasReason", result._reason.empty() ? "no" : "yes" ).addText( "reason", result._reason ) ).c_str() );
                    }
                }
            }
        }
    }

    void TestRunnerPanel::drawScenarioTab()
    {
        if ( _bScenarioListDirty == SW_TRUE )
        {
            _bScenarioListDirty       = SW_FALSE;
            const AbsolutePath   root = editor::getSubsystem<AssetPaths>().getRootFolderPath();
            vector<AbsolutePath> listFilePath;
            // 옛 작업 도메인 자리의 찌꺼기는 고를 시나리오가 아니다(EditorContentScan 이 뺀다)
            if ( EditorContentScan::collectFiles( root, ".xml", listFilePath, ScanDepth::Recursive ) == false )
                listFilePath.clear(); // 도중에 멈춘 목록을 전부로 보이지 않는다
            _scenarios.setFromFiles( listFilePath, root );
        }

        const bool bBusy           = _pJob->isPending();
        const bool bScenarioChosen = _scenarios.getChosen().empty() == false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bBusy || bScenarioChosen == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RunScenario" ) } ) && bScenarioChosen )
            {
                const string& scenarioPath = _scenarios.getChosen();
                // 에디터 상태 폴더는 주지 않는다 — 시나리오 실행은 자식 프로세스가 제 실행 뿌리 아래 폴더를 쓴다(`EditorPaths::getEditorStateFolder`).
                const string         backendArgument = TestRunnerPanelInternal::makeBackendArgument(); // " -dx12" 꼴 — 앞 공백 · 줄표를 뗀다
                const ProcessCommand command         = ProcessCommand::forEngineChild(
                    editor::getSubsystem<CommandLine>(), FileUtil::getExecutablePath(), TestRunOutputParser::makeScenarioArguments( scenarioPath, backendArgument.empty() ? string_view{} : string_view( backendArgument ).substr( 2 ) ) );
                if ( _pJob->request( command, TestRunnerPanelInternal::getBinFolder() ) )
                {
                    _externalRunKind = ExternalRunKind::Scenario;
                    _externalTitle   = scenarioPath;
                }
            }
        }
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Refresh" ) } ) )
            _bScenarioListDirty = SW_TRUE;
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", bBusy ? "Running in a new process..." : "Runs App with -scenario in a new process (-unattended)" );

        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##ScenarioList", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( ImGui::GetContentRegionAvail().y * 0.5f ) }, ImGuiChildFlags_Borders ) )
        {
            for ( const string& path : _scenarios.getPaths() )
            {
                if ( EditorWidgets::drawSelectable( { path.c_str(), _scenarios.getChosen() == path } ) )
                    _scenarios.choose( path );
            }
        }
        if ( _externalRunKind == ExternalRunKind::Scenario )
            drawExternalOutput();
    }

    void TestRunnerPanel::drawRunSelectedCasesButton( bool bBusy )
    {
        const string& filter = _unitTests.getSelectedPattern();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bBusy || filter.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "RunSelectedCases" ) } ) )
            {
                // 작업 폴더는 Bin 이다 — 테스트는 거기서 위로 올라가며 Content/ 를 찾는다(CLAUDE.md 의 테스트 실행 규칙).
                // 자동화 실행이 부른 테스트 자식도 자동화 실행이다(ProcessCommand::forEngineChild)
                const ProcessCommand command = ProcessCommand::forEngineChild( editor::getSubsystem<CommandLine>(), FileUtil::getExecutablePath(), TestRunOutputParser::makeUnitTestArguments( filter ) );
                if ( _pJob->request( command, TestRunnerPanelInternal::getBinFolder() ) )
                {
                    _externalRunKind = ExternalRunKind::UnitTestRun;
                    StringBuilder<constant::buffer::kMax256> titleBuilder;
                    titleBuilder.appendFormat( "App -test -test-filter=%#", filter );
                    _externalTitle = string( titleBuilder.view() );
                }
            }
        }
    }

    void TestRunnerPanel::drawUnitTestList()
    {
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##UnitTestList", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( ImGui::GetContentRegionAvail().y * 0.5f ) }, ImGuiChildFlags_Borders ) )
        {
            for ( const EditorTestGroup& group : _unitTests.getGroups() )
            {
                const EditorTreeNodeScope groupNode = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Node, group._name.c_str() } );
                if ( groupNode.isOpen() == false )
                    continue;
                for ( const uint32 index : group._listCaseIndex )
                {
                    const string& name      = _unitTests.getCases()[index];
                    bool          bSelected = _unitTests.isSelected( name );
                    if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, name.c_str(), &bSelected } ) )
                        _unitTests.setSelected( name, bSelected );
                    const auto itResult = _mapUnitTestResult.find( string_view( name ) );
                    if ( itResult != _mapUnitTestResult.end() )
                    {
                        const TestRunCaseResult& result = _listUnitTestResult[itResult->second];
                        ImGui::SameLine();
                        ImGui::TextColored( result.isPassed() ? TestRunnerPanelInternal::kPassColor : TestRunnerPanelInternal::kFailColor, "%s %.1f ms", result.getStateText(), static_cast<float64>( result._milliseconds ) );
                    }
                }
            }
        }
    }

    void TestRunnerPanel::drawUnitTestTab()
    {
        // 케이스는 이 프로세스의 등록에서 읽는다 — 테스트는 App 안에 있다(`App -test`, 따로 있던 `TestBin/*Test.exe` 는 없앴다).
        // 에디터 · 편집기 플러그인 케이스는 자식 `App -test` 에 등록되지 않는다(`App --test-editor` 가 돌린다) — 돌리지 못할 이름은 고르지 않게 뺀다.
        if ( _bUnitTestListDirty == SW_TRUE )
        {
            _bUnitTestListDirty = SW_FALSE;
            _unitTests.setCases( test::TestRunner::collectCaseNamesOutside( { "/Editor/" } ) );
        }

        drawRunSelectedCasesButton( _pJob->isPending() );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Refresh" ) } ) )
            _bUnitTestListDirty = SW_TRUE;

        drawUnitTestList();
        if ( _externalRunKind == ExternalRunKind::UnitTestRun )
            drawExternalOutput();
    }

    void TestRunnerPanel::pollExternalRun()
    {
        EditorExternalToolResult result;
        if ( _pJob->take( result ) != EditorJobPoll::Ready )
            return;
        _listExternalLine   = std::move( result._listLine );
        _externalExitCode   = result._exitCode;
        _bExternalLaunched  = result._bLaunched ? SW_TRUE : SW_FALSE;
        _externalErrorCount = TestRunOutputParser::countUndeclaredErrorLines( _listExternalLine );
        if ( _externalRunKind != ExternalRunKind::UnitTestRun )
            return;
        TestRunOutputParser::collectResults( _listExternalLine, _listUnitTestResult );
        _mapUnitTestResult.clear();
        for ( uint32 resultIndex = 0; resultIndex < static_cast<uint32>( _listUnitTestResult.size() ); ++resultIndex )
        {
            _mapUnitTestResult[string_view( _listUnitTestResult[resultIndex]._name )] = resultIndex;
        }
    }

    void TestRunnerPanel::drawExternalOutput()
    {
        ImGui::Separator();
        if ( _pJob->isPending() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "Running", TextArgumentList().addText( "externalTitle", _externalTitle.c_str() ) ).c_str() );
            return;
        }
        if ( _externalTitle.empty() )
            return;
        if ( _bExternalLaunched == SW_FALSE )
        {
            ImGui::TextColored( TestRunnerPanelInternal::kFailColor, "%s", SW_LOCKEYFORMAT( "EdFormat", "CouldNotBeLaunched", TextArgumentList().addText( "externalTitle", _externalTitle.c_str() ) ).c_str() );
            return;
        }
        if ( _externalExitCode.has_value() == false )
        {
            // 기다리지 못한 실행은 종료 코드가 없다 — 숫자를 꾸미지 않고 까닭(도구 작업이 남긴 출력 끝 줄)을 실패 색으로 보인다
            ImGui::TextColored( TestRunnerPanelInternal::kFailColor, "%s", _listExternalLine.empty() ? "" : _listExternalLine.back().c_str() );
            return;
        }
        const bool bPassed = *_externalExitCode == 0;
        ImGui::TextColored( bPassed ? TestRunnerPanelInternal::kPassColor : TestRunnerPanelInternal::kFailColor, "%s", SW_LOCKEYFORMAT( "EdFormat", "ExitCodeErrorLines", TextArgumentList().addText( "externalTitle", _externalTitle.c_str() ).addInteger( "externalExitCode", static_cast<int64>( *_externalExitCode ) ).addInteger( "externalErrorCount", static_cast<int64>( _externalErrorCount ) ) ).c_str() );
        // 실행기의 끝 줄(판정 값 한 줄) — 종료 코드만으로는 인자 오류 · 로드 오류 · 돈 수가 보이지 않는다. 결과 색은 위 줄이 이미 쓴다.
        const string_view resultLine = TestRunOutputParser::findResultLine( _listExternalLine );
        if ( resultLine.empty() == false )
            ImGui::TextUnformatted( resultLine.data(), resultLine.data() + resultLine.size() );
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##ExternalOutput", EditorSize::inherit(), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar ) )
        {
            const size_t first = _listExternalLine.size() > TestRunnerPanelInternal::kVisibleTailLineCount
                                   ? _listExternalLine.size() - TestRunnerPanelInternal::kVisibleTailLineCount
                                   : 0;
            for ( size_t index = first; index < _listExternalLine.size(); ++index )
            {
                ImGui::TextUnformatted( _listExternalLine[index].c_str() );
            }
        }
    }
} // namespace sw::editor
