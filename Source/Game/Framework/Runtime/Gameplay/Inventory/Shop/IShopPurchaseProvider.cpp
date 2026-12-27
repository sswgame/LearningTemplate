#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/IShopPurchaseProvider.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct IShopPurchaseProviderInternal
        {
            /** @brief 가게 결과를 구매 상태로 옮깁니다. */
            static ShopPurchaseStatus toStatus( ShopResult result )
            {
                // 줄 순서는 `ShopResult` 열거자 순서다. 열거자를 더하면 항목 수가 어긋나 컴파일이 멈춘다.
                static constexpr auto kArrStatus = EnumArray<ShopResult, ShopPurchaseStatus>::makeKeyed( {
                    {             ShopResult::Ok,      ShopPurchaseStatus::Succeeded},
                    // Ok
                    {    ShopResult::UnknownShop,       ShopPurchaseStatus::Rejected},
                    // UnknownShop
                    {    ShopResult::UnknownItem,       ShopPurchaseStatus::Rejected},
                    // UnknownItem
                    {   ShopResult::InvalidCount,       ShopPurchaseStatus::Rejected},
                    // InvalidCount
                    {         ShopResult::Locked,       ShopPurchaseStatus::Rejected},
                    // Locked
                    {     ShopResult::OutOfStock,     ShopPurchaseStatus::OutOfStock},
                    // OutOfStock
                    { ShopResult::NotEnoughMoney, ShopPurchaseStatus::NotEnoughMoney},
                    // NotEnoughMoney
                    {         ShopResult::NoRoom,         ShopPurchaseStatus::NoRoom},
                    // NoRoom
                    {        ShopResult::Refused,       ShopPurchaseStatus::Rejected},
                    // Refused
                    {       ShopResult::NotOwned,       ShopPurchaseStatus::Rejected},
                    // NotOwned
                    {     ShopResult::WalletFull,       ShopPurchaseStatus::Rejected},
                    // WalletFull
                    {   ShopResult::NotOnDisplay,     ShopPurchaseStatus::OutOfStock},
                    // NotOnDisplay
                    {ShopResult::MissingMaterial, ShopPurchaseStatus::NotEnoughMoney},
                } ); // MissingMaterial
                return kArrStatus[result];
            }
        };
    } // namespace

    bool ShopOffer::tryComputeTotal( int32 count, int64& outTotal ) const
    {
        const bool bCountInRange = 1 <= count && count <= _maxCount;
        if ( bCountInRange == false || _unitPrice < 0 )
            return false;
        if ( _unitPrice > std::numeric_limits<int64>::max() / static_cast<int64>( count ) )
            return false;
        outTotal = _unitPrice * static_cast<int64>( count );
        return true;
    }

    void IShopPurchaseProvider::beginPurchase( const ShopOffer& offer, int32 count, const ShopPurchaseDelegate& onFinished )
    {
        if ( ReplaySubsystem::isPlayingInGame() == false )
        {
            startPurchase( offer, count, onFinished );
            return;
        }
        SW_LOG_INFO_ID( "ShopPurchase.ReadOnlyDuringReplay", "Shop: '%#' was not bought - purchases are refused while a replay plays", offer._offerID.c_str() );
        ShopPurchaseReceipt refused{};
        refused._offerID = offer._offerID;
        refused._count   = count;
        refused._status  = ShopPurchaseStatus::Rejected;
        if ( onFinished.isBound() )
            onFinished( refused );
    }

    LocalShopPurchaseProvider::LocalShopPurchaseProvider( const ShopCatalog& shops, const ItemCatalog& items, ShopManager& shop, Wallet& wallet, CharacterEquipmentComponent& character,
                                                          const hashed_string& shopID, GameObject& commandTarget )
        : _commandTarget{ commandTarget }
        , _shops{ shops }
        , _items{ items }
        , _shop{ shop }
        , _wallet{ wallet }
        , _character{ character }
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
            const hashed_string&  itemID   = stock._itemID.key();
            const ItemDef*        pItem    = _items.find( itemID );
            const optional<int32> price    = _shop.computeBuyPrice( _shopID, itemID );
            const bool            bPriced  = pItem != nullptr && price.has_value();
            const bool            bOffered = bPriced && _shop.isUnlocked( stock );
            if ( bOffered == false || _shop.isOnDisplay( _shopID, itemID ) == false )
                continue; // 잠긴 · 이번 회차에 빠진 진열은 보이지 않는다(가게 규칙과 같은 판정)
            if ( stock._cost.isEmpty() == false )
                continue; // 화면에 재료 값을 보일 칸이 없다 — 모르는 재료를 내게 하지 않게 뺀다(재료 지불은 `ShopManager::buyCart`)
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
        const CharacterEquipmentComponent* const pCharacter = _character.get();
        return _wallet.getRevision() + ( pCharacter != nullptr && pCharacter->isStarted() ? pCharacter->requireBag().getRevision() : 0 ) + _purchaseCount;
    }

    void LocalShopPurchaseProvider::startPurchase( const ShopOffer& offer, int32 count, const ShopPurchaseDelegate& onFinished )
    {
        ShopPurchaseReceipt receipt{};
        receipt._offerID                    = offer._offerID;
        receipt._count                      = count;
        int64                        total  = 0;
        CharacterEquipmentComponent* pOwner = _character.get();
        InventoryCommand             command{};
        command._kind   = InventoryCommandKind::Buy;
        command._itemID = hashed_string( offer._offerID );
        command._count  = count;
        BitWriter bytes;
        // 기록은 명령 입구가 한다(언리얼 데모 녹화는 서버가 적용한 결과를 싣는다). 가방은 입구가 준 증표로만 빌린다.
        receipt._status                  = ShopPurchaseStatus::Rejected;
        const bool           bOwnerReady = pOwner != nullptr && pOwner->isStarted();
        const bool           bPriced     = offer.tryComputeTotal( count, total ) && bOwnerReady;
        const ItemDef* const pDef        = bOwnerReady ? pOwner->requireBag().getCatalog().find( command._itemID ) : nullptr;
        const bool           bBlocked    = pDef != nullptr && ContentRatingSubsystem::isAllowed( pDef->_contentRule ) == false;
        if ( bBlocked )
        {
            receipt._status = ShopPurchaseStatus::AgeRestricted;
        }
        else if ( bPriced && command.write( bytes ) )
        {
            (void)ControlSystem::acceptCommand( _commandTarget, bytes, [this, pOwner, &command, &receipt]( const AcceptedGameCommand& accepted )
            {
                Inventory* const pBag = pOwner->getMutableBag( accepted );
                if ( pBag == nullptr )
                    return;
                int64            paid   = 0;
                const ShopResult result = _shop.buy( _shopID, command._itemID, command._count, _wallet, *pBag, &paid );
                receipt._status         = IShopPurchaseProviderInternal::toStatus( result );
                receipt._paid           = result == ShopResult::Ok ? paid : 0;
                ++_purchaseCount;
            } );
        }
        if ( onFinished.isBound() )
            onFinished( receipt );
    }
} // namespace sw
