/**
 * @file ParkLayoutSelfTests.cpp
 * @brief ThemePark 확장의 에디터 셀프 테스트입니다. 확장 서브시스템이 에디터 범위에 걸리는지, 배치 파일이 키트 로더로 읽히는지 확인합니다.
 */
#include "pch.h"

#include "Editor/Common/EditorSelfTestCase.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Editor/ParkLayoutPreviewSubsystem.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( ParkLayoutSelfTests )

    namespace
    {
        struct ParkLayoutSelfTestsInternal
        {
            /** @brief 확장 서브시스템이 에디터 범위에 걸렸는지 확인합니다. 패널 그리기는 `panels.everyPanelDraws` 가 등록된 모든 패널에 대해 본다. */
            static test::TestStep runSubsystemBound( test::TestStepContext& context )
            {
                if ( context.expect( editor::isEditorShellActive(), "no editor context" ) )
                    context.expect( findSubsystem<ParkLayoutPreviewSubsystem>() != nullptr, "the extension subsystem ParkLayoutPreviewSubsystem is not bound in the editor scope" );
                return test::TestStep::Done;
            }

            /** @brief 배치 파일을 읽어 놀이기구가 하나 이상이고 선분이 나오는지 확인합니다. 키트 로더와 트랙 빌더가 확장 안에서 동작해야 합니다. */
            static test::TestStep runLayoutPreviewLoads( test::TestStepContext& context )
            {
                ParkLayoutPreviewSubsystem preview;
                (void)preview.refresh(); // 결과는 아래 isLoaded 로 확인한다
                // 배치(data/rides.xml)가 없는 게임 팩이면(isMissing) 확인할 것이 없다 — 배치가 있는 게임 팩에서만 읽기를 확인한다. 거기서는 편집기 자체 테스트 시나리오(`<EditorSelfTest>` 단계)가 이 테스트를 돈다.
                if ( preview.isMissing() )
                    return test::TestStep::Done;
                context.expect( preview.isLoaded() && preview.getRides().empty() == false, "rides.xml did not load through the ThemePark kit" );
                vector<EditorVisualizerLine> listLine;
                preview.appendSegments( listLine );
                context.expect( listLine.size() >= preview.getRides().size() * 4u, "every ride should give at least its four footprint edges" );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_EDITOR_SELF_TEST( themepark, subsystemBound, &ParkLayoutSelfTestsInternal::runSubsystemBound )
    SW_EDITOR_SELF_TEST( themepark, layoutPreviewLoads, &ParkLayoutSelfTestsInternal::runLayoutPreviewLoads )

    SW_TEST_FILE_END()
} // namespace sw::editor
