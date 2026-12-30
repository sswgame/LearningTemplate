/**
 * @file LoadingScreenCaptureBlock.cpp
 * @brief 화면 페이드의 자동화 캡처 차단(`ScreenTransitionSubsystem::Fade`)입니다.
 * @details 시나리오 캡처만 묻는 조건이라 로딩 화면 TU 가 아니라 이 파일에 둔다 — 컨트롤러의 공개 읽기(`getUISubsystem` · `findFadeScreen`)만 쓴다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"

#include "Engine/UI/UISubsystem.h"

#include "Game/Framework/Client/Flow/LoadingScreenSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 화면 페이드가 그림을 덮고 있으면 진행 중입니다(캡처 차단 조건). 로딩 화면이 닫힌 뒤 실제 시간으로 걷히므로 그동안 찍으면 어두운 화면이 찍힌다.
         * @details 페이드는 입력을 막지 않아 시나리오 시작은 미루지 않는다. 화면 UI 를 막은 동안(멈춘 에디터)은 그려지지 않으니 덮지 않는다.
         */
        AutomationReadiness getScreenFadeReadiness()
        {
            const LoadingScreenSubsystem* pController = GameInstanceSubsystem::findSubsystem<LoadingScreenSubsystem>();
            const UISubsystem*            pUISystem   = pController != nullptr ? pController->getUISubsystem() : nullptr;
            if ( pUISystem == nullptr )
                return AutomationReadiness::notApplicable();
            const bool bCovering = pUISystem->isOnScreenSuppressed() == false && pController->findFadeScreen() != nullptr;
            return bCovering ? AutomationReadiness::waiting( 0, "a screen fade covers the picture" ) : AutomationReadiness::ready();
        }
    } // namespace

    SW_STATIC_REGISTRATION( AutomationBlocker, screenFade, "ScreenFade", &getScreenFadeReadiness, AutomationBlockScope::Capture );
} // namespace sw
