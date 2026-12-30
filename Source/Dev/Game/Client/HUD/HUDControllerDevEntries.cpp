#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/UI/Widget/TextWidget.h"

#include "Game/Framework/Client/HUD/HUDControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct HUDControllerDevEntries
     * @brief `HUDControllerComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HUDControllerDevEntries final : DevEntryExtension<HUDControllerDevEntries, HUDControllerComponent>
    {
        REFLECT_BODY();

        /** @brief 이름이 @p name 인 HUD 글자 위젯에 지금 적힌 글입니다(바인딩이 넣은 값). 화면이 없거나 그런 글자 위젯이 없으면 값이 없습니다. */
        FUNCTION( Watch = "HUD.WidgetText", Tooltip = "Text of the HUD text widget named key" )
        optional<string> findWidgetText( const hashed_string& name ) const
        {
            const TextWidget* pText = getTarget().findWidget<TextWidget>( name );
            if ( pText == nullptr )
                return nullopt;
            return pText->getText();
        }
    };
} // namespace sw

#include "HUDControllerDevEntries.cpp.gen.inl"
