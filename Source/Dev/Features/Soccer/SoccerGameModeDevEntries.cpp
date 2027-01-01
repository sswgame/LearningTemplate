#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Sports/Soccer/Component/SoccerGameModeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSoccerField{};
        template <>
        constexpr PrivateField<&SoccerGameModeComponent::_arrHomeEventCount> kSoccerField<struct HomeEventCount>{};
    } // namespace

    /**
     * @struct SoccerGameModeDevEntries
     * @brief `SoccerGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 점수와 결과는 바탕 디렉터에 있다.
     */
    REFLECT()
    struct SoccerGameModeDevEntries final : DevEntryExtension<SoccerGameModeDevEntries, SoccerGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Soccer.HomeHasBall", Tooltip = "1 while the player controlled by the local human holds the ball" )
        int32 getHomeHasBall() const
        {
            const SoccerMatch& match = getTarget().getMatch();
            return getTarget().isStarted() && match.findCarrier() == match.getActivePlayer( SportsSide::kHome ) ? 1 : 0;
        }
        FUNCTION( Watch = "Soccer.ShotCharge", Tooltip = "Power of the shot being held (0 .. 1), 0 is not held" )
        float32 getShotCharge() const { return getTarget().isStarted() ? getTarget().getMatch().getShotCharge() : 0.0f; }
        FUNCTION( Watch = "Soccer.GoalDistance", Tooltip = "Ground distance in meters from the player controlled by the local human to the goal he attacks" )
        float32 getGoalDistance() const
        {
            const SoccerMatch& match = getTarget().getMatch();
            return getTarget().isStarted() ? match.computeGoalDistance( match.getActivePlayer( SportsSide::kHome ) ) : 0.0f;
        }
        FUNCTION( Watch = "Soccer.HomeEventCount", Tooltip = "Match events of the home team so far; key: SoccerEventType name" )
        optional<int32> findHomeEventCount( const hashed_string& typeName ) const
        {
            const optional<SoccerEventType> type = EnumNameCache::tryParseEnum<SoccerEventType>( typeName.c_str() );
            return type.has_value() && *type != SoccerEventType::Count ? optional<int32>{ kSoccerField<HomeEventCount>.read( getTarget() )[*type] } : nullopt;
        }
    };
} // namespace sw

#include "SoccerGameModeDevEntries.cpp.gen.inl"
