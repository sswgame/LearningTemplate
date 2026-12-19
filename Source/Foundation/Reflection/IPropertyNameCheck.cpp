#include "pch.h"

#include "Foundation/Reflection/IPropertyNameCheck.h"

#include "Core/Registry/RegistrationSlot.h"

namespace sw
{
    namespace
    {
        /** @brief 이름 칸 검사 창구의 자리입니다(이미지에 하나, EngineDev 의 정적 등록자가 건다). */
        SW_DEFINE_REGISTRATION_SLOT( getNameCheckSlot, const IPropertyNameCheck, "PropertyNameCheck" )
    } // namespace

    const IPropertyNameCheck* IPropertyNameCheck::find()
    {
        return getNameCheckSlot().getDevRequired();
    }

    Subscription IPropertyNameCheck::subscribe( const IPropertyNameCheck* pCheck )
    {
        return getNameCheckSlot().bind( pCheck, "Property name check" );
    }
} // namespace sw
