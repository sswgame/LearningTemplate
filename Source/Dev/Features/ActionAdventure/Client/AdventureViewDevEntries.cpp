#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Client/AdventureViewComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAdventureViewField{};
        template <>
        constexpr PrivateField<&AdventureViewComponent::_shownWallCount> kAdventureViewField<struct ShownWallCount>{};
        template <>
        constexpr PrivateField<&AdventureViewComponent::_shownPortalCount> kAdventureViewField<struct ShownPortalCount>{};
        template <>
        constexpr PrivateField<&AdventureViewComponent::_shownLampCount> kAdventureViewField<struct ShownLampCount>{};
    } // namespace

    /**
     * @struct AdventureViewDevEntries
     * @brief `AdventureViewComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 필드 하나를 그대로 보이는 감시 값은 그 형식의 필드에 있다.
     */
    REFLECT()
    struct AdventureViewDevEntries final : DevEntryExtension<AdventureViewDevEntries, AdventureViewComponent>
    {
        REFLECT_BODY();

        /** @brief 이번 프레임에 그린 겹세계 표시의 수입니다 — `wall:<지금 겹의 벽> portal:<틈> lamp:<등불>`. */
        FUNCTION( Watch = "Adventure.ShownLayer", Tooltip = "Layered world marks drawn this frame: walls of the current layer, light portals, shadow lamps" )
        string getShownLayerText() const
        {
            const AdventureViewComponent&            view = getTarget();
            StringBuilder<constant::buffer::kMax128> text;
            text.appendFormat( "wall:%# portal:%# lamp:%#", kAdventureViewField<ShownWallCount>.read( view ), kAdventureViewField<ShownPortalCount>.read( view ), kAdventureViewField<ShownLampCount>.read( view ) );
            return text.toString();
        }
    };
} // namespace sw

#include "AdventureViewDevEntries.cpp.gen.inl"
