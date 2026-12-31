#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Kits/Genre/Sports/Fishing/Component/FishingGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct FishingGameModeDevEntries
     * @brief `FishingGameModeComponent` 의 감시 값입니다. 판이 열리기 전이면 참가자가 없어 빈 값입니다.
     */
    REFLECT()
    struct FishingGameModeDevEntries final : DevEntryExtension<FishingGameModeDevEntries, FishingGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Fishing.Phase", Tooltip = "FishingPhase name of the local player" )
        optional<FishingPhase> findPhase() const
        {
            const FishingParticipant* const pParticipant = findPlayer();
            return pParticipant != nullptr ? optional<FishingPhase>{ pParticipant->_phase } : nullopt;
        }
        FUNCTION( Watch = "Fishing.BiteOpen", Tooltip = "1 while a fish bites the line of the local player" )
        optional<int32> findBiteOpen() const
        {
            const FishingParticipant* const pParticipant = findPlayer();
            return pParticipant != nullptr ? optional<int32>{ pParticipant->_bite.isOpen() ? 1 : 0 } : nullopt;
        }
        FUNCTION( Watch = "Fishing.CastPower", Tooltip = "Cast power the local player is charging (0 to 1)" )
        optional<float32> findCastPower() const { return findPlayer() != nullptr ? optional<float32>{ getTarget().getMatch().getCastPower( FishingGameModeComponent::kLocalPlayer ) } : nullopt; }
        FUNCTION( Watch = "Fishing.CatchCount", Tooltip = "Fish the local player landed" )
        optional<int32> findCatchCount() const
        {
            const FishingParticipant* const pParticipant = findPlayer();
            return pParticipant != nullptr ? optional<int32>{ pParticipant->_catchCount } : nullopt;
        }
        FUNCTION( Watch = "Fishing.Weight", Tooltip = "Total catch of a contestant in grams; key: contestant number (0 is the local player)" )
        int32 getWeight( int32 player ) const { return getTarget().getMatch().getScore( player ); }
        FUNCTION( Watch = "Fishing.Placement", Tooltip = "Placement of the local player (1 is first)" )
        int32 getPlacement() const { return getTarget().getMatch().computePlacement( FishingGameModeComponent::kLocalPlayer ); }

    private:
        const FishingParticipant* findPlayer() const { return VectorUtil::findAt( getTarget().getMatch().getParticipants(), FishingGameModeComponent::kLocalPlayer ); }
    };
} // namespace sw

#include "FishingGameModeDevEntries.cpp.gen.inl"
