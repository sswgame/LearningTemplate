#include "pch.h"

#include "Dev/Tools/Cook/IShaderCookProvider.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        struct IShaderCookProviderInternal
        {
            /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getTarget, IShaderCookProvider, "ShaderCookProvider" )
        };
    } // namespace

    IShaderCookProvider* IShaderCookProvider::find()
    {
        return IShaderCookProviderInternal::getTarget().get();
    }

    Subscription IShaderCookProvider::subscribe( IShaderCookProvider* pService )
    {
        return RegistrationUtil::bindOrLogError( IShaderCookProviderInternal::getTarget(), pService, "Shader cook provider" );
    }
} // namespace sw
