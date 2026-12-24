#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/DeliveryBoard.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    namespace
    {
        struct DeliveryInternal
        {
            /** 소포 하나 — 이름 둘(8) + 요금(8) + 정수 넷(16) + 깃발(1) + 조각 수(4) 이상 */
            static constexpr uint32 kParcelMinBytes = 37;
        };
    } // namespace

    DeliveryBoard::DeliveryBoard( const DeliveryRates& rates )
        : _listParcel{}
        , _rates{ rates }
        , _nextID{ 1 }
    {
    }

    optional<int64> DeliveryBoard::computeFee( int32 distance, bool bLinked ) const
    {
        if ( distance < 0 )
            return nullopt;
        const int64 multiplier = bLinked ? 1 : MathUtil::max( 1, _rates._unlinkedMultiplier );
        const int64 perMax     = distance > 0 ? ( MathUtil::kMaxInt64 - _rates._baseFee ) / distance : MathUtil::kMaxInt64;
        const int64 fee        = _rates._feePerDistance > perMax ? MathUtil::kMaxInt64 : _rates._baseFee + _rates._feePerDistance * distance;
        return fee > MathUtil::kMaxInt64 / multiplier ? MathUtil::kMaxInt64 : fee * multiplier;
    }

    DeliveryResult DeliveryBoard::send( Inventory& bag, int32 bagSlot, int32 count, const hashed_string& origin, const hashed_string& destination, int32 distance, bool bLinked,
                                        bool bCollectOnDelivery, Wallet& wallet, int32* pOutParcelID )
    {
        const InventorySlot* pSlot      = bag.findFilledSlot( bagSlot );
        const bool           bNotEnough = pSlot == nullptr || pSlot->_count < count;
        if ( count <= 0 || bNotEnough )
            return DeliveryResult::NotOwned;
        if ( bag.getCatalog().isBound( pSlot->_itemID ) || pSlot->isServerItem() ) // 서버 개체는 서버 거래로만 넘긴다
            return DeliveryResult::Bound;
        const optional<int64> computed = computeFee( distance, bLinked );
        if ( computed.has_value() == false )
            return DeliveryResult::NotHere;
        const int64 fee     = *computed;
        const bool  bPayNow = bCollectOnDelivery == false && fee > 0;
        if ( bPayNow && wallet.trySpend( _rates._currency, fee ) == false )
            return DeliveryResult::NotEnoughMoney;

        const int32    perDay = MathUtil::max( 1, _rates._distancePerDay );
        DeliveryParcel parcel;
        parcel._listPiece.push_back( bag.takeFromSlot( bagSlot, count ) );
        parcel._origin      = origin;
        parcel._destination = destination;
        parcel._feeDue      = bCollectOnDelivery ? fee : 0;
        parcel._id          = _nextID++;
        parcel._travelDays  = MathUtil::max( 1, distance / perDay + ( distance % perDay != 0 ? 1 : 0 ) );
        parcel._daysLeft    = parcel._travelDays;
        if ( pOutParcelID != nullptr )
            *pOutParcelID = parcel._id;
        _listParcel.push_back( std::move( parcel ) );
        return DeliveryResult::Ok;
    }

    DeliveryResult DeliveryBoard::claim( int32 parcelID, const hashed_string& place, StorageVault& vault, Wallet& wallet )
    {
        const optional<int32> index = VectorUtil::findIndexBy<&DeliveryParcel::_id, int32>( _listParcel, parcelID );
        if ( index.has_value() == false )
            return DeliveryResult::UnknownParcel;
        const DeliveryParcel& parcel = _listParcel[static_cast<size_t>( *index )];
        if ( parcel._destination != place )
            return DeliveryResult::NotHere;
        if ( parcel._daysLeft > 0 )
            return DeliveryResult::InTransit;
        if ( wallet.canAfford( _rates._currency, parcel._feeDue ) == false )
            return DeliveryResult::NotEnoughMoney;
        if ( vault.receive( parcel._listPiece ) != StorageResult::Ok )
            return DeliveryResult::NoRoom;
        if ( parcel._feeDue > 0 )
            (void)wallet.trySpend( _rates._currency, parcel._feeDue ); // 위에서 잔액을 확인했고 그 사이 지갑을 쓰지 않았다
        VectorUtil::removeAt( _listParcel, static_cast<size_t>( *index ) );
        return DeliveryResult::Ok;
    }

    void DeliveryBoard::advanceDay()
    {
        for ( DeliveryParcel& parcel : _listParcel )
        {
            if ( parcel._daysLeft > 0 )
            {
                --parcel._daysLeft;
                continue;
            }
            if ( parcel._bReturned == SW_TRUE || parcel._daysWaiting > _rates._holdDays )
                continue;
            ++parcel._daysWaiting;
            if ( parcel._daysWaiting <= _rates._holdDays )
                continue;
            const hashed_string back = parcel._origin;
            parcel._origin           = parcel._destination;
            parcel._destination      = back;
            parcel._daysLeft         = parcel._travelDays;
            parcel._feeDue           = 0;
            parcel._bReturned        = SW_TRUE;
        }
    }

    const DeliveryParcel* DeliveryBoard::findParcel( int32 parcelID ) const
    {
        return VectorUtil::findBy<&DeliveryParcel::_id>( _listParcel, parcelID );
    }

    void DeliveryBoard::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.value( _nextID );
        uint32 parcelCount = static_cast<uint32>( _listParcel.size() );
        io.count( DeliveryInternal::kParcelMinBytes, parcelCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
            _listParcel.assign( parcelCount, DeliveryParcel{} );
        for ( DeliveryParcel& parcel : _listParcel )
        {
            io.value( parcel._origin );
            io.value( parcel._destination );
            io.value( parcel._feeDue );
            io.value( parcel._id );
            io.value( parcel._travelDays );
            io.value( parcel._daysLeft );
            io.value( parcel._daysWaiting );
            io.value( parcel._bReturned );
            uint32 pieceCount = static_cast<uint32>( parcel._listPiece.size() );
            io.count( Inventory::kSlotStateMinBytes, pieceCount );
            const bool bParcelValid = 0 <= parcel._feeDue && 0 < parcel._id && parcel._id < _nextID && 0 <= parcel._daysLeft && 0 <= parcel._daysWaiting && 0 < pieceCount;
            if ( io.check( bParcelValid ) == false )
                return;
            if ( io.isReading() )
                parcel._listPiece.assign( pieceCount, InventorySlot{} );
            for ( InventorySlot& piece : parcel._listPiece )
            {
                Inventory::serializeSlot( io, piece );
            }
            if ( io.isOk() == false )
                return;
        }
    }

    DeliveryContract::DeliveryContract()
        : _job{}
        , _carrier{}
        , _condition{ 1.0f }
        , _travelled{ 0.0f }
        , _daysLeft{ 0 }
        , _movement{ DeliveryMovement::Stop }
        , _bActive{ SW_FALSE }
    {
    }

    DeliveryResult DeliveryContract::accept( const DeliveryJobDef& job )
    {
        if ( isActive() )
            return DeliveryResult::Busy;
        _job       = job;
        _carrier   = DeliveryCarrierDef{};
        _condition = 1.0f;
        _daysLeft  = job._daysLimit;
        _travelled = 0.0f;
        _movement  = DeliveryMovement::Stop;
        _bActive   = SW_TRUE;
        return DeliveryResult::Ok;
    }

    void DeliveryContract::damage( float32 impact )
    {
        const bool bImpactValid = MathUtil::isFinite( impact ) && impact > 0.0f;
        if ( isActive() == false || bImpactValid == false )
            return;
        _condition = MathUtil::max( 0.0f, _condition - impact * _job._fragility );
    }

    DeliveryResult DeliveryContract::load( const DeliveryCarrierDef& carrier )
    {
        if ( isActive() == false )
            return DeliveryResult::NoContract;
        if ( isLoaded() )
            return DeliveryResult::Busy;
        if ( carrier._name.empty() )
            return DeliveryResult::NotOwned;
        _carrier = carrier;
        return DeliveryResult::Ok;
    }

    void DeliveryContract::setMovement( DeliveryMovement movement )
    {
        if ( isLoaded() )
            _movement = movement;
    }

    void DeliveryContract::advance( GameSeconds elapsed )
    {
        const float32 seconds    = elapsed.count();
        const bool    bTimeValid = MathUtil::isFinite( seconds ) && seconds > 0.0f;
        const bool    bMoving    = isLoaded() && _movement != DeliveryMovement::Stop && _condition > 0.0f;
        if ( bTimeValid == false || bMoving == false )
            return;
        const float32 speed = _movement == DeliveryMovement::Run ? _carrier._runSpeed : _carrier._walkSpeed;
        const float32 moved = MathUtil::min( speed * seconds, _job._distance - _travelled );
        if ( moved <= 0.0f )
            return;
        _travelled += moved;
        if ( _movement == DeliveryMovement::Run )
            damage( moved * _carrier._runImpact );
    }

    float32 DeliveryContract::getProgress() const
    {
        if ( isActive() == false )
            return 0.0f;
        return _travelled >= _job._distance ? 1.0f : _travelled / _job._distance;
    }

    void DeliveryContract::advanceDay()
    {
        if ( isActive() && _daysLeft >= 0 )
            --_daysLeft; // -1 이면 기한이 지난 것이다
    }

    DeliveryResult DeliveryContract::complete( const hashed_string& place, Wallet& wallet, int64& outPaid )
    {
        outPaid = 0;
        if ( isActive() == false )
            return DeliveryResult::NoContract;
        if ( _job._destination != place )
            return DeliveryResult::NotHere;
        const bool bStillCarrying = _daysLeft >= 0 && _condition > 0.0f && getProgress() < 1.0f;
        if ( bStillCarrying )
            return DeliveryResult::InTransit;
        _bActive = SW_FALSE;
        if ( _daysLeft < 0 )
            return DeliveryResult::Expired;
        if ( _condition <= 0.0f )
            return DeliveryResult::Destroyed;
        outPaid = static_cast<int64>( static_cast<float64>( _job._reward ) * static_cast<float64>( _condition ) );
        if ( outPaid > 0 && wallet.add( _job._currency, outPaid ) == false )
            outPaid = 0;
        return DeliveryResult::Ok;
    }

    void DeliveryContract::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.value( _bActive );
        io.value( _condition );
        io.value( _daysLeft );
        io.value( _job._destination );
        io.value( _job._currency );
        io.value( _job._reward );
        io.value( _job._daysLimit );
        io.value( _job._fragility );
        io.value( _job._distance );
        io.value( _carrier._name );
        io.value( _carrier._walkSpeed );
        io.value( _carrier._runSpeed );
        io.value( _carrier._runImpact );
        io.value( _travelled );
        io.enumValue( _movement, DeliveryMovement::Run );
        const bool bCargoValid = MathUtil::isFinite( _condition ) && 0.0f <= _condition && _condition <= 1.0f && 0 <= _job._reward && MathUtil::isFinite( _job._fragility );
        const bool bRouteValid = MathUtil::isFinite( _job._distance ) && 0.0f <= _travelled && _travelled <= _job._distance;
        const bool bSpeedValid = MathUtil::isFinite( _carrier._walkSpeed ) && MathUtil::isFinite( _carrier._runSpeed ) && MathUtil::isFinite( _carrier._runImpact );
        (void)io.check( bCargoValid && bRouteValid && bSpeedValid );
    }
} // namespace sw
