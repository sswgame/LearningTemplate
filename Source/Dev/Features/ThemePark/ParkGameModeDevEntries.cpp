#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Component/ParkGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kParkField{};
        template <>
        constexpr PrivateField<&ParkGameModeComponent::_settings> kParkField<struct Settings>{};
        template <>
        constexpr PrivateField<&ParkGameModeComponent::_wallet> kParkField<struct WalletValue>{};
    } // namespace

    /**
     * @struct ParkGameModeDevEntries
     * @brief `ParkGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ParkGameModeDevEntries final : DevEntryExtension<ParkGameModeDevEntries, ParkGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "ThemePark.GuestCount", Tooltip = "Guests in the park of the first park game mode" )
        uint32 getGuestCount() const { return getTarget().getSimulation().getGuestCount(); }
        FUNCTION( Watch = "ThemePark.AverageHappiness", Tooltip = "Average happiness (0..1) of the guests in the first park game mode" )
        float32 getAverageHappiness() const { return getTarget().getSimulation().getAverageHappiness(); }
        /** @brief 지금까지 난 놀이기구 고장 수입니다. */
        FUNCTION( Watch = "ThemePark.BreakdownCount", Tooltip = "Ride breakdowns so far in the first park game mode" )
        uint32 getBreakdownCount() const
        {
            uint32 count = 0;
            for ( const ParkRide& ride : getTarget().getSimulation().getRides() )
            {
                count += ride._breakdownCount;
            }
            return count;
        }
        FUNCTION( Watch = "ThemePark.LitterCleaned", Tooltip = "Litter pieces cleaned by handymen" )
        uint32 getLitterCleanedCount() const { return getTarget().getSimulation().getLitterCleanedCount(); }
        FUNCTION( Watch = "ThemePark.AccidentCount", Tooltip = "Ride accidents so far" )
        uint32 getAccidentCount() const { return getTarget().getSimulation().getAccidentCount(); }
        FUNCTION( Watch = "ThemePark.EscapeCount", Tooltip = "Animal escapes so far" )
        uint32 getEscapeCount() const { return getTarget().getSimulation().getEscapeCount(); }
        /** @brief 우리 안의 동물 수(탈출한 것은 빼고)입니다. */
        FUNCTION( Watch = "ThemePark.AnimalCount", Tooltip = "Animals inside exhibits" )
        uint32 getAnimalCount() const
        {
            int32 count = 0;
            for ( const ParkExhibit& exhibit : getTarget().getSimulation().getExhibits() )
            {
                count += exhibit._animalCount;
            }
            return static_cast<uint32>( count );
        }
        FUNCTION( Watch = "ThemePark.BirthCount", Tooltip = "Animals born so far" )
        uint32 getBirthCount() const { return getTarget().getSimulation().getBirthCount(); }
        FUNCTION( Watch = "ThemePark.RepairCount", Tooltip = "Broken rides a mechanic has reached so far" )
        uint32 getMechanicRepairCount() const { return getTarget().getSimulation().getMechanicRepairCount(); }
        FUNCTION( Watch = "ThemePark.RideCount", Tooltip = "Built rides and exhibits" )
        uint32 getRideCount() const { return static_cast<uint32>( getTarget().getSimulation().getRides().size() ); }
        FUNCTION( Watch = "ThemePark.ParkRating", Tooltip = "Park rating" )
        int32 getParkRating() const { return getTarget().getSimulation().getParkRating(); }
        FUNCTION( Watch = "ThemePark.EntryFee", Tooltip = "Entry fee a guest pays at the gate" )
        int32 getEntryFee() const { return getTarget().getSimulation().getSettings()._entryFee; }
        FUNCTION( Watch = "ThemePark.Cash", Tooltip = "Money in the park bank" )
        int64 getCash() const { return kParkField<WalletValue>.read( getTarget() ).getBalance( kParkField<Settings>.read( getTarget() )._currency ); }
        /** @brief 지은 놀이기구 @p rideID(코스터는 설계 id)의 표값입니다. 짓지 않았으면 값이 없습니다. */
        FUNCTION( Watch = "ThemePark.TicketPrice", Tooltip = "Ticket price of the built ride whose id is key" )
        optional<int32> findTicketPrice( const hashed_string& rideID ) const
        {
            const ParkRide* const pRide = VectorUtil::findBy<&ParkRide::_id>( getTarget().getSimulation().getRides(), rideID );
            return pRide != nullptr ? optional<int32>{ pRide->_price } : nullopt;
        }
        /** @brief 지은 놀이기구 @p rideID 에 줄 선 손님 수입니다. 짓지 않았으면 값이 없습니다. */
        FUNCTION( Watch = "ThemePark.QueueLength", Tooltip = "Guests in the queue of the built ride whose id is key" )
        optional<int32> findQueueLength( const hashed_string& rideID ) const
        {
            const ParkRide* const pRide = VectorUtil::findBy<&ParkRide::_id>( getTarget().getSimulation().getRides(), rideID );
            return pRide != nullptr ? optional<int32>{ static_cast<int32>( pRide->_listQueue.size() ) } : nullopt;
        }
    };
} // namespace sw

#include "ParkGameModeDevEntries.cpp.gen.inl"
