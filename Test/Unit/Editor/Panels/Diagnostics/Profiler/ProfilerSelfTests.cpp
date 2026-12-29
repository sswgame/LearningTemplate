#include "pch.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Panels/Diagnostics/Profiler/ProfilerPanel.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( ProfilerSelfTests )

    namespace
    {
        struct ProfilerSelfTestsInternal
        {
            // ------------------------------------------------------------------------------
            // profiler.gpuMemoryTab: 프로파일러의 GPU Memory 탭이 추적기 테이블(항목, 바이트, 비율, 개수, 크기 모름)을 그리는지 확인한다
            // ------------------------------------------------------------------------------
            static test::TestStep runProfilerGPUMemoryTabDrawsTheTracker( test::TestStepContext& context )
            {
                constexpr const utf8* kProfilerPanelID = ProfilerPanel::kPanelID;
                constexpr uint32      kMaxStepCount    = 30;

                if ( context.expect( editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getRHIDevice() != nullptr, "no RHI device" ) == false )
                    return test::TestStep::Done;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( kProfilerPanelID, true );
                    return test::TestStep::Continue;
                }

                // 탭은 선택한 다음 프레임에 그려진다. 테이블이 이 프레임에 그려졌으면 확인하고, 아니면 GPU Memory 탭을 다시 선택한다.
                const ImGuiTable* pTable = EditorSelfTestUtil::findActiveTable( "Type", "Unknown Size", 5 );
                if ( pTable == nullptr && stepIndex < kMaxStepCount )
                {
                    (void)EditorSelfTestUtil::queueTabFocus( SW_LOCKEY( "EdSection", "GPUMemory" ) ); // 탭 글과 같은 키(문화권이 바뀌어도 같은 탭)
                    return test::TestStep::Continue;
                }
                (void)context.expect( pTable != nullptr, "the profiler GPU Memory tab never drew its tracker table" );
                const RHIMemoryTracker& tracker = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getRHIDevice()->getMemoryTracker();
                (void)context.expect( tracker.getTrackedBytes() > 0, "the GPU memory tracker is empty in a running editor" );
                (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( kProfilerPanelID, false );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_TEST_FILE_END()

    SW_TEST_FILE_BEGIN( ProfilerSelfTests )

    SW_EDITOR_SELF_TEST( profiler, gpuMemoryTab, &ProfilerSelfTestsInternal::runProfilerGPUMemoryTabDrawsTheTracker )

    SW_TEST_FILE_END()
} // namespace sw::editor
