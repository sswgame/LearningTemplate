#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/World/Land/PropScatterComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kPropScatterField{};
        template <>
        constexpr PrivateField<&PropScatterComponent::_listSpawned> kPropScatterField<struct Spawned>{};
    } // namespace

    /**
     * @struct PropScatterDevEntries
     * @brief `PropScatterComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PropScatterDevEntries final : DevEntryExtension<PropScatterDevEntries, PropScatterComponent>
    {
        REFLECT_BODY();

        /** @brief 플레이 시작에 스폰해 둔 소품 수입니다. */
        FUNCTION( Watch = "PropScatter.PlacedCount", Tooltip = "Props the target's scatter spawned at play start" )
        uint32 getPlacedCount() const { return static_cast<uint32>( kPropScatterField<Spawned>.read( getTarget() ).size() ); }
    };
} // namespace sw

#include "PropScatterDevEntries.cpp.gen.inl"
