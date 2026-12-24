#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/AuctionHouse.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    namespace
    {
        struct AuctionHouseInternal
        {
            static constexpr int64  kPercent         = 100;
            static constexpr uint32 kListingMinBytes = Inventory::kSlotStateMinBytes + 48; ///< 조각 + 이름 둘(8) + 값 넷(32) + 번호 · 날(8)
            static constexpr uint32 kMailMinBytes    = Inventory::kSlotStateMinBytes + 12; ///< 조각 + 이름(4) + 돈(8)
            static constexpr uint32 kSaleMinBytes    = 12;                                 ///< 이름(4) + 단가(8)

            static int64 addSaturated( int64 a, int64 b ) { return a > MathUtil::kMaxInt64 - b ? MathUtil::kMaxInt64 : a + b; }
        };
    } // namespace

    AuctionHouse::AuctionHouse( const ItemCatalog& catalog, const AuctionRules& rules )
        : _listListing{}
        , _listMail{}
        , _listSale{}
        , _rules{ rules }
        , _pCatalog{ &catalog }
        , _nextID{ 1 }
    {
    }

    AuctionResult AuctionHouse::list( const hashed_string& seller, Inventory& bag, Wallet& wallet, int32 bagSlot, int32 count, int64 startPrice, int64 buyoutPrice, int32* pOutListingID )
    {
        const InventorySlot* pSlot      = bag.findFilledSlot( bagSlot );
        const bool           bNotEnough = pSlot == nullptr || pSlot->_count < count;
        if ( count <= 0 || bNotEnough )
            return AuctionResult::NotOwned;
        if ( _pCatalog->isBound( pSlot->_itemID ) || pSlot->isServerItem() ) // 서버 개체는 서버 거래로만 넘긴다
            return AuctionResult::Bound;
        const bool bStartValid  = 0 < startPrice && startPrice <= kMaxPrice;
        const bool bBuyoutValid = buyoutPrice == 0 || ( startPrice <= buyoutPrice && buyoutPrice <= kMaxPrice );
        if ( bStartValid == false || bBuyoutValid == false )
            return AuctionResult::InvalidPrice;
        int32 listed = 0;
        for ( const AuctionListing& listing : _listListing )
        {
            listed += listing._seller == seller ? 1 : 0;
        }
        if ( listed >= _rules._maxListingsPerSeller )
            return AuctionResult::Full;
        const int64 deposit = startPrice * _rules._depositPercent / AuctionHouseInternal::kPercent;
        if ( deposit > 0 && wallet.trySpend( _rules._currency, deposit ) == false )
            return AuctionResult::NotEnoughMoney;

        AuctionListing listing;
        listing._piece       = bag.takeFromSlot( bagSlot, count );
        listing._seller      = seller;
        listing._startPrice  = startPrice;
        listing._buyoutPrice = buyoutPrice;
        listing._deposit     = deposit;
        listing._id          = _nextID++;
        listing._daysLeft    = MathUtil::max( 1, _rules._durationDays );
        if ( pOutListingID != nullptr )
            *pOutListingID = listing._id;
        _listListing.push_back( std::move( listing ) );
        return AuctionResult::Ok;
    }

    int64 AuctionHouse::computeMinBid( const AuctionListing& listing ) const
    {
        if ( listing._bidder.empty() )
            return listing._startPrice;
        const int64 raise = listing._bid * _rules._minRaisePercent / AuctionHouseInternal::kPercent;
        return listing._bid + MathUtil::max( int64{ 1 }, raise );
    }

    AuctionResult AuctionHouse::bid( const hashed_string& bidder, Wallet& wallet, int32 listingID, int64 amount )
    {
        const optional<int32> index = VectorUtil::findIndexBy<&AuctionListing::_id, int32>( _listListing, listingID );
        if ( index.has_value() == false )
            return AuctionResult::UnknownListing;
        AuctionListing& listing = _listListing[static_cast<size_t>( *index )];
        if ( bidder.empty() || listing._seller == bidder )
            return AuctionResult::OwnListing;
        const bool bBuyout = listing._buyoutPrice > 0 && amount >= listing._buyoutPrice;
        if ( amount > kMaxPrice )
            return AuctionResult::InvalidPrice;
        if ( bBuyout == false && amount < computeMinBid( listing ) )
            return AuctionResult::BidTooLow;
        const int64 price = bBuyout ? listing._buyoutPrice : amount;
        if ( wallet.trySpend( _rules._currency, price ) == false )
            return AuctionResult::NotEnoughMoney;
        if ( listing._bidder.empty() == false )
            addMoneyMail( listing._bidder, listing._bid );
        listing._bidder = bidder;
        listing._bid    = price;
        if ( bBuyout )
        {
            settle( listing );
            VectorUtil::removeAt( _listListing, static_cast<size_t>( *index ) );
        }
        return AuctionResult::Ok;
    }

    AuctionResult AuctionHouse::cancel( const hashed_string& seller, int32 listingID )
    {
        const optional<int32> index = VectorUtil::findIndexBy<&AuctionListing::_id, int32>( _listListing, listingID );
        if ( index.has_value() == false )
            return AuctionResult::UnknownListing;
        const AuctionListing& listing = _listListing[static_cast<size_t>( *index )];
        if ( listing._seller != seller )
            return AuctionResult::NotSeller;
        if ( listing._bidder.empty() == false )
            return AuctionResult::HasBids;
        addItemMail( seller, listing._piece );
        VectorUtil::removeAt( _listListing, static_cast<size_t>( *index ) );
        return AuctionResult::Ok;
    }

    void AuctionHouse::settle( const AuctionListing& listing )
    {
        const int64 commission = listing._bid * _rules._commissionPercent / AuctionHouseInternal::kPercent;
        addItemMail( listing._bidder, listing._piece );
        addMoneyMail( listing._seller, AuctionHouseInternal::addSaturated( listing._bid - commission, listing._deposit ) );
        if ( _rules._historyLimit <= 0 )
            return;
        if ( static_cast<int32>( _listSale.size() ) >= _rules._historyLimit )
            VectorUtil::removeAt( _listSale, size_t{ 0 } );
        _listSale.push_back( AuctionSale{ listing._piece._itemID, listing._bid / MathUtil::max( 1, listing._piece._count ) } );
    }

    void AuctionHouse::advanceDay()
    {
        for ( AuctionListing& listing : _listListing )
        {
            if ( --listing._daysLeft > 0 )
                continue;
            if ( listing._bidder.empty() )
                addItemMail( listing._seller, listing._piece );
            else
                settle( listing );
        }
        (void)VectorUtil::removeIf( _listListing, []( const AuctionListing& listing )
        { return listing._daysLeft <= 0; } );
    }

    void AuctionHouse::addMoneyMail( const hashed_string& owner, int64 money )
    {
        if ( money <= 0 )
            return;
        for ( AuctionMail& mail : _listMail )
        {
            // 돈만 든 우편은 주인마다 하나로 합친다(입찰이 밀릴 때마다 우편이 늘지 않게)
            if ( mail._owner == owner && mail._piece.isEmpty() )
            {
                mail._money = AuctionHouseInternal::addSaturated( mail._money, money );
                return;
            }
        }
        _listMail.push_back( AuctionMail{ InventorySlot{}, owner, money } );
    }

    void AuctionHouse::addItemMail( const hashed_string& owner, const InventorySlot& piece )
    {
        _listMail.push_back( AuctionMail{ piece, owner, 0 } );
    }

    AuctionResult AuctionHouse::claim( const hashed_string& owner, Wallet& wallet, Inventory& bag )
    {
        AuctionResult result = AuctionResult::Nothing;
        size_t        index  = 0;
        while ( index < _listMail.size() )
        {
            const AuctionMail& mail = _listMail[index];
            if ( mail._owner != owner )
            {
                ++index;
                continue;
            }
            // 우편 하나는 돈이나 물건 한쪽만 든다 — 하나가 실패하면 그 우편은 그대로 남는다
            const bool bFits  = mail._money <= MathUtil::kMaxInt64 - MathUtil::max( int64{ 0 }, wallet.getBalance( _rules._currency ) );
            bool       bTaken = true;
            if ( mail._money > 0 )
                bTaken = bFits && wallet.add( _rules._currency, mail._money );
            else
                bTaken = bag.addStack( mail._piece );
            if ( bTaken == false )
                return AuctionResult::NoRoom;
            VectorUtil::removeAt( _listMail, index );
            result = AuctionResult::Ok;
        }
        return result;
    }

    int32 AuctionHouse::countMail( const hashed_string& owner ) const
    {
        int32 count = 0;
        for ( const AuctionMail& mail : _listMail )
        {
            count += mail._owner == owner ? 1 : 0;
        }
        return count;
    }

    int64 AuctionHouse::findCheapestBuyout( const hashed_string& itemID ) const
    {
        int64 cheapest = 0;
        for ( const AuctionListing& listing : _listListing )
        {
            const bool bMatches = listing._piece._itemID == itemID && listing._buyoutPrice > 0;
            const bool bLower   = cheapest == 0 || listing._buyoutPrice < cheapest;
            if ( bMatches && bLower )
                cheapest = listing._buyoutPrice;
        }
        return cheapest;
    }

    int64 AuctionHouse::computeAveragePrice( const hashed_string& itemID ) const
    {
        int64 total = 0;
        int64 count = 0;
        for ( const AuctionSale& sale : _listSale )
        {
            if ( sale._itemID != itemID )
                continue;
            total = AuctionHouseInternal::addSaturated( total, sale._unitPrice );
            ++count;
        }
        return count > 0 ? total / count : 0;
    }

    void AuctionHouse::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.value( _nextID );
        uint32 listingCount = static_cast<uint32>( _listListing.size() );
        io.count( AuctionHouseInternal::kListingMinBytes, listingCount );
        if ( io.check( 0 < _nextID ) == false || io.isOk() == false )
            return;
        if ( io.isReading() )
            _listListing.assign( listingCount, AuctionListing{} );
        for ( AuctionListing& listing : _listListing )
        {
            Inventory::serializeSlot( io, listing._piece );
            io.value( listing._seller );
            io.value( listing._bidder );
            io.value( listing._startPrice );
            io.value( listing._buyoutPrice );
            io.value( listing._bid );
            io.value( listing._deposit );
            io.value( listing._id );
            io.value( listing._daysLeft );
            const bool bPricesValid = 0 < listing._startPrice && listing._startPrice <= kMaxPrice && 0 <= listing._buyoutPrice && listing._buyoutPrice <= kMaxPrice;
            const bool bMoneyValid  = 0 <= listing._bid && listing._bid <= kMaxPrice && 0 <= listing._deposit && listing._deposit <= kMaxPrice;
            const bool bIDValid     = 0 < listing._id && listing._id < _nextID && 0 < listing._daysLeft;
            const bool bAmountValid = bPricesValid && bMoneyValid;
            const bool bEntryValid  = bIDValid && listing._piece.isEmpty() == false;
            const bool bValid       = bAmountValid && bEntryValid;
            if ( io.check( bValid ) == false || io.isOk() == false )
                return;
        }
        uint32 mailCount = static_cast<uint32>( _listMail.size() );
        io.count( AuctionHouseInternal::kMailMinBytes, mailCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
            _listMail.assign( mailCount, AuctionMail{} );
        for ( AuctionMail& mail : _listMail )
        {
            Inventory::serializeSlot( io, mail._piece );
            io.value( mail._owner );
            io.value( mail._money );
            if ( io.check( 0 <= mail._money ) == false || io.isOk() == false )
                return;
        }
        uint32 saleCount = static_cast<uint32>( _listSale.size() );
        io.count( AuctionHouseInternal::kSaleMinBytes, saleCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
            _listSale.assign( saleCount, AuctionSale{} );
        for ( AuctionSale& sale : _listSale )
        {
            io.value( sale._itemID );
            io.value( sale._unitPrice );
            if ( io.check( 0 <= sale._unitPrice ) == false || io.isOk() == false )
                return;
        }
    }
} // namespace sw
