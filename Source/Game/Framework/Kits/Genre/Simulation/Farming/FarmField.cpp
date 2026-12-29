#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmField.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/GridTopologyIO.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/CropCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include <limits>

namespace sw
{
    namespace
    {
        constexpr uint32 kFarmFieldFlagMask = 15u; ///< 밭 칸 깃발 네 비트
    } // namespace

    FarmField::FarmField( int32 width, int32 height, const CropCatalog& catalog )
        : _listTile{}
        , _pCatalog{ &catalog }
        , _topology{ width, height } // 음수는 0 타일로 처리한다(GridTopology 생성자)
        , _land{}
    {
        _listTile.resize( static_cast<size_t>( _topology.getCellCount() ) );
    }

    bool FarmField::claimLand( LandRegistry& land, const int2& origin )
    {
        return _land.tryClaimAll( land, origin, hashed_string( "Farming" ), _topology._width, _topology._height, LandTraversal::Walkable );
    }

    void FarmField::serializeState( StateIO& io )
    {
        // 밭 크기는 설정이 정한다 — 저장된 크기로 읽어 같은 좌표에 옮기고, 줄어 밖에 남은 밭이 있으면 거절한다(감사 A-6). 칸마다 이름(4) + 자람(4) + 깃발(1) + 거른 날(1)
        const GridTopology savedTopology = GridTopologyIO::serializeSize( io, _topology );
        GridTopologyIO::serializeCells( io, _topology, savedTopology, _listTile, kTileStateMinBytes, [this]( StateIO& tileIO, FarmTile& tile )
        { serializeTile( tileIO, tile ); },
                                        []( const FarmTile& tile )
        { return tile.hasCrop() == false && tile._bTilled == SW_FALSE; } );
    }

    void FarmField::serializeSection( StateIO& io, optional<FarmField>& inoutField, int32 width, int32 height, const CropCatalog& catalog )
    {
        io.section( kStateFormat, [&]( StateIO& bodyIO )
        {
            if ( bodyIO.isWriting() )
            {
                if ( bodyIO.validate( inoutField.has_value() ) )
                    bodyIO.value( *inoutField );
                return;
            }
            FarmField read{ width, height, catalog };
            bodyIO.value( read );
            if ( bodyIO.isOk() )
            {
                if ( inoutField.has_value() )
                    read._land = inoutField->_land; // 빌린 땅은 저장 상태가 아니라 열린 밭의 몫이라 읽은 밭이 이어 받는다
                inoutField = std::move( read );     // 읽다 어긋나면 열린 밭을 그대로 둔다
            }
        } );
    }

    void FarmField::serializeTile( StateIO& io, FarmTile& tile ) const
    {
        if ( io.isReading() )
            tile = FarmTile{};
        io.value( tile._cropID );
        io.value( tile._growth );
        uint8 flags = static_cast<uint8>( ( tile._bTilled != SW_FALSE ? 1u : 0u ) | ( tile._bWatered != SW_FALSE ? 2u : 0u ) |
                                          ( tile._bReady != SW_FALSE ? 4u : 0u ) | ( tile._bWithered != SW_FALSE ? 8u : 0u ) );
        io.value( flags );
        io.value( tile._dryDays );
        if ( io.validate( flags <= kFarmFieldFlagMask && 0 <= tile._growth ) == false )
            return;
        if ( io.isReading() )
        {
            tile._bTilled   = ( flags & 1u ) != 0 ? SW_TRUE : SW_FALSE;
            tile._bWatered  = ( flags & 2u ) != 0 ? SW_TRUE : SW_FALSE;
            tile._bReady    = ( flags & 4u ) != 0 ? SW_TRUE : SW_FALSE;
            tile._bWithered = ( flags & 8u ) != 0 ? SW_TRUE : SW_FALSE;
            if ( io.validate( isTileValid( tile ) ) == false )
                return;
        }
    }

