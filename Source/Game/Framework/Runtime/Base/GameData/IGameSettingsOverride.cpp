#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/IGameSettingsOverride.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        struct IGameSettingsOverrideInternal
        {
            /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getTarget, IGameSettingsOverride, "GameSettingsOverride" )
        };
    } // namespace

    IGameSettingsOverride* IGameSettingsOverride::find()
    {
        // 선택 창구라 getDevRequired 가 아니다. GameFrameworkDev 는 매니페스트 공유 모듈이라 개발 구성에서도 빠진다(짓지 않았으면 loadSharedModule 이 건너뛰고, 테스트 자식은 keepOnly 가 뺀다).
        return IGameSettingsOverrideInternal::getTarget().get();
    }

    Subscription IGameSettingsOverride::subscribe( IGameSettingsOverride* pSettingsOverride )
    {
        return RegistrationUtil::bindOrLogError( IGameSettingsOverrideInternal::getTarget(), pSettingsOverride, "Game settings override" );
    }
} // namespace sw
