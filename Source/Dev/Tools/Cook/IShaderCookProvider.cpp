#include "pch.h"

#include "Dev/Tools/Cook/IShaderCookProvider.h"

#include "Core/Registry/RegistrationSlot.h"

namespace sw
{
    namespace
    {
        struct ShaderCookProviderInternal
        {
            /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_REGISTRATION_SLOT( getSlot, IShaderCookProvider, "ShaderCookProvider" )
        };
    } // namespace

    IShaderCookProvider* IShaderCookProvider::find()
    {
        return ShaderCookProviderInternal::getSlot().get();
    }

    bool IShaderCookProvider::attach( IShaderCookProvider* pService )
    {
        return ShaderCookProviderInternal::getSlot().setLogged( pService, "Shader cook provider", "ShaderCookProvider" ) == RegistrationResult::Added;
    }

    void IShaderCookProvider::detach( IShaderCookProvider* pService )
    {
        (void)ShaderCookProviderInternal::getSlot().reset( pService );
    }
} // namespace sw