    bool FarmField::isTileValid( const FarmTile& tile ) const
    {
        // 물은 간 땅에만 준다(비도 같다).
        if ( tile._bWatered == SW_TRUE && tile._bTilled == SW_FALSE )
            return false;
        if ( tile.hasCrop() == false )
        {
            const bool bNoMarks = tile._bReady == SW_FALSE && tile._bWithered == SW_FALSE;
            return bNoMarks && tile._growth == 0 && tile._dryDays == 0;
        }
        // 모르는 작물은 `advanceDay` 가 건너뛰고 `harvest` 가 거절해 타일이 영영 막힌다. 다 자란 표시는 자란 날로 번다.
        const CropDef* pCrop       = findCropDef( tile );
        const bool     bTilledCrop = pCrop != nullptr && tile._bTilled != SW_FALSE;
        if ( bTilledCrop == false || tile._growth > pCrop->_growthDays )
            return false;
        return tile._bReady == SW_FALSE || ( tile._bWithered == SW_FALSE && tile._growth >= pCrop->_growthDays );
    }

    FarmActionResult FarmField::till( int32 x, int32 y )
    {
        FarmTile* pTile = findTileMutable( x, y );
        if ( pTile == nullptr )
            return FarmActionResult::OutOfBounds;
        if ( pTile->hasCrop() )
            return FarmActionResult::Occupied;
        if ( pTile->_bTilled == SW_TRUE )
            return FarmActionResult::AlreadyTilled;
        pTile->_bTilled = SW_TRUE;
        return FarmActionResult::Done;
    }

    FarmActionResult FarmField::water( int32 x, int32 y )
    {
        FarmTile* pTile = findTileMutable( x, y );
        if ( pTile == nullptr )
            return FarmActionResult::OutOfBounds;
        if ( pTile->_bTilled == SW_FALSE )
            return FarmActionResult::NotTilled;
        if ( pTile->_bWatered == SW_TRUE )
            return FarmActionResult::AlreadyWatered;
        pTile->_bWatered = SW_TRUE;
        return FarmActionResult::Done;
    }

    void FarmField::waterAround( const int2& cell )
    {
        (void)water( cell._x - 1, cell._y ); // 밖 · 갈지 않은 칸 · 이미 젖은 칸은 그대로다
        (void)water( cell._x + 1, cell._y );
        (void)water( cell._x, cell._y - 1 );
        (void)water( cell._x, cell._y + 1 );
    }

    FarmActionResult FarmField::plant( int32 x, int32 y, const hashed_string& seedItem, const hashed_string& season )
    {
        FarmTile* pTile = findTileMutable( x, y );
        if ( pTile == nullptr )
            return FarmActionResult::OutOfBounds;
        if ( pTile->_bTilled == SW_FALSE )
            return FarmActionResult::NotTilled;
        if ( pTile->hasCrop() )
            return FarmActionResult::Occupied;
        const CropDef* pCrop = _pCatalog->findCropBySeed( seedItem );
        if ( pCrop == nullptr )
            return FarmActionResult::UnknownSeed;
        if ( pCrop->canGrowIn( season ) == false )
            return FarmActionResult::OutOfSeason;

        pTile->_cropID    = pCrop->_id;
        pTile->_growth    = 0;
        pTile->_bReady    = SW_FALSE;
        pTile->_bWithered = SW_FALSE;
        return FarmActionResult::Done;
    }

