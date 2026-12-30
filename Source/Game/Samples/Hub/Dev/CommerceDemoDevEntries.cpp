#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/FeatureDemo/CommerceDemoComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCommerceDemoField{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_boxesToday> kCommerceDemoField<struct BoxesToday>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_guild> kCommerceDemoField<struct Guild>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_listCounterRow> kCommerceDemoField<struct CounterRow>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_contract> kCommerceDemoField<struct Contract>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_vault> kCommerceDemoField<struct Vault>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_board> kCommerceDemoField<struct Board>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_stall> kCommerceDemoField<struct Stall>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_auction> kCommerceDemoField<struct Auction>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_currency> kCommerceDemoField<struct Currency>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_npcWallet> kCommerceDemoField<struct NPCWallet>{};
        template <>
        constexpr PrivateField<&CommerceDemoComponent::_lastResult> kCommerceDemoField<struct LastResult>{};
    } // namespace

    /**
     * @struct CommerceDemoDevEntries
     * @brief `CommerceDemoComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CommerceDemoDevEntries final : DevEntryExtension<CommerceDemoDevEntries, CommerceDemoComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Commerce.BoxesToday", Tooltip = "Boxes bought today" )
        int32 getBoxesToday() const { return kCommerceDemoField<BoxesToday>.read( getTarget() ); }
        FUNCTION( Watch = "Commerce.GuildRank", Tooltip = "Rank in the NPC guild (0 to the maximum)" )
        int32 getGuildRank() const { return getGuild().has_value() ? getGuild()->getRank() : 0; }
        FUNCTION( Watch = "Commerce.GuildReputation", Tooltip = "Reputation earned in the NPC guild" )
        int32 getGuildReputation() const { return getGuild().has_value() ? getGuild()->getReputation() : 0; }
        FUNCTION( Watch = "Commerce.PanelRows", Tooltip = "Rows of the commerce panel as last built" )
        int32 countPanelRows() const { return static_cast<int32>( getCounterRow().size() ); }
        FUNCTION( Watch = "Commerce.PanelLabel", Tooltip = "Text of the panel row index" )
        string describePanelRow( int32 row ) const
        {
            const bool bInRange = 0 <= row && row < static_cast<int32>( getCounterRow().size() );
            return bInRange ? getCounterRow()[static_cast<size_t>( row )]._label : string{};
        }
        FUNCTION( Watch = "Commerce.CargoShown", Tooltip = "Whether the carrier shows the delivery cargo" )
        bool isCargoShown() const { return kCommerceDemoField<Contract>.read( getTarget() ).isActive(); }
        FUNCTION( Watch = "Commerce.VaultCount", Tooltip = "Items of the key in the storage vault" )
        int32 countStored( const hashed_string& itemID ) const { return kCommerceDemoField<Vault>.read( getTarget() ).has_value() ? kCommerceDemoField<Vault>.read( getTarget() )->getItemCount( itemID ) : 0; }
        FUNCTION( Watch = "Commerce.Parcels", Tooltip = "Parcels on the way or waiting to be claimed" )
        int32 countParcels() const { return kCommerceDemoField<Board>.read( getTarget() ).has_value() ? static_cast<int32>( kCommerceDemoField<Board>.read( getTarget() )->getParcels().size() ) : 0; }
        FUNCTION( Watch = "Commerce.Listings", Tooltip = "Items listed at the player stall" )
        int32 countListings() const { return getStall().has_value() ? static_cast<int32>( getStall()->getListings().size() ) : 0; }
        FUNCTION( Watch = "Commerce.Earnings", Tooltip = "Uncollected stall earnings" )
        int64 getEarnings() const { return getStall().has_value() ? getStall()->getEarnings() : 0; }
        FUNCTION( Watch = "Commerce.AuctionListings", Tooltip = "Items listed at the auction house" )
        int32 countAuctionListings() const { return getAuction().has_value() ? static_cast<int32>( getAuction()->getListings().size() ) : 0; }
        FUNCTION( Watch = "Commerce.AuctionCheapest", Tooltip = "Cheapest buyout of the item key at the auction house (0 none)" )
        int64 getAuctionCheapest( const hashed_string& itemID ) const { return getAuction().has_value() ? getAuction()->findCheapestBuyout( itemID ) : 0; }
        FUNCTION( Watch = "Commerce.AuctionAverage", Tooltip = "Average sale price of the item key (0 no sale)" )
        int64 getAuctionAverage( const hashed_string& itemID ) const { return getAuction().has_value() ? getAuction()->computeAveragePrice( itemID ) : 0; }
        FUNCTION( Watch = "Commerce.NPCGold", Tooltip = "Wallet balance of the NPC bidder" )
        int64 getNPCGold() const { return kCommerceDemoField<NPCWallet>.read( getTarget() ).getBalance( kCommerceDemoField<Currency>.read( getTarget() ) ); }
        FUNCTION( Watch = "Commerce.LastResult", Tooltip = "Result name of the last commerce command" )
        string describeLastResult() const { return string( kCommerceDemoField<LastResult>.read( getTarget() ).view() ); }

    private:
        const optional<NPCGuild>&                      getGuild() const { return kCommerceDemoField<Guild>.read( getTarget() ); }
        const vector<CommerceDemoComponent::KioskRow>& getCounterRow() const { return kCommerceDemoField<CounterRow>.read( getTarget() ); }
        const optional<PlayerStall>&                   getStall() const { return kCommerceDemoField<Stall>.read( getTarget() ); }
        const optional<AuctionHouse>&                  getAuction() const { return kCommerceDemoField<Auction>.read( getTarget() ); }
    };
} // namespace sw

#include "CommerceDemoDevEntries.cpp.gen.inl"
