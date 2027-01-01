#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Sports/Baseball/Component/BaseballGameModeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kBaseballField{};
        template <>
        constexpr PrivateField<&BaseballGameModeComponent::_arrHomeEventCount> kBaseballField<struct HomeEventCount>{};
    } // namespace

    /**
     * @struct BaseballGameModeDevEntries
     * @brief `BaseballGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 점수와 결과는 바탕 디렉터에 있다.
     */
    REFLECT()
    struct BaseballGameModeDevEntries final : DevEntryExtension<BaseballGameModeDevEntries, BaseballGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Baseball.HomeCanPitch", Tooltip = "1 while the home team can start its next pitch" )
        int32 getHomeCanPitch() const
        {
            const BaseballMatch& match = getTarget().getMatch();
            return getTarget().isStarted() && match.getPhase() == BaseballPhase::PitchSelect && match.getBattingSide() == SportsSide::kAway ? 1 : 0;
        }
        FUNCTION( Watch = "Baseball.PitchCharge", Tooltip = "How long the pitch is held: 1 is the best moment to release, 0 is not held" )
        float32 getPitchCharge() const { return getTarget().isStarted() ? getTarget().getMatch().getPitchCharge() : 0.0f; }
        FUNCTION( Watch = "Baseball.HomeSwingCue", Tooltip = "How near the best moment to swing is while a pitch flies to the home team: 1 is the moment, 0 is no pitch" )
        float32 getHomeSwingCue() const
        {
            const BaseballMatch& match = getTarget().getMatch();
            return getTarget().isStarted() && match.getBattingSide() == SportsSide::kHome ? match.getSwingCue() : 0.0f;
        }
        FUNCTION( Watch = "Baseball.HomeEventCount", Tooltip = "Match events of the home team so far; key: BaseballEventType name" )
        optional<int32> findHomeEventCount( const hashed_string& typeName ) const
        {
            const optional<BaseballEventType> type = EnumNameCache::tryParseEnum<BaseballEventType>( typeName.c_str() );
            return type.has_value() && *type != BaseballEventType::Count ? optional<int32>{ kBaseballField<HomeEventCount>.read( getTarget() )[*type] } : nullopt;
        }
    };
} // namespace sw

#include "BaseballGameModeDevEntries.cpp.gen.inl"
