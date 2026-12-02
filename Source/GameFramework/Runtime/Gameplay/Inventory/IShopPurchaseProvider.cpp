#include "pch.h"

#include "GameFramework/Runtime/Gameplay/Inventory/IShopPurchaseProvider.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Gameplay/Inventory/Inventory.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ShopCatalog.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct ShopPurchaseInternal
        {
            /** @brief 가게 결과를 구매 상태로 옮깁니다. */
            static ShopPurchaseStatus toStatus( ShopResult result )
            {
                // 줄 순서는 `ShopResult` 열거자 순서다. 열거자를 더하면 항목 수가 어긋나 컴파일이 멈춘다.
                static constexpr auto kArrStatus = makeKeyedEnumTable<ShopResult, ShopPurchaseStatus>( {
                    {            ShopResult::Ok,      ShopPurchaseStatus::Succeeded},
                    // Ok
                    {   ShopResult::UnknownShop,       ShopPurchaseStatus::Rejected},
                    // UnknownShop
                    {   ShopResult::UnknownItem,       ShopPurchaseStatus::Rejected},
                    // UnknownItem
                    {  ShopResult::InvalidCount,       ShopPurchaseStatus::Rejected},
                    // InvalidCount
                    {        ShopResult::Locked,       ShopPurchaseStatus::Rejected},
                    // Locked
                    {    ShopResult::OutOfStock,     ShopPurchaseStatus::OutOfStock},
                    // OutOfStock
                    {ShopResult::NotEnoughMoney, ShopPurchaseStatus::NotEnoughMoney},
                    // NotEnoughMoney
                    {        ShopResult::NoRoom,         ShopPurchaseStatus::NoRoom},
                    // NoRoom
                    {       ShopResult::Refused,       ShopPurchaseStatus::Rejected},
                    // Refused
                    {      ShopResult::NotOwned,       ShopPurchaseStatus::Rejected},
                } ); // NotOwned
                return kArrStatus[result];
            }
        };
    } // namespace

    bool ShopOffer::computeTotal( int32 count, int64& outTotal ) const
    {
        if ( count < 1 || count > _maxCount || _unitPrice < 0 )
            return false;
        if ( _unitPrice > std::numeric_limits<int64>::max() / static_cast<int64>( count ) )
            return false;
        outTotal = _unitPrice * static_cast<int64>( count );
        return true;
    }

    LocalShopPurchaseProvider::LocalShopPurchaseProvider( const ShopCatalog& shops, const ItemCatalog& items, ShopManager& shop, Wallet& wallet, Inventory& inventory, const hashed_string& shopID,
                                                          GameObject& commandTarget )
        : _commandTarget{ commandTarget }
        , _shops{ shops }
        , _items{ items }
        , _shop{ shop }
        , _wallet{ wallet }
        , _inventory{ inventory }
        , _shopID{ shopID }
        , _purchaseCount{ 0 }
    {
    }

    void LocalShopPurchaseProvider::collectOffers( vector<ShopOffer>& outListOffer ) const
    {
        outListOffer.clear();
        const ShopDef* pShop = _shops.find( _shopID );
        if ( pShop == nullptr )
            return;
        const hashed_string currency = _shop.getCurrency( _shopID );
        for ( const ShopStockDef& stock : pShop->_listStock )
        {
            const hashed_string&  itemID = stock._itemID.key();
            const ItemDef*        pItem  = _items.find( itemID );
            const optional<int32> price  = _shop.computeBuyPrice( _shopID, itemID );
            if ( pItem == nullptr || price.has_value() == false || _shop.isUnlocked( stock ) == false )
                continue; // 잠긴 진열은 보이지 않는다(가게 규칙과 같은 판정)
            ShopOffer offer{};
            offer._offerID     = itemID.c_str();
            offer._displayName = pItem->_name.empty() ? string( itemID.c_str() ) : pItem->_name;
            offer._currency    = currency;
            offer._unitPrice   = *price;
            offer._maxCount    = MathUtil::max( _items.getMaxStack( itemID ), 1 );
            offer._stock       = _shop.getStockCount( _shopID, itemID );
            outListOffer.push_back( std::move( offer ) );
        }
    }

    int64 LocalShopPurchaseProvider::getBalance( const hashed_string& currency ) const
    {
        return _wallet.getBalance( currency );
    }

    uint32 LocalShopPurchaseProvider::getRevision() const
    {
        return _wallet.getRevision() + _inventory.getRevision() + _purchaseCount;
    }

    void LocalShopPurchaseProvider::beginPurchase( const ShopOffer& offer, int32 count, const ShopPurchaseDelegate& onFinished )
    {
        ShopPurchaseReceipt receipt{};
        receipt._offerID        = offer._offerID;
        receipt._count          = count;
        int64     expectedTotal = 0;
        BitWriter command;
        writePurchase( command, offer._offerID, count );
        // 재생 중 거절 · 기록은 명령 입구가 한다(언리얼 데모 재생은 관전자의 서버 RPC 를 버리고, 녹화는 서버가 적용한 결과를 싣는다).
        if ( offer.computeTotal( count, expectedTotal ) == false || ControlSystem::acceptCommand( _commandTarget, command ) == false )
        {
            receipt._status = ShopPurchaseStatus::Rejected;
        }
        else
        {
            int64            paid   = 0;
            const ShopResult result = _shop.buy( _shopID, hashed_string( offer._offerID ), count, _wallet, _inventory, &paid );
            receipt._status         = ShopPurchaseInternal::toStatus( result );
            receipt._paid           = result == ShopResult::Ok ? paid : 0;
            ++_purchaseCount;
        }
        if ( onFinished.isBound() )
            onFinished( receipt );
    }

    void LocalShopPurchaseProvider::writePurchase( BitWriter& writer, string_view offerID, int32 count )
    {
        writer.writeBlob( reinterpret_cast<const uint8*>( offerID.data() ), static_cast<int32>( offerID.size() ) );
        writer.writeVarInt( count );
    }

    bool LocalShopPurchaseProvider::readPurchase( BitReader& reader, hashed_string& outOfferID, int32& outCount )
    {
        constexpr int32 kMaxOfferIDBytes = 64;
        vector<uint8>   offerID;
        const bool      bRead = reader.readBlob( offerID, kMaxOfferIDBytes );
        const int32     count = reader.readVarInt<int32>();
        if ( bRead == false || reader.hasOverflowed() )
            return false;
        outOfferID = hashed_string( string_view( reinterpret_cast<const utf8*>( offerID.data() ), offerID.size() ) );
        outCount   = count;
        return true;
    }
} // namespace sw
