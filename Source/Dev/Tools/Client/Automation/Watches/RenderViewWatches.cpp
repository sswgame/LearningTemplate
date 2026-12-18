/**
 * @file RenderViewWatches.cpp
 * @brief 추가 뷰 수집의 자동화 감시 값 `RenderView.HiddenCount` · `RenderView.OverflowCount` 입니다.
 * @details 시나리오만 읽는 감시 값이라 수집 TU 가 아니라 이 파일에 둔다 — 값은 패킷 빌더의 뷰 설정이 든다(`RenderPacketBuilder::getLastHiddenViewCount`).
 *          장치 · 화면 출력 · 텍스처 변형 감시 값(`RHI.*` · `Display.*`)은 읽는 서비스가 달라 `RHIWatches.cpp` 에 있다.
 */
#include "pch.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Renderer/Frame/Packet/RenderPacketBuilder.h"

namespace sw
{
    namespace
    {
        /** @brief 마지막 수집에서 보임 판정으로 쉰 추가 뷰 수입니다. 씬과 무관하다(주 렌더러의 패킷 빌더가 든다). 렌더러가 없는 실행에는 값이 없다. */
        [[nodiscard]] bool tryGetHiddenViewCount( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pFrameRenderer = engine::findSubsystem<FrameRendererSubsystem>();
            if ( pFrameRenderer == nullptr )
                return false;
            outValue = static_cast<float64>( pFrameRenderer->getPacketBuilder().getViewSetup().getLastHiddenViewCount() );
            return true;
        }

        /** @brief 마지막 수집에서 자리(`RenderSettings::_maxExtraViewCount`)를 얻지 못해 빠진 추가 뷰 수입니다. 렌더러가 없는 실행에는 값이 없다. */
        [[nodiscard]] bool tryGetOverflowViewCount( const GameObjectManager* pManager, float64& outValue )
        {
            (void)pManager;
            const FrameRendererSubsystem* const pFrameRenderer = engine::findSubsystem<FrameRendererSubsystem>();
            if ( pFrameRenderer == nullptr )
                return false;
            outValue = static_cast<float64>( pFrameRenderer->getPacketBuilder().getViewSetup().getLastOverflowViewCount() );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( renderViewOverflowCount, "RenderView.OverflowCount", "Extra views that got no view slot last frame (more cameras than EngineConfig _render._maxExtraViewCount)",
                         &tryGetOverflowViewCount, Render );
    SW_AUTOMATION_WATCH( renderViewHiddenCount, "RenderView.HiddenCount", "Extra views the visibility test rested last frame (monitor off screen, behind a wall or too small)",
                         &tryGetHiddenViewCount, Render );
} // namespace sw