    FarmActionResult FarmField::harvest( int32 x, int32 y, hashed_string& outProduceItem, int32& outCount, const Inventory* pBag )
    {
        outProduceItem  = hashed_string{};
        outCount        = 0;
        FarmTile* pTile = findTileMutable( x, y );
        if ( pTile == nullptr )
            return FarmActionResult::OutOfBounds;
        if ( pTile->hasCrop() == false )
            return FarmActionResult::NoCrop;

        // 시든 작물은 치우기만 한다.
        if ( pTile->_bWithered == SW_TRUE )
        {
            pTile->clearCrop();
            return FarmActionResult::Done;
        }
        if ( pTile->_bReady == SW_FALSE )
            return FarmActionResult::NotReady;

        const CropDef* pCrop = findCropDef( *pTile );
        if ( pCrop == nullptr )
            return FarmActionResult::UnknownSeed;
        if ( pBag != nullptr && pBag->hasRoomFor( pCrop->_produceItem, pCrop->_harvestCount, _pCatalog->findHarvestQuality( pTile->_dryDays ) ) == false )
            return FarmActionResult::BagFull;
        outProduceItem = pCrop->_produceItem;
        outCount       = pCrop->_harvestCount;

        if ( pCrop->_regrowDays > 0 )
        {
            // 다시 자라는 작물은 남는다. `_regrowDays` 만큼 다시 물을 받아 자라면 또 거둘 수 있다.
            pTile->_growth  = MathUtil::max( 0, pCrop->_growthDays - pCrop->_regrowDays );
            pTile->_bReady  = SW_FALSE;
            pTile->_dryDays = 0; // 다음 열매의 품질은 다시 자라는 동안만 본다
        }
        else
        {
            pTile->clearCrop();
        }
        return FarmActionResult::Done;
    }

    int32 FarmField::computeHarvestQuality( int32 x, int32 y ) const
    {
        const FarmTile* pTile = findTile( x, y );
        return pTile != nullptr && pTile->_bReady == SW_TRUE ? _pCatalog->findHarvestQuality( pTile->_dryDays ) : 0;
    }

    void FarmField::advanceDay( const hashed_string& newSeason, bool bRain )
    {
        for ( FarmTile& tile : _listTile )
        {
            const CropDef* pCrop = tile.hasCrop() ? findCropDef( tile ) : nullptr;
            if ( pCrop != nullptr && tile._bWithered == SW_FALSE )
            {
                // 1) 자람: 어제 물을 받았으면 하루 자란다. 받지 못한 날은 수확 품질을 깎는 거른 날로 센다.
                if ( tile._bReady == SW_FALSE && tile._bWatered == SW_TRUE )
                {
                    ++tile._growth;
                    if ( tile._growth >= pCrop->_growthDays )
                        tile._bReady = SW_TRUE;
                }
                else if ( tile._bReady == SW_FALSE && tile._dryDays < FarmTile::kMaxDryDays )
                {
                    ++tile._dryDays;
                }
                // 2) 시듦: 새 계절에 자라지 않으면 시든다(다 자란 것도 마찬가지이다).
                if ( pCrop->canGrowIn( newSeason ) == false )
                {
                    tile._bWithered = SW_TRUE;
                    tile._bReady    = SW_FALSE;
                }
            }
            // 3) 물은 마르고, 비 오는 날은 갈아 둔 타일이 젖은 채 시작한다.
            tile._bWatered = ( bRain && tile._bTilled == SW_TRUE ) ? SW_TRUE : SW_FALSE;
        }
    }

    const FarmTile* FarmField::findTile( int32 x, int32 y ) const
    {
        const optional<size_t> tileIndex = _topology.findOffset( x, y );
        return tileIndex.has_value() ? &_listTile[*tileIndex] : nullptr;
    }

    uint32 FarmField::getTilledCount() const
    {
        return static_cast<uint32>( VectorUtil::countBy<&FarmTile::_bTilled>( _listTile, SW_TRUE ) );
    }

    uint32 FarmField::getWateredCount() const
    {
        return static_cast<uint32>( VectorUtil::countBy<&FarmTile::_bWatered>( _listTile, SW_TRUE ) );
    }

    uint32 FarmField::getCropCount() const
    {
        return static_cast<uint32>( VectorUtil::countBy<&FarmTile::hasCrop>( _listTile, true ) );
    }

