#include "pch.h"

#include "Engine/Platform/Window/WindowPlatform.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        struct WindowPlatformInternal
        {
            /** @brief 이 빌드의 창 플랫폼 공장입니다(이미지에 하나 — 플랫폼 소스의 정적 등록자가 건다). 정적 등록 공통 틀이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getTarget, const WindowPlatform::Factory, "WindowPlatform" )
        };
    } // namespace

    const WindowPlatform::Factory* WindowPlatform::find()
    {
        return WindowPlatformInternal::getTarget().get();
    }

    Subscription WindowPlatform::subscribe( const Factory* pFactory )
    {
        return RegistrationUtil::bindOrLogError( WindowPlatformInternal::getTarget(), pFactory, "Window platform" );
    }
} // namespace sw
