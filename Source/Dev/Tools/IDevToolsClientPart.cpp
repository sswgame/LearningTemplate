#include "pch.h"

#include "Dev/Tools/IDevToolsClientPart.h"

#include "Core/Registry/RegistrationSlot.h"

namespace sw
{
    namespace
    {
        struct IDevToolsClientPartInternal
        {
            /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_REGISTRATION_SLOT( getSlot, IDevToolsClientPart, "DevToolsClientPart" )
        };
    } // namespace

    IDevToolsClientPart* IDevToolsClientPart::find()
    {
        return IDevToolsClientPartInternal::getSlot().get();
    }

    Subscription IDevToolsClientPart::subscribe( IDevToolsClientPart* pPart )
    {
        return IDevToolsClientPartInternal::getSlot().bind( pPart, "Dev tools client part" );
    }
} // namespace sw
