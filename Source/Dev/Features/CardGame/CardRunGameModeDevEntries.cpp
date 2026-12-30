#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardRunGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCardRunField{};
        template <>
        constexpr PrivateField<&CardRunGameModeComponent::_run> kCardRunField<struct Run>{};
    } // namespace

    /**
     * @struct CardRunGameModeDevEntries
     * @brief `CardRunGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CardRunGameModeDevEntries final : DevEntryExtension<CardRunGameModeDevEntries, CardRunGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "CardRun.Floor", Tooltip = "Floor of the current node (-1 before the first pick)" )
        optional<int32> findFloor() const { return getRun().transform( &CardRun::getFloor ); }
        FUNCTION( Watch = "CardRun.Column", Tooltip = "Map column of the current node (-1 before the first pick)" )
        optional<int32> findColumn() const { return getRun().transform( &CardRun::getColumn ); }
        FUNCTION( Watch = "CardRun.RunID", Tooltip = "Run id of the open run" )
        optional<hashed_string> findRunID() const { return getRun().transform( &CardRun::getRunID ); }
        FUNCTION( Watch = "CardRun.DeckSize", Tooltip = "Cards in the run deck" )
        optional<int32> findDeckSize() const { return getRun().transform( &CardRun::getDeckSize ); }
        FUNCTION( Watch = "CardRun.Imprints", Tooltip = "Imprinted effects on the deck" )
        optional<int32> findImprintCount() const { return getRun().transform( &CardRun::getImprintCount ); }
        FUNCTION( Watch = "CardRun.SlotCount", Tooltip = "Choices in the current step" )
        optional<int32> findSlotCount() const
        {
            if ( getRun().has_value() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSlotCount() };
        }
        FUNCTION( Watch = "CardRun.ClockHour", Tooltip = "Hour the room clock shows" )
        optional<int32> findClockHour() const { return getRun().transform( &CardRun::getClockHour ); }
        FUNCTION( Watch = "CardRun.Cartridges", Tooltip = "Times the cartridge from the safe was played" )
        optional<int32> findCartridgeCount() const { return getRun().transform( &CardRun::getCartridgeCount ); }

    private:
        const optional<CardRun>& getRun() const { return kCardRunField<Run>.read( getTarget() ); }
    };
} // namespace sw

#include "CardRunGameModeDevEntries.cpp.gen.inl"
