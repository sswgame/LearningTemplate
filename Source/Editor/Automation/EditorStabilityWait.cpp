#include "pch.h"

#include "Editor/Automation/EditorStabilityWait.h"

#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationEnvironmentSteps.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"

#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw::editor
{
    EditorStabilityWait::EditorStabilityWait()
        : _waitSerial{ 0 }
        , _stability{}
        , _waitingFor{}
    {
    }

    AutomationReadiness EditorStabilityWait::advance( GameObjectManager* pActiveManager )
    {
        // 번호가 없거나(에디터 범위가 아직 없었다) 지금 번호보다 크면 에디터 범위가 새로 섰다 — 거기서 다시 기다린다.
        if ( _waitSerial == 0 || _waitSerial > EditorAutomationInput::getStabilityWaitSerial() )
        {
            _waitSerial = EditorAutomationInput::beginStabilityWait();
            _stability  = ScreenStabilityState{};
        }
        const EditorDockLayout*                   pDockLayout   = editor::EditorSubsystem::findSubsystem<EditorDockLayout>();
        const bool                                bScreenStable = AutomationEnvironmentSteps::isWindowResizeApplied() && pDockLayout != nullptr && pDockLayout->isApplyPending() == false &&
                                                                  EditorAutomationInput::hasPendingEvents() == false && EditorAutomationInput::isLayoutStableAfter( _waitSerial );
        const bool                                bSceneStable  = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().isTransitioning() == false;
        const bool                                bAssetsStable = CaptureReadiness::countPendingJobs( pActiveManager ) == 0;
        const AutomationBlocker::WaitingCondition pendingJob    = AutomationBlocker::findWaiting( AutomationBlockScope::Finish ); // 뒤에 끝날 일(저장 · 스크린샷 · 캡처 쓰기) — 모듈이 제 일을 등록한다
        const AutomationReadiness                 readiness     = _stability.advance( bScreenStable, bSceneStable && bAssetsStable && pendingJob.isWaiting() == false );
        fixed_string<constant::buffer::kMax256>   screenState;
        if ( bScreenStable )
            screenState = "settled";
        else
            formatstring( screenState, "moving: %#", EditorAutomationInput::describeLastLayoutChange() );
        StringBuilder<constant::buffer::kMax256> waitingForBuilder;
        waitingForBuilder.appendFormat( "the editor to settle (screen %#, scene %#, assets %#, work %#; progress %#, idle moving %# frame(s))", screenState,
                                        bSceneStable ? "settled" : "transitioning", bAssetsStable ? "settled" : "pending", pendingJob.isWaiting() ? pendingJob._pName : "none",
                                        readiness.getProgress(), _stability.getIdleMovingFrames() );
        _waitingFor = waitingForBuilder.toString();
        return readiness;
    }

    string EditorStabilityWait::describeOscillation() const
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "the editor screen kept moving for %# frame(s) with no pending work (%#) - a layout that never settles", _stability.getIdleMovingFrames(),
                                    EditorAutomationInput::describeLastLayoutChange().c_str() );
        return resultBuilder.toString();
    }
} // namespace sw::editor
