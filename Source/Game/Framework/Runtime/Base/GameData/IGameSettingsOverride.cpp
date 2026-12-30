#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/IGameSettingsOverride.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
        SW_DEFINE_SUBSCRIPTION_TARGET( getGameSettingsOverrideTarget, build::PresentInDev<IGameSettingsOverride>, "GameSettingsOverride" )
    } // namespace

    IGameSettingsOverride* IGameSettingsOverride::find()
    {
        // 선택 창구라 getDevRequired 가 아니다. GameFrameworkDev 는 개발 기능 DLL 이라 개발 구성에서도 빠질 수 있다(못 올려도 게임은 돌고, 테스트 자식은 keepOnly 가 뺀다).
        return getGameSettingsOverrideTarget().get();
    }

    Subscription IGameSettingsOverride::subscribe( IGameSettingsOverride* pSettingsOverride )
    {
        return RegistrationUtil::bindOrLogError( getGameSettingsOverrideTarget(), pSettingsOverride, "Game settings override" );
    }
} // namespace sw
