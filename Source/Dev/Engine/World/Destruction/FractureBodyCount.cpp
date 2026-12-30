#include "pch.h"

#include "Dev/Engine/World/Destruction/FractureBodyCount.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"

#include "Engine/World/Destruction/Fracture/FractureBaseComponent.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kFractureBodyField{};
        template <>
        constexpr PrivateField<&FractureBaseComponent::_groupBodies> kFractureBodyField<struct FractureGroupBodies>{};
        template <>
        constexpr PrivateField<&FractureBaseComponent::GroupBodies::_listGroup> kFractureBodyField<struct FractureGroupList>{};
        template <>
        constexpr PrivateField<&FractureBaseComponent::GroupBodies::_listLeafStaticBody> kFractureBodyField<struct FractureLeafBodyList>{};
    } // namespace

    FractureBodyCount FractureBodyCount::count( const FractureBaseComponent& fracture )
    {
        const auto&       groupBodies = kFractureBodyField<FractureGroupBodies>.read( fracture );
        FractureBodyCount result;
        for ( const auto& group : kFractureBodyField<FractureGroupList>.read( groupBodies ) )
        {
            result._dynamic += group._body.isValid() ? 1u : 0u;
        }
        for ( const PhysicsBodyHandle& body : kFractureBodyField<FractureLeafBodyList>.read( groupBodies ) )
        {
            result._static += body.isValid() ? 1u : 0u;
        }
        return result;
    }
} // namespace sw
