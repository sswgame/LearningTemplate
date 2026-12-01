#include "pch.h"

#include "Editor/Automation/EditorStabilityWait.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "DevTools/Client/Automation/Scenario/AutomationEnvironmentSteps.h"

#include "Editor/Common/GUI/Panel/EditorDockLayout.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Automation/Scenario/AutomationStepRegistry.h"
#include "Engine/Renderer/Capture/CaptureReadiness.h"
#include "Engine/Scene/SceneSubsystem.h"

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
        // 번호가 없거나(상태 저장소가 아직 없었다) 지금 번호보다 크면 상태 저장소가 새로 섰다 — 거기서 다시 기다린다.
        if ( _waitSerial == 0 || _waitSerial > EditorAutomationInput::getStabilityWaitSerial() )
        {
            _waitSerial = EditorAutomationInput::beginStabilityWait();
            _stability  = ScreenStabilityState{};
        }
        const EditorDockLayout* pDockLayout   = editor::findSubsystem<EditorDockLayout>();
        const bool              bScreenStable = AutomationEnvironmentSteps::isWindowResizeApplied() && pDockLayout != nullptr && pDockLayout->isApplyPending() == false &&
                                   EditorAutomationInput::hasPendingEvents() == false && EditorAutomationInput::isLayoutStableAfter( _waitSerial );
        const bool                              bSceneStable  = editor::getSubsystem<SceneSubsystem>().isTransitioning() == false;
        const bool                              bAssetsStable = CaptureReadiness::countPendingJobs( pActiveManager ) == 0;
        const AutomationWaitingCondition        pendingJob    = AutomationBlocker::findFinishBlocker(); // 뒤에 끝날 일(저장 · 스크린샷 · 캡처 쓰기) — 모듈이 제 일을 등록한다
        const AutomationReadiness               readiness     = _stability.advance( bScreenStable, bSceneStable && bAssetsStable && pendingJob.isWaiting() == false );
        fixed_string<constant::buffer::kMax256> screenState;
        if ( bScreenStable )
            screenState = "settled";
        else
            formatstring( screenState.data(), screenState.capacity(), "moving: %#", EditorAutomationInput::describeLastLayoutChange() );
        StringBuilder<constant::buffer::kMax256> waitingForBuilder;
        waitingForBuilder.appendFormat( "the editor to settle (screen %#, scene %#, assets %#, work %#; progress %#, idle moving %# frame(s))", screenState,
                                        bSceneStable ? "settled" : "transitioning", bAssetsStable ? "settled" : "pending", pendingJob.isWaiting() ? pendingJob._pName : "none",
                                        readiness.getProgress(), _stability.getIdleMovingFrames() );
        _waitingFor = string( waitingForBuilder.view() );
        return readiness;
    }

    string EditorStabilityWait::describeOscillation() const
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "the editor screen kept moving for %# frame(s) with no pending work (%#) - a layout that never settles", _stability.getIdleMovingFrames(),
                                    EditorAutomationInput::describeLastLayoutChange().c_str() );
        return string( resultBuilder.view() );
    }
} // namespace sw::editor
