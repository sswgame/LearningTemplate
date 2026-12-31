#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Sports/Basketball/Component/BasketballGameModeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kBasketballField{};
        template <>
        constexpr PrivateField<&BasketballGameModeComponent::_arrHomeEventCount> kBasketballField<struct HomeEventCount>{};
    } // namespace

    /**
     * @struct BasketballGameModeDevEntries
     * @brief `BasketballGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 점수와 결과는 바탕 디렉터에 있다.
     */
    REFLECT()
    struct BasketballGameModeDevEntries final : DevEntryExtension<BasketballGameModeDevEntries, BasketballGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Basketball.HomeHasBall", Tooltip = "1 while the player controlled by the local human holds the ball" )
        int32 getHomeHasBall() const
        {
            const BasketballMatch& match = getTarget().getMatch();
            return getTarget().isStarted() && match.findCarrier() == match.getActivePlayer( SportsSide::kHome ) ? 1 : 0;
        }
        FUNCTION( Watch = "Basketball.ShotCharge", Tooltip = "How long the shot is held: 1 is the best moment to release, 0 is not held" )
        float32 getShotCharge() const { return getTarget().isStarted() ? getTarget().getMatch().getShotCharge() : 0.0f; }
        FUNCTION( Watch = "Basketball.HomeEventCount", Tooltip = "Match events of the home team so far; key: BasketballEventType name" )
        optional<int32> findHomeEventCount( const hashed_string& typeName ) const
        {
            const optional<BasketballEventType> type = EnumNameCache::tryParseEnum<BasketballEventType>( typeName.c_str() );
            return type.has_value() && *type != BasketballEventType::Count ? optional<int32>{ kBasketballField<HomeEventCount>.read( getTarget() )[*type] } : nullopt;
        }
    };
} // namespace sw

#include "BasketballGameModeDevEntries.cpp.gen.inl"
