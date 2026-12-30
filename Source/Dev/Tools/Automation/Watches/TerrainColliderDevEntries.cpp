#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Environment/Terrain/TerrainColliderComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kTerrainColliderEntryField{};
        template <>
        constexpr PrivateField<&TerrainColliderComponent::_listBody> kTerrainColliderEntryField<struct ColliderBodyList>{};
    } // namespace

    /** @struct TerrainColliderDevEntries @brief 지형 콜라이더의 감시 값입니다. */
    REFLECT()
    struct TerrainColliderDevEntries final : DevEntryExtension<TerrainColliderDevEntries, TerrainColliderComponent>
    {
        REFLECT_BODY();

        /** @brief 살아 있는 청크 바디 수입니다. 모두 구멍인 청크는 바디가 없다. */
        FUNCTION( Watch = "TerrainCollider.BodyCount", Tooltip = "Static chunk bodies the first terrain collider holds (0 before play or without a terrain)" )
        uint32 getBodyCount() const
        {
            uint32 count = 0;
            for ( const PhysicsBodyHandle& body : kTerrainColliderEntryField<ColliderBodyList>.read( getTarget() ) )
            {
                count += body.isValid() ? 1u : 0u;
            }
            return count;
        }
    };
} // namespace sw

#include "TerrainColliderDevEntries.cpp.gen.inl"
