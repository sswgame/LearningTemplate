/**
 * @file LocalStoreChannelFinishBlock.cpp
 * @brief `LocalStoreChannel` 의 자동화 끝내기 차단(`LocalStoreRequests`)입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"

#include "Game/Framework/Runtime/Base/Save/Local/LocalStoreChannel.h"

namespace sw
{
    namespace
    {
        /** @brief 저장 · 썸네일 쓰기가 끝나기 전에 시나리오가 그 결과를 보거나 끝나지 않게 한다(에디터 자리 잡기 · `<Pass/>`). */
        AutomationReadiness getLocalStoreRequestsReadiness()
        {
            return LocalStoreChannel::isAnyChannelBusy() ? AutomationReadiness::waiting( 0, "a local store write is in flight" ) : AutomationReadiness::ready();
        }
    } // namespace

    SW_STATIC_REGISTRATION( AutomationBlocker, localStoreRequests, "LocalStoreRequests", &getLocalStoreRequestsReadiness, AutomationBlockScope::Finish );
} // namespace sw
