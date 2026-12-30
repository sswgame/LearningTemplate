#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/CardTable/HubCardTableComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHubCardTableField{};
        template <>
        constexpr PrivateField<&HubCardTableComponent::_client> kHubCardTableField<struct Client>{};
        template <>
        constexpr PrivateField<&HubCardTableComponent::_role> kHubCardTableField<struct Role>{};
        template <>
        constexpr PrivateField<&HubCardTableComponent::_bHUDShown> kHubCardTableField<struct HUDShown>{};
    } // namespace

    /**
     * @struct HubCardTableDevEntries
     * @brief `HubCardTableComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HubCardTableDevEntries final : DevEntryExtension<HubCardTableDevEntries, HubCardTableComponent>
    {
        REFLECT_BODY();

        /** @brief 앉은 자리입니다(0 · 1). 앉지 않았으면 -1 입니다. */
        FUNCTION( Watch = "Hub.CardsSeat", Tooltip = "Seat at the card table (-1 without one)" )
        int32 getSeat() const { return kHubCardTableField<Role>.read( getTarget() ) == NetSessionRole::Client ? getClient().getSeat() : constant::InvalidIndex::kInt32; }
        FUNCTION( Watch = "Hub.CardsStarted", Tooltip = "1 once both seats of the card table are taken" )
        int32 getStartedValue() const { return kHubCardTableField<Role>.read( getTarget() ) == NetSessionRole::Client && getClient().isStarted() ? 1 : 0; }
        FUNCTION( Watch = "Hub.CardsHand", Tooltip = "Cards in this client's hand as dealt by the server" )
        int32 getHandCount() const { return static_cast<int32>( getTarget().getView()._listHandCardID.size() ); }
        FUNCTION( Watch = "Hub.CardsOpponentHand", Tooltip = "Number of cards the other seat holds (the cards themselves never reach this client)" )
        int32 getOpponentCardCount() const { return getTarget().getView()._opponentCardCount; }
        FUNCTION( Watch = "Hub.CardsActions", Tooltip = "Actions the server applied at this client's card table" )
        int32 getActionCount() const { return static_cast<int32>( getClient().getActions().size() ); }
        FUNCTION( Watch = "Hub.CardsFinished", Tooltip = "1 once the game at this client's card table is over" )
        int32 getFinishedValue() const { return getTarget().getView()._winner >= 0 ? 1 : 0; }
        FUNCTION( Watch = "Hub.CardsWinnerSeat", Tooltip = "Seat that won the card game (2 without a winner, -1 while it is played)" )
        int32 getWinnerSeat() const { return getTarget().getView()._winner; }
        FUNCTION( Watch = "Hub.CardsChips", Tooltip = "Poker chips (Matgo score) of this client's seat" )
        int32 getChipCount() const { return getTarget().getView()._myValue; }
        /** @brief HUD 화면에 걸려 탁자 값이 보이면 1 입니다. */
        FUNCTION( Watch = "Hub.CardsHUDShown", Tooltip = "1 while the HUD shows the hand dealt by the server" )
        int32 getHUDShownValue() const { return kHubCardTableField<HUDShown>.read( getTarget() ) != SW_FALSE ? 1 : 0; }

    private:
        const TurnRelayClient& getClient() const { return kHubCardTableField<Client>.read( getTarget() ); }
    };
} // namespace sw

#include "HubCardTableDevEntries.cpp.gen.inl"
