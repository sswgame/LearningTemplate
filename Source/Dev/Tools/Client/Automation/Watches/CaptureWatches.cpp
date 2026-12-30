/**
 * @file CaptureWatches.cpp
 * @brief 캡처 준비 판정(`CaptureReadiness`)의 자동화 감시 값 `Assets.Pending` 과, 받았지만 아직 쓰지 않은 스크린샷의 끝 차단 조건 `ScreenshotRequests` 입니다.
 * @details 둘 다 렌더러가 비우는 일이라 클라이언트 개발 도구가 등록한다 — 전용 서버는 이 폴더를 짓지 않고 찍을 그림도 없다. 렌더 정착 감시 값(`Render.*`)은 `RenderStabilityWatches.cpp` 에 있다.
 *          에셋 일은 바깥 일(워커 로드 · GPU)이라 벽시계 감시 값이다.
 */
#include "pch.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Rendering/Renderer/RenderThread.h"

namespace sw
{
    namespace
    {
        /** @brief 이 파일이 읽는 비공개 멤버입니다(`PrivateField`). */
        template <typename TName>
        constexpr UnboundPrivateField kCaptureWatchField{};
        template <>
        constexpr PrivateField<&RenderThread::_screenshotWriter> kCaptureWatchField<struct CaptureScreenshotWriter>{};

        /** @brief 감시 값 `Assets.Pending` 입니다. 씬이 기다리는 에셋 일의 수입니다(`AutomationBlocker::countPendingCaptureJobs`). 0 이면 화면이 다 읽힌 상태입니다. 활동 수도 이 값이다(일 하나가 끝날 때마다 바뀐다). */
        [[nodiscard]] bool tryGetAssetsPending( const GameObjectManager* pManager, float64& outValue )
        {
            outValue = static_cast<float64>( AutomationBlocker::countPendingCaptureJobs( pManager ) );
            return true;
        }

        /** @brief 감시 값 `Render.ScenarioPresentCapture` 입니다. 시나리오가 Present 캡처를 켜 두었으면 1 입니다(루트 `presentCapture`). 렌더 스레드가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetScenarioPresentCapture( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const RenderThread* const pRenderThread = engine::EngineScopeUtil::findSubsystem<RenderThread>();
            if ( pRenderThread == nullptr || pRenderThread->isAttached() == false )
                return false;
            outValue = kCaptureWatchField<CaptureScreenshotWriter>.read( *pRenderThread ).isScenarioCaptureEnabled() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 받았지만 아직 쓰지 않은 스크린샷(에디터 툴바 · 개발 명령 `screenshot` · 패킷 사진)이 있으면 진행 중입니다 — 시나리오가 그 파일 · 로그를 보기 전에 끝나게 한다. */
        AutomationReadiness getScreenshotRequestsReadiness()
        {
            const ScreenshotRequestQueueSubsystem* pMailbox = engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>();
            return pMailbox != nullptr && pMailbox->hasUnfinishedRequest() ? AutomationReadiness::waiting( 0, "a screenshot request is not written yet" ) : AutomationReadiness::ready();
        }
    } // namespace

    SW_AUTOMATION_WALL_WATCH( assetsPending, "Assets.Pending",
                              "Meshes still loading, waiting for animation or dithering in, plus textures still loading or uploading and batches waiting for their material PSO (0 = settled)",
                              &tryGetAssetsPending, &AutomationWatchUtil::readValueAsActivity<&tryGetAssetsPending>, Render, AutomationWatchTrait::RenderStable );
    SW_AUTOMATION_WATCH( renderScenarioPresentCapture, "Render.ScenarioPresentCapture",
                         "1 while the scenario keeps the Present capture on (root presentCapture, default true); 0 means only frames that take a picture capture",
                         &tryGetScenarioPresentCapture, DrawnFrame );
    SW_STATIC_REGISTRATION( AutomationBlocker, screenshotRequests, "ScreenshotRequests", &getScreenshotRequestsReadiness, AutomationBlockScope::Finish );
} // namespace sw
