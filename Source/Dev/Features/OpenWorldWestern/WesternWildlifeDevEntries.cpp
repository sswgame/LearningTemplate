#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternWildlifeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kWesternWildlifeField{};
        template <>
        constexpr PrivateField<&WesternWildlifeComponent::_animal> kWesternWildlifeField<struct Animal>{};
        template <>
        constexpr PrivateField<&WesternWildlifeComponent::_habitat> kWesternWildlifeField<struct Habitat>{};
    } // namespace

    /**
     * @struct WesternWildlifeDevEntries
     * @brief `WesternWildlifeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct WesternWildlifeDevEntries final : DevEntryExtension<WesternWildlifeDevEntries, WesternWildlifeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Wildlife.Living", Tooltip = "Animals of this herd still to be hunted" )
        int32 getLivingCount() const { return ReflectedMethod<int32( const hashed_string& )>::call( getTarget(), "countLiving", kWesternWildlifeField<Animal>.read( getTarget() ).key() ); }
        FUNCTION( Watch = "Wildlife.Habitat", Tooltip = "Index of the habitat the herd is in" )
        int32 getHabitatIndex() const { return kWesternWildlifeField<Habitat>.read( getTarget() ); }
    };
} // namespace sw

#include "WesternWildlifeDevEntries.cpp.gen.inl"
