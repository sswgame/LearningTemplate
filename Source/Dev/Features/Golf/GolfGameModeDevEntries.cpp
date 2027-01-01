#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/Component/GolfGameModeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kGolfField{};
        template <>
        constexpr PrivateField<&GolfGameModeComponent::_arrHomeEventCount> kGolfField<struct HomeEventCount>{};
    } // namespace

    /**
     * @struct GolfGameModeDevEntries
     * @brief `GolfGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 타수와 결과는 바탕 디렉터에 있다.
     */
    REFLECT()
    struct GolfGameModeDevEntries final : DevEntryExtension<GolfGameModeDevEntries, GolfGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Golf.HomeCanSwing", Tooltip = "1 while the local player may start a swing and the suggested shot is ready" )
        int32 getHomeCanSwing() const { return isHomePhase( GolfPhase::Aiming ) && getTarget().getMatch().getPlan()._bDone == SW_TRUE ? 1 : 0; }
        FUNCTION( Watch = "Golf.PowerGap", Tooltip = "Suggested power minus the power the local player has charged so far; 1 while not charging" )
        float32 getPowerGap() const
        {
            const GolfMatch& match = getTarget().getMatch();
            return isHomePhase( GolfPhase::Charging ) ? match.getPlan()._best._power - match.computePower() : 1.0f;
        }
        FUNCTION( Watch = "Golf.ImpactTimeLeft", Tooltip = "Seconds until the local player's club meets the ball; 1 while no swing is coming down" )
        float32 getImpactTimeLeft() const { return isHomePhase( GolfPhase::Impact ) ? getTarget().getMatch().computeImpactTimeLeft() : 1.0f; }
        FUNCTION( Watch = "Golf.HomeEventCount", Tooltip = "Match events of the home player so far; key: GolfEventType name" )
        optional<int32> findHomeEventCount( const hashed_string& typeName ) const
        {
            const optional<GolfEventType> type = EnumNameCache::tryParseEnum<GolfEventType>( typeName.c_str() );
            return type.has_value() && *type != GolfEventType::Count ? optional<int32>{ kGolfField<HomeEventCount>.read( getTarget() )[*type] } : nullopt;
        }

    private:
        bool isHomePhase( GolfPhase phase ) const
        {
            const GolfMatch& match = getTarget().getMatch();
            return getTarget().isStarted() && match.isOver() == false && match.getCurrentSide() == SportsSide::kHome && match.getPhase() == phase;
        }
    };
} // namespace sw

#include "GolfGameModeDevEntries.cpp.gen.inl"