    uint32 FarmField::getReadyCount() const
    {
        return static_cast<uint32>( VectorUtil::countBy<&FarmTile::_bReady>( _listTile, SW_TRUE ) );
    }

    float32 FarmField::computeGrowthRatio( int32 x, int32 y ) const
    {
        const FarmTile* pTile = findTile( x, y );
        const CropDef*  pCrop = pTile != nullptr && pTile->hasCrop() ? findCropDef( *pTile ) : nullptr;
        if ( pCrop == nullptr )
            return 0.0f;
        if ( pTile->_bReady == SW_TRUE )
            return 1.0f;
        return MathUtil::clamp( static_cast<float32>( pTile->_growth ) / static_cast<float32>( MathUtil::max( 1, pCrop->_growthDays ) ), 0.0f, 1.0f );
    }

    FarmTile* FarmField::findTileMutable( int32 x, int32 y )
    {
        return const_cast<FarmTile*>( findTile( x, y ) );
    }

    const CropDef* FarmField::findCropDef( const FarmTile& tile ) const
    {
        return _pCatalog->findCrop( tile._cropID );
    }

    void FarmShippingBin::serializeState( StateIO& io )
    {
        vector<InventorySlot>  listRead;
        vector<InventorySlot>& listPiece = io.isWriting() ? _listPiece : listRead;
        io.list( listPiece, Inventory::kSlotStateMinBytes, [&io]( InventorySlot& piece )
        {
            Inventory::serializeSlot( io, piece );
            (void)io.validate( piece.isEmpty() == false ); // 빈 조각은 넣지 않는다 — 실려 있으면 깨진 바이트다
        } );
        if ( io.isReading() && io.isOk() )
            _listPiece = std::move( listRead ); // 읽다 어긋나면 든 것을 그대로 둔다
    }

    bool FarmShippingBin::shipItem( Inventory& inoutBag, const hashed_string& itemID, int32 count )
    {
        // 조각으로 꺼내 품질째 넣는다(`consumeItem` 은 조각을 버린다)
        return count > 0 && inoutBag.takeItem( itemID, count, _listPiece );
    }

    void FarmShippingBin::addItem( const hashed_string& itemID, int32 count, int32 quality )
    {
        const bool bNothingToAdd = itemID.empty() || count <= 0;
        if ( bNothingToAdd || quality < 0 )
            return;
        InventorySlot piece;
        piece._itemID  = itemID;
        piece._count   = count;
        piece._quality = quality;
        _listPiece.push_back( std::move( piece ) );
    }

    int32 FarmShippingBin::getShippedItemCount() const
    {
        int64 total = 0; // 조각마다는 int32 안이어도 합은 넘칠 수 있다
        for ( const InventorySlot& piece : _listPiece )
        {
            total += piece._count;
        }
        return static_cast<int32>( MathUtil::min<int64>( total, std::numeric_limits<int32>::max() ) );
    }

    int64 FarmShippingBin::settleShipping( const CropCatalog& catalog, Wallet& inoutWallet, const ItemCatalog* pGoods )
    {
        // 개수는 상태 바이트에서 int32 상한까지 온다 — 값은 지갑과 같은 64 비트로 더한다. 품질 배율은 정수 백분율이라 한 개 값이 정확하다(내림).
        int64 earned = 0;
        for ( const InventorySlot& piece : _listPiece )
        {
            const ItemDef* pGood   = pGoods != nullptr ? pGoods->find( piece._itemID ) : nullptr;
            const int32    price   = pGood != nullptr ? pGood->_value : catalog.findSellPrice( piece._itemID );
            const int32    quality = pGood != nullptr ? pGood->computeQuality( piece._quality ) : piece._quality;
            earned += static_cast<int64>( price ) * catalog.findSellPercent( quality ) / constant::ratio::kPercent<int64> * piece._count;
        }
        _listPiece.clear();
        if ( 0 < earned )
            inoutWallet.add( catalog.getCurrency(), earned );
        return earned;
    }
} // namespace sw
