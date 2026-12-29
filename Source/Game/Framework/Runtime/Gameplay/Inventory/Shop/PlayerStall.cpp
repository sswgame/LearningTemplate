#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/PlayerStall.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    namespace
    {
        struct PlayerStallInternal
        {
            static constexpr uint32 kListingMinBytes = Inventory::kSlotStateMinBytes + 16; ///< 조각 + 값(8) + 번호 · 날(8)
        };
    } // namespace

    PlayerStall::PlayerStall( const ItemCatalog& catalog, const StallRules& desc )
        : _listListing{}
        , _listExpired{}
        , _desc{ desc }
        , _pCatalog{ &catalog }
        , _earnings{ 0 }
        , _soldCount{ 0 }
        , _day{ 0 }
        , _nextID{ 1 }
    {
    }

    MarketResult PlayerStall::list( Inventory& bag, int32 bagSlot, int32 count, int64 askPrice, int32* pOutListingID )
    {
        const InventorySlot* pSlot = bag.findSlotWithCount( bagSlot, count );
        if ( pSlot == nullptr )
            return MarketResult::NotOwned;
        if ( _pCatalog->isBound( pSlot->_itemID ) || pSlot->isServerItem() ) // 서버 개체는 서버 거래로만 넘긴다
            return MarketResult::Bound;
        if ( askPrice <= 0 || askPrice > kMaxAskPrice )
            return MarketResult::InvalidPrice;
        if ( static_cast<int32>( _listListing.size() ) >= _desc._maxListings )
            return MarketResult::Full;
        StallListing listing;
        listing._piece    = bag.takeFromSlot( bagSlot, count );
        listing._askPrice = askPrice;
        listing._id       = _nextID++;
        if ( pOutListingID != nullptr )
            *pOutListingID = listing._id;
        _listListing.push_back( std::move( listing ) );
        return MarketResult::Ok;
    }

    MarketResult PlayerStall::cancel( int32 listingID, Inventory& bag )
    {
        const optional<int32> index = VectorUtil::findIndexBy<&StallListing::_id, int32>( _listListing, listingID );
        if ( index.has_value() == false )
            return MarketResult::UnknownListing;
        if ( bag.addStack( _listListing[static_cast<size_t>( *index )]._piece ) == false )
            return MarketResult::NoRoom;
        VectorUtil::removeAt( _listListing, static_cast<size_t>( *index ) );
        return MarketResult::Ok;
    }

    MarketResult PlayerStall::collect( Wallet& wallet )
    {
        if ( _earnings <= 0 )
            return MarketResult::Nothing;
        if ( wallet.canAdd( _desc._currency, _earnings ) == false || wallet.add( _desc._currency, _earnings ) == false )
            return MarketResult::NoRoom;
        _earnings = 0;
        return MarketResult::Ok;
    }

    MarketResult PlayerStall::reclaim( Inventory& bag )
    {
        if ( _listExpired.empty() )
            return MarketResult::Nothing;
        if ( bag.addStacks( _listExpired ) == false )
            return MarketResult::NoRoom;
        _listExpired.clear();
        return MarketResult::Ok;
    }

    float32 PlayerStall::computeSaleChance( const InventorySlot& piece, int64 askPrice ) const
    {
        const ItemDef* pItem = _pCatalog->find( piece._itemID );
        if ( pItem == nullptr || pItem->_value <= 0 )
            return 0.0f;
        const float64 worth = static_cast<float64>( pItem->_value ) * piece._count;
        return static_cast<float32>( MathUtil::clamp( 2.0 - static_cast<float64>( askPrice ) / worth, 0.0, 1.0 ) );
    }

    void PlayerStall::advanceDay()
    {
        if ( _day < MathUtil::kMaxInt32 )
            ++_day;
        for ( StallListing& listing : _listListing )
        {
            const float32 roll = RandomMix::toUnitFloatExclusive( RandomMix::hashCoord( _day, listing._id, _desc._seed ) );
            if ( roll < computeSaleChance( listing._piece, listing._askPrice ) )
            {
                const int64 commission = listing._askPrice * _desc._commissionPercent / constant::ratio::kPercent<int64>;
                const int64 proceeds   = listing._askPrice - commission;
                _earnings              = MathUtil::addSaturated( _earnings, proceeds );
                ++_soldCount;
                listing._id = 0; // 팔린 표시 — 아래에서 지운다
                continue;
            }
            ++listing._daysListed;
            if ( listing._daysListed < _desc._expiryDays )
                continue;
            _listExpired.push_back( listing._piece );
            listing._id = 0;
        }
        (void)VectorUtil::removeIf( _listListing, []( const StallListing& listing )
        { return listing._id == 0; } );
    }

    void PlayerStall::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.value( _earnings );
        io.value( _soldCount );
        io.value( _day );
        io.value( _nextID );
        uint32 listingCount = static_cast<uint32>( _listListing.size() );
        io.serializeCount( PlayerStallInternal::kListingMinBytes, listingCount );
        const bool bCountsValid = 0 <= _soldCount && 0 <= _day;
        const bool bMoneyValid  = 0 <= _earnings && 0 < _nextID;
        const bool bHeaderValid = bCountsValid && bMoneyValid;
        if ( io.validate( bHeaderValid ) == false || io.isOk() == false )
            return;
        if ( io.isReading() )
            _listListing.assign( listingCount, StallListing{} );
        for ( StallListing& listing : _listListing )
        {
            Inventory::serializeSlot( io, listing._piece );
            io.value( listing._askPrice );
            io.value( listing._id );
            io.value( listing._daysListed );
            const bool bListingValid = 0 < listing._askPrice && listing._askPrice <= kMaxAskPrice && 0 < listing._id && listing._id < _nextID;
            const bool bPieceValid   = listing._piece.isEmpty() == false;
            const bool bValid        = bListingValid && bPieceValid;
            if ( io.validate( bValid ) == false || io.isOk() == false )
                return;
        }
        uint32 expiredCount = static_cast<uint32>( _listExpired.size() );
        io.serializeCount( Inventory::kSlotStateMinBytes, expiredCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
            _listExpired.assign( expiredCount, InventorySlot{} );
        for ( InventorySlot& piece : _listExpired )
        {
            Inventory::serializeSlot( io, piece );
        }
    }
} // namespace sw
