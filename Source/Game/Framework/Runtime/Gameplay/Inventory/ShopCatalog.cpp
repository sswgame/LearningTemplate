#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/ShopCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

#include "Foundation/Reflection/TypeFqn.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct ShopInternal
        {
            /** 값 × 배율 × 시세가 int32 를 넘거나 NaN 이면 정수 변환이 정의되지 않은 동작이라, 변환 전에 [0, int32 최댓값] 으로 묶는다. */
            static int32 roundPrice( float32 value )
            {
                if ( MathUtil::isFinite( value ) == false || value <= 0.0f )
                    return 0;
                const float64 clamped = MathUtil::min<float64>( value, std::numeric_limits<int32>::max() );
                return static_cast<int32>( MathUtil::roundToInt<int64>( clamped ) );
            }

            static optional<int32> findSaturationIndex( const ShopState& runtime, const hashed_string& itemID )
            {
                return VectorUtil::findIndex<int32>( runtime._listSaturatedItem, itemID );
            }

            /** 판 돈 @p total(0 이상)을 더하면 넘친다. 조각을 꺼내기 전에 봐야 지갑이 거절해도 물건만 사라지지 않는다. */
            static bool isWalletFull( const Wallet& wallet, const hashed_string& currency, int64 total )
            {
                return wallet.getBalance( currency ) > MathUtil::kMaxInt64 - total;
            }

            static int32 countPieces( const vector<InventorySlot>& listPiece )
            {
                int32 count = 0;
                for ( const InventorySlot& piece : listPiece )
                {
                    count += piece._count;
                }
                return count;
            }
        };
    } // namespace

    namespace
    {
        struct ShopStateInternal
        {
            static constexpr uint32 kShopMinBytes      = 32; ///< 가게 하나 — 이름(4) + 개수 네 개(16) + 배율 두 개(8) + 날짜(4) 이상
            static constexpr uint32 kSaturatedMinBytes = 8;  ///< 시세가 떨어진 아이템 하나 — 이름(4) + 시세(4)
        };

        struct WalletInternal
        {
            static void finishRead( void* pValuePointer ) { static_cast<Wallet*>( pValuePointer )->finishStateRead(); }
        };
    } // namespace

    // 지갑을 칸으로 든 형식(키트 · 샘플)의 상태 읽기도 같은 뒤처리를 받게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::Wallet, Wallet, &WalletInternal::finishRead );
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // Wallet
    // ------------------------------------------------------------------------------
    hashed_string Wallet::getDefaultCurrency()
    {
        return hashed_string( "Gold" );
    }

    bool Wallet::add( const hashed_string& currency, int64 amount )
    {
        if ( amount <= 0 || currency.empty() )
            return false;
        WalletBalance& balance = getOrCreateBalance( currency );
        if ( balance._amount > MathUtil::kMaxInt64 - amount ) // int64 넘침은 정의되지 않은 동작이다 — 잔액을 바꾸지 않고 알린다
        {
            SW_LOG_ERROR_ID( "Wallet.BalanceOverflow", "wallet refused to add %# %# - the balance %# would overflow", amount, currency.c_str(), balance._amount );
            return false;
        }
        balance._amount += amount;
        ++_revision;
        _eventBuffer.push( WalletEvent{ currency, amount, balance._amount } );
        return true;
    }

    bool Wallet::trySpend( const hashed_string& currency, int64 amount )
    {
        if ( amount < 0 || currency.empty() )
            return false;
        if ( amount == 0 )
            return true;
        if ( canAfford( currency, amount ) == false )
            return false;
        WalletBalance& balance = getOrCreateBalance( currency );
        balance._amount -= amount;
        ++_revision;
        _eventBuffer.push( WalletEvent{ currency, -amount, balance._amount } );
        return true;
    }

    bool Wallet::charge( const hashed_string& currency, int64 amount )
    {
        if ( amount <= 0 || currency.empty() )
            return false;
        WalletBalance& balance = getOrCreateBalance( currency );
        if ( balance._amount < MathUtil::kMinInt64 + amount )
        {
            SW_LOG_ERROR_ID( "Wallet.BalanceOverflow", "wallet refused to charge %# %# - the balance %# would overflow", amount, currency.c_str(), balance._amount );
            return false;
        }
        balance._amount -= amount;
        ++_revision;
        _eventBuffer.push( WalletEvent{ currency, -amount, balance._amount } );
        return true;
    }

    void Wallet::setBalance( const hashed_string& currency, int64 amount )
    {
        if ( currency.empty() )
            return;
        getOrCreateBalance( currency )._amount = MathUtil::max<int64>( 0, amount );
        ++_revision;
    }

    void Wallet::clear()
    {
        _listBalance.clear();
        _eventBuffer.clear();
        ++_revision;
    }

    void Wallet::pollEvents( vector<WalletEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void Wallet::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void Wallet::validateRead( ValidationContext& context ) const
    {
        for ( size_t index = 0; index < _listBalance.size(); ++index )
        {
            const WalletBalance& balance = _listBalance[index];
            if ( balance._currency.empty() )
                context.addError( "wallet holds a currency without a name" );
            // 잔액을 읽고 바꾸는 길은 같은 이름의 첫 칸만 본다 — 뒤 칸은 화면 · 세이브에만 남는 둘째 잔액이 된다.
            for ( size_t other = index + 1; other < _listBalance.size(); ++other )
            {
                if ( _listBalance[other]._currency == balance._currency )
                    context.addError( "wallet holds the same currency twice" );
            }
        }
    }

    void Wallet::finishStateRead()
    {
        _eventBuffer.clear();
        ++_revision;
    }

    int64 Wallet::getBalance( const hashed_string& currency ) const
    {
        for ( const WalletBalance& balance : _listBalance )
        {
            if ( balance._currency == currency )
                return balance._amount;
        }
        return 0;
    }

    WalletBalance& Wallet::getOrCreateBalance( const hashed_string& currency )
    {
        for ( WalletBalance& balance : _listBalance )
        {
            if ( balance._currency == currency )
                return balance;
        }
        _listBalance.push_back( WalletBalance{ currency, 0 } );
        return _listBalance.back();
    }

    // ------------------------------------------------------------------------------
    // ShopDef / ShopCatalog
    // ------------------------------------------------------------------------------
    const ShopStockDef* ShopDef::findStock( const hashed_string& itemID ) const
    {
        return VectorUtil::findBy<&ShopStockDef::_itemID>( _listStock, CatalogKey<ItemDef>{ itemID } );
    }

    bool ShopDef::isRefusedCategory( const hashed_string& category ) const
    {
        return category.empty() == false && VectorUtil::contains( _listRefusedCategory, category );
    }

    XMLElementReadResult ShopCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<ShopCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ShopCatalog::loadShop>( "Shop" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        return result;
    }

    bool ShopCatalog::loadShop( const XMLNode& node, ValidationContext& context )
    {
        // 적지 않은 칸은 ShopDef 의 초기값이다. 깨진 값 · 범위 밖 값은 그 상점을 넣지 않는 오류다(자르지 않는다).
        auto [def, bValid] = XMLFields::readProperties<ShopDef>( node, context );
        if ( def._id.empty() )
            return false;
        const utf8* const pID = def._id.c_str();
        if ( def._currency.empty() )
            def._currency = Wallet::getDefaultCurrency();
        bValid = GameDataXML::readChildrenInto( node, "Stock", def._listStock, [&]( const XMLNode& stockNode ) // item 필수 · 재고 범위는 PROPERTY 가 본다
        {
            PropertyReadResult<ShopStockDef> read  = XMLFields::readProperties<ShopStockDef>( stockNode, context );
            ShopStockDef&                    stock = read._value;
            if ( read._bValid == false || stock._itemID.empty() )
            {
                context.addError( "Shop.ShopStockInvalid", "shop '%#' has a <Stock> without an item or with invalid fields", pID );
                read._bValid = false;
                return read;
            }
            read._bValid = ConditionExpr::compile( stock._requirement, context.getSourceLabel(), stock._condition, GameFlags::makeNameResolver() );
            return read;
        } ) && bValid;
        // 손님이 판 값이 산 값보다 크면 사고 되파는 것만으로 돈이 무한히 는다(감사 G-8). 읽기 끝에서 거절하고 쿠커도 같은 읽기를 돈다.
        if ( def._sellMultiplier > def._buyMultiplier )
        {
            context.addError( "Shop.SellAboveBuy", "shop '%#' pays more for an item (sellMultiplier %#) than it asks (buyMultiplier %#)", pID, def._sellMultiplier, def._buyMultiplier );
            bValid = false;
        }
        if ( bValid == false )
        {
            context.addError( "Shop.ShopInvalidFieldsSkipped", "shop '%#' has invalid fields - skipped", pID );
            return false;
        }
        return GameDataXML::addUnique( def, context, *this );
    }

    // ------------------------------------------------------------------------------
    // ShopManager
    // ------------------------------------------------------------------------------
    ShopManager::ShopManager()
        : _listRuntime{}
        , _eventBuffer{}
        , _pShopCatalog{ nullptr }
        , _pItemCatalog{ nullptr }
        , _pConditionContext{ nullptr }
    {
    }

    void ShopManager::initialize( const ShopCatalog& shopCatalog, const ItemCatalog& itemCatalog )
    {
        _pShopCatalog = &shopCatalog;
        _pItemCatalog = &itemCatalog;
        _listRuntime.clear();
        _eventBuffer.clear();
        for ( const ShopDef& shop : shopCatalog.getAll() )
        {
            ShopState runtime;
            runtime._shopID = shop._id;
            for ( const ShopStockDef& stock : shop._listStock )
            {
                runtime._listStockCount.push_back( stock._count );
            }
            _listRuntime.push_back( runtime );
        }
    }

    bool ShopManager::setPriceModifier( const hashed_string& shopID, float32 buyModifier, float32 sellModifier )
    {
        // NaN · 무한대 배율은 가격 반올림(int32 변환)을 정의되지 않은 동작으로 만든다
        const bool bBadModifier = MathUtil::isFinite( buyModifier ) == false || MathUtil::isFinite( sellModifier ) == false || buyModifier < 0.0f || sellModifier < 0.0f;
        if ( bBadModifier )
        {
            SW_LOG_ERROR_ID( "Shop.ShopStateRefusedPriceModifiers", "ShopManager: refused price modifiers %# / %# for %# - neither may be negative or non-finite", buyModifier, sellModifier, shopID.c_str() );
            return false;
        }
        ShopState* pRuntime = findRuntimeMutable( shopID );
        if ( pRuntime == nullptr )
            return false;
        pRuntime->_buyModifier  = buyModifier;
        pRuntime->_sellModifier = sellModifier;
        return true;
    }

    void ShopManager::refuseCategory( const hashed_string& shopID, const hashed_string& category )
    {
        ShopState* pRuntime            = findRuntimeMutable( shopID );
        const bool bAddRefusedCategory = pRuntime != nullptr && category.empty() == false && VectorUtil::contains( pRuntime->_listExtraRefused, category ) == false;
        if ( bAddRefusedCategory )
            pRuntime->_listExtraRefused.push_back( category );
    }

    ShopResult ShopManager::evaluateBuy( const hashed_string& shopID, const hashed_string& itemID, int32 count, const Wallet& wallet,
                                         const Inventory& inventory ) const
    {
        const ShopDef*   pShop    = _pShopCatalog != nullptr ? _pShopCatalog->find( shopID ) : nullptr;
        const ShopState* pRuntime = findRuntime( shopID );
        if ( pShop == nullptr || pRuntime == nullptr )
            return ShopResult::UnknownShop;
        const optional<int32> foundStock       = findStockIndex( *pShop, itemID );
        const bool            bUnknownShopItem = foundStock.has_value() == false || _pItemCatalog == nullptr || _pItemCatalog->find( itemID ) == nullptr;
        if ( bUnknownShopItem )
            return ShopResult::UnknownItem;
        const int32 stockIndex = *foundStock;
        if ( count <= 0 )
            return ShopResult::InvalidCount;
        const ShopStockDef& stock = pShop->_listStock[static_cast<size_t>( stockIndex )];
        if ( isUnlocked( stock ) == false )
            return ShopResult::Locked;
        const int32 stockCount = pRuntime->_listStockCount[static_cast<size_t>( stockIndex )];
        if ( ShopStockDef::isFiniteStock( stockCount ) && stockCount < count )
            return ShopResult::OutOfStock;
        const int64 total = static_cast<int64>( computeBuyPrice( shopID, itemID ).value() ) * count; // 가게 · 진열은 위에서 확인했다
        if ( wallet.canAfford( pShop->_currency, total ) == false )
            return ShopResult::NotEnoughMoney;
        if ( inventory.hasRoomFor( itemID, count ) == false )
            return ShopResult::NoRoom;
        return ShopResult::Ok;
    }

    ShopResult ShopManager::buy( const hashed_string& shopID, const hashed_string& itemID, int32 count, Wallet& wallet, Inventory& inventory, int64* pOutPaid )
    {
        const ShopResult result = evaluateBuy( shopID, itemID, count, wallet, inventory );
        if ( result != ShopResult::Ok )
            return result;
        const ShopDef* pShop      = _pShopCatalog->find( shopID );
        ShopState*     pRuntime   = findRuntimeMutable( shopID );
        const int32    stockIndex = findStockIndex( *pShop, itemID ).value(); // evaluateBuy 가 진열을 확인했다
        const int64    total      = static_cast<int64>( computeBuyPrice( shopID, itemID ).value() ) * count;
        // 넣기를 먼저 하고 돈을 쓴다. 어느 쪽이 지든 넣기 전 가방으로 되돌려 돈만 빠지는 길이 없다(`buyBack` 과 같은 차례).
        const Inventory before = inventory;
        if ( inventory.addItem( itemID, count ) != count )
        {
            inventory = before;
            return ShopResult::NoRoom;
        }
        if ( wallet.trySpend( pShop->_currency, total ) == false )
        {
            inventory = before;
            return ShopResult::NotEnoughMoney;
        }
        int32& stockCount = pRuntime->_listStockCount[static_cast<size_t>( stockIndex )];
        if ( ShopStockDef::isFiniteStock( stockCount ) )
            stockCount -= count;
        _eventBuffer.push( ShopEvent{ shopID, itemID, total, count, ShopEvent::Kind::Bought } );
        if ( pOutPaid != nullptr )
            *pOutPaid = total;
        return ShopResult::Ok;
    }

    ShopResult ShopManager::evaluateSell( const hashed_string& shopID, const hashed_string& itemID, int32 count, const Inventory& inventory ) const
    {
        const ShopDef*   pShop    = _pShopCatalog != nullptr ? _pShopCatalog->find( shopID ) : nullptr;
        const ShopState* pRuntime = findRuntime( shopID );
        if ( pShop == nullptr || pRuntime == nullptr )
            return ShopResult::UnknownShop;
        if ( _pItemCatalog == nullptr || _pItemCatalog->find( itemID ) == nullptr )
            return ShopResult::UnknownItem;
        if ( count <= 0 )
            return ShopResult::InvalidCount;
        if ( isRefused( *pShop, *pRuntime, itemID ) )
            return ShopResult::Refused;
        if ( inventory.hasItem( itemID, count ) == false )
            return ShopResult::NotOwned;
        return ShopResult::Ok;
    }

    ShopResult ShopManager::sell( const hashed_string& shopID, const hashed_string& itemID, int32 count, Wallet& wallet, Inventory& inventory, int64* pOutReceived )
    {
        const ShopResult result = evaluateSell( shopID, itemID, count, inventory );
        if ( result != ShopResult::Ok )
            return result;
        const int64 total = computeSellTotal( shopID, itemID, count );
        if ( ShopInternal::isWalletFull( wallet, getCurrency( shopID ), total ) )
            return ShopResult::WalletFull;
        vector<InventorySlot> listPiece;
        if ( inventory.takeItem( itemID, count, listPiece ) == false )
            return ShopResult::NotOwned;
        settleSale( shopID, itemID, count, total, std::move( listPiece ), wallet, pOutReceived );
        return ShopResult::Ok;
    }

    ShopResult ShopManager::sell( const hashed_string& shopID, int32 slot, int32 count, Wallet& wallet, Inventory& inventory, int64* pOutReceived )
    {
        const bool bNoSlotItem = slot < 0 || slot >= inventory.getSlotCount() || inventory.getSlot( slot ).isEmpty();
        if ( bNoSlotItem )
            return ShopResult::NotOwned;
        const hashed_string itemID = inventory.getSlot( slot )._itemID;
        const ShopResult    result = evaluateSell( shopID, itemID, count, inventory );
        if ( result != ShopResult::Ok )
            return result;
        if ( inventory.getSlot( slot )._count < count )
            return ShopResult::NotOwned;
        const int64 total = computeSellTotal( shopID, itemID, count );
        if ( ShopInternal::isWalletFull( wallet, getCurrency( shopID ), total ) )
            return ShopResult::WalletFull;
        vector<InventorySlot> listPiece;
        listPiece.push_back( inventory.takeFromSlot( slot, count ) );
        settleSale( shopID, itemID, count, total, std::move( listPiece ), wallet, pOutReceived );
        return ShopResult::Ok;
    }

    void ShopManager::settleSale( const hashed_string& shopID, const hashed_string& itemID, int32 count, int64 total, vector<InventorySlot>&& listPiece, Wallet& wallet,
                                  int64* pOutReceived )
    {
        const ShopDef* pShop    = _pShopCatalog->find( shopID );
        ShopState*     pRuntime = findRuntimeMutable( shopID );
        wallet.add( pShop->_currency, total );
        if ( pShop->_buybackLimit > 0 )
        {
            pRuntime->_listBuyback.push_back( ShopBuybackEntry{ std::move( listPiece ), itemID, total } );
            const size_t limit = static_cast<size_t>( pShop->_buybackLimit );
            if ( pRuntime->_listBuyback.size() > limit )
                pRuntime->_listBuyback.erase( pRuntime->_listBuyback.begin(), pRuntime->_listBuyback.end() - static_cast<std::ptrdiff_t>( limit ) );
        }
        if ( pOutReceived != nullptr )
            *pOutReceived = total;
        if ( pShop->_saturation > 0.0f )
        {
            optional<int32> saturationIndex = ShopInternal::findSaturationIndex( *pRuntime, itemID );
            if ( saturationIndex.has_value() == false )
            {
                saturationIndex = static_cast<int32>( pRuntime->_listSaturatedItem.size() );
                pRuntime->_listSaturatedItem.push_back( itemID );
                pRuntime->_listSellFactor.push_back( 1.0f );
            }
            float32& factor = pRuntime->_listSellFactor[static_cast<size_t>( *saturationIndex )];
            factor          = MathUtil::max( pShop->_minSellFactor, factor - pShop->_saturation * static_cast<float32>( count ) );
        }
        _eventBuffer.push( ShopEvent{ shopID, itemID, total, count, ShopEvent::Kind::Sold } );
    }

    ShopResult ShopManager::buyBack( const hashed_string& shopID, int32 buybackIndex, Wallet& wallet, Inventory& inventory, int64* pOutPaid )
    {
        const ShopDef* pShop    = _pShopCatalog != nullptr ? _pShopCatalog->find( shopID ) : nullptr;
        ShopState*     pRuntime = findRuntimeMutable( shopID );
        if ( pShop == nullptr || pRuntime == nullptr )
            return ShopResult::UnknownShop;
        if ( buybackIndex < 0 || buybackIndex >= static_cast<int32>( pRuntime->_listBuyback.size() ) )
            return ShopResult::InvalidCount;
        const ShopBuybackEntry& entry = pRuntime->_listBuyback[static_cast<size_t>( buybackIndex )];
        if ( wallet.canAfford( pShop->_currency, entry._price ) == false )
            return ShopResult::NotEnoughMoney;
        // 조각마다 `addStack` 은 그 조각만 원자적이다 — 하나라도 안 들어가면 넣기 전 인벤토리로 되돌린다
        const Inventory before = inventory;
        for ( const InventorySlot& piece : entry._listPiece )
        {
            if ( inventory.addStack( piece ) == false )
            {
                inventory = before;
                return ShopResult::NoRoom;
            }
        }
        if ( wallet.trySpend( pShop->_currency, entry._price ) == false )
        {
            inventory = before;
            return ShopResult::NotEnoughMoney;
        }
        const int64 paid = entry._price;
        _eventBuffer.push( ShopEvent{ shopID, entry._itemID, paid, ShopInternal::countPieces( entry._listPiece ), ShopEvent::Kind::BoughtBack } );
        pRuntime->_listBuyback.erase( pRuntime->_listBuyback.begin() + static_cast<std::ptrdiff_t>( buybackIndex ) );
        if ( pOutPaid != nullptr )
            *pOutPaid = paid;
        return ShopResult::Ok;
    }

    void ShopManager::advanceDay()
    {
        if ( _pShopCatalog == nullptr )
            return;
        for ( ShopState& runtime : _listRuntime )
        {
            const ShopDef* pShop = _pShopCatalog->find( runtime._shopID );
            if ( pShop == nullptr )
                continue;
            for ( float32& factor : runtime._listSellFactor )
            {
                factor = MathUtil::min( 1.0f, factor + pShop->_recoveryPerDay );
            }
            if ( pShop->_restockDays <= 0 )
                continue;
            ++runtime._daysSinceRestock;
            if ( runtime._daysSinceRestock < pShop->_restockDays )
                continue;
            runtime._daysSinceRestock = 0;
            for ( size_t stockIndex = 0; stockIndex < pShop->_listStock.size() && stockIndex < runtime._listStockCount.size(); ++stockIndex )
            {
                const ShopStockDef& stock        = pShop->_listStock[stockIndex];
                int32&              stockCount   = runtime._listStockCount[stockIndex];
                const bool          bSkipRestock = stock.hasFiniteStock() == false || stock._restock <= 0 || stockCount >= stock._count;
                if ( bSkipRestock )
                    continue;
                const int32 newCount = MathUtil::min( stock._count, stockCount + stock._restock );
                _eventBuffer.push( ShopEvent{ runtime._shopID, stock._itemID.key(), 0, newCount - stockCount, ShopEvent::Kind::Restocked } );
                stockCount = newCount;
            }
        }
    }

    void ShopManager::pollEvents( vector<ShopEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    optional<int32> ShopManager::computeBuyPrice( const hashed_string& shopID, const hashed_string& itemID ) const
    {
        const ShopDef*   pShop    = _pShopCatalog != nullptr ? _pShopCatalog->find( shopID ) : nullptr;
        const ShopState* pRuntime = findRuntime( shopID );
        if ( pShop == nullptr || pRuntime == nullptr )
            return nullopt;
        const optional<int32> stockIndex = findStockIndex( *pShop, itemID );
        if ( stockIndex.has_value() == false )
            return nullopt;
        const int32 basePrice = computeBasePrice( pShop->_listStock[static_cast<size_t>( *stockIndex )] );
        return ShopInternal::roundPrice( static_cast<float32>( basePrice ) * pShop->_buyMultiplier * pRuntime->_buyModifier );
    }

    int64 ShopManager::computeSellTotal( const hashed_string& shopID, const hashed_string& itemID, int32 count ) const
    {
        const ShopDef*   pShop               = _pShopCatalog != nullptr ? _pShopCatalog->find( shopID ) : nullptr;
        const ShopState* pRuntime            = findRuntime( shopID );
        const ItemDef*   pItem               = _pItemCatalog != nullptr ? _pItemCatalog->find( itemID ) : nullptr;
        const bool       bInvalidSellRequest = pShop == nullptr || pRuntime == nullptr || pItem == nullptr || count <= 0;
        if ( bInvalidSellRequest )
            return 0;
        const float32 unitValue = static_cast<float32>( pItem->_value ) * pShop->_sellMultiplier * pRuntime->_sellModifier;
        float32       factor    = getSellFactor( shopID, itemID );
        int64         total     = 0;
        for ( int32 unitIndex = 0; unitIndex < count; ++unitIndex )
        {
            const int64   unitPrice  = ShopInternal::roundPrice( unitValue * factor );
            const float32 nextFactor = MathUtil::max( pShop->_minSellFactor, factor - pShop->_saturation );
            if ( nextFactor == factor ) // 시세가 더 내려가지 않으면 남은 개수는 같은 값이다. count 번 도는 대신 곱한다(미리보기가 큰 개수를 물어도 멈추지 않게)
                return total + unitPrice * ( count - unitIndex );
            total += unitPrice;
            factor = nextFactor;
        }
        return total;
    }

    int32 ShopManager::getStockCount( const hashed_string& shopID, const hashed_string& itemID ) const
    {
        const ShopDef*   pShop    = _pShopCatalog != nullptr ? _pShopCatalog->find( shopID ) : nullptr;
        const ShopState* pRuntime = findRuntime( shopID );
        if ( pShop == nullptr || pRuntime == nullptr )
            return 0;
        const optional<int32> stockIndex = findStockIndex( *pShop, itemID );
        return stockIndex.has_value() ? pRuntime->_listStockCount[static_cast<size_t>( *stockIndex )] : 0;
    }

    float32 ShopManager::getSellFactor( const hashed_string& shopID, const hashed_string& itemID ) const
    {
        const ShopState* pRuntime = findRuntime( shopID );
        if ( pRuntime == nullptr )
            return 1.0f;
        const optional<int32> saturationIndex = ShopInternal::findSaturationIndex( *pRuntime, itemID );
        return saturationIndex.has_value() ? pRuntime->_listSellFactor[static_cast<size_t>( *saturationIndex )] : 1.0f;
    }

    bool ShopManager::isUnlocked( const ShopStockDef& stock ) const
    {
        if ( stock._condition.isEmpty() )
            return true;
        return _pConditionContext != nullptr && stock._condition.evaluate( *_pConditionContext );
    }

    hashed_string ShopManager::getCurrency( const hashed_string& shopID ) const
    {
        const ShopDef* pShop = _pShopCatalog != nullptr ? _pShopCatalog->find( shopID ) : nullptr;
        return pShop != nullptr ? pShop->_currency : Wallet::getDefaultCurrency();
    }

    const ShopState* ShopManager::findRuntime( const hashed_string& shopID ) const
    {
        return VectorUtil::findBy<&ShopState::_shopID>( _listRuntime, shopID );
    }

    ShopState* ShopManager::findRuntimeMutable( const hashed_string& shopID )
    {
        return const_cast<ShopState*>( static_cast<const ShopManager*>( this )->findRuntime( shopID ) );
    }

    optional<int32> ShopManager::findStockIndex( const ShopDef& shop, const hashed_string& itemID ) const
    {
        return VectorUtil::findIndexBy<&ShopStockDef::_itemID, int32>( shop._listStock, CatalogKey<ItemDef>{ itemID } );
    }

    int32 ShopManager::computeBasePrice( const ShopStockDef& stock ) const
    {
        if ( stock.hasFixedPrice() )
            return stock._price;
        const ItemDef* pItem = _pItemCatalog != nullptr ? _pItemCatalog->find( stock._itemID.key() ) : nullptr;
        return pItem != nullptr ? pItem->_value : 0;
    }

    bool ShopManager::isRefused( const ShopDef& shop, const ShopState& runtime, const hashed_string& itemID ) const
    {
        const ItemDef* pItem = _pItemCatalog != nullptr ? _pItemCatalog->find( itemID ) : nullptr;
        if ( pItem == nullptr || pItem->_category.empty() )
            return false;
        return shop.isRefusedCategory( pItem->_category ) || VectorUtil::contains( runtime._listExtraRefused, pItem->_category );
    }

    void ShopManager::serializeState( StateIO& io )
    {
        const auto serializeShop = [&]( ShopState& shop )
        {
            io.value( shop._shopID );
            io.list( shop._listStockCount );
            uint32 saturatedCount = static_cast<uint32>( shop._listSaturatedItem.size() );
            io.count( ShopStateInternal::kSaturatedMinBytes, saturatedCount );
            if ( io.isOk() == false )
                return;
            if ( io.isReading() )
            {
                shop._listSaturatedItem.resize( saturatedCount );
                shop._listSellFactor.resize( saturatedCount, 1.0f );
            }
            for ( uint32 index = 0; index < saturatedCount; ++index )
            {
                io.value( shop._listSaturatedItem[index] );
                float32 sellFactor = index < shop._listSellFactor.size() ? shop._listSellFactor[index] : 1.0f;
                io.value( sellFactor );
                if ( io.isReading() )
                {
                    io.check( MathUtil::isFinite( sellFactor ) && 0.0f <= sellFactor );
                    shop._listSellFactor[index] = sellFactor;
                }
            }
            io.list( shop._listExtraRefused );
            io.value( shop._buyModifier );
            io.value( shop._sellModifier );
            io.value( shop._daysSinceRestock );
            // `setPriceModifier` 가 음수 배율을 거절한다 — 상태 바이트도 같다. 음수 값은 팔 때 돈을 내게 하고 살 때 돈을 준다.
            io.check( MathUtil::isFinite( shop._buyModifier ) && MathUtil::isFinite( shop._sellModifier ) && 0.0f <= shop._buyModifier && 0.0f <= shop._sellModifier &&
                      0 <= shop._daysSinceRestock );
            // 되사기 판매마다 이름(4) + 돈(8) + 조각 수(4), 조각마다 슬롯 하나 — 제작 대기열의 꺼낸 재료와 같은 슬롯 형식
            io.list( shop._listBuyback, uint32( sizeof( uint32 ) + sizeof( int64 ) + sizeof( uint32 ) ), [&]( ShopBuybackEntry& entry )
            {
                io.value( entry._itemID );
                io.value( entry._price );
                uint32 pieceCount = static_cast<uint32>( entry._listPiece.size() );
                io.count( Inventory::kSlotStateMinBytes, pieceCount );
                const bool bEntryValid = entry._itemID.empty() == false && 0 <= entry._price && 0 < pieceCount;
                if ( io.check( bEntryValid ) == false )
                    return;
                if ( io.isReading() )
                    entry._listPiece.assign( pieceCount, InventorySlot{} );
                for ( InventorySlot& piece : entry._listPiece )
                {
                    Inventory::serializeSlot( io, piece );
                    if ( io.isOk() == false )
                        return;
                }
            } );
        };
        io.header( kStateFormat );
        uint32 shopCount = static_cast<uint32>( _listRuntime.size() );
        io.count( ShopStateInternal::kShopMinBytes, shopCount );
        if ( io.isOk() == false )
            return;
        if ( io.isWriting() )
        {
            for ( ShopState& runtime : _listRuntime )
            {
                serializeShop( runtime );
            }
            return;
        }
        for ( uint32 shopIndex = 0; shopIndex < shopCount; ++shopIndex )
        {
            ShopState saved;
            serializeShop( saved );
            if ( io.isOk() == false )
                return;
            // 카탈로그에서 지운 가게는 버리고, 재고 항목 수가 바뀐 가게는 깨진 것으로 본다. 재고는 정의 순서로 짝지어 복원한다
            for ( ShopState& runtime : _listRuntime )
            {
                if ( runtime._shopID != saved._shopID )
                    continue;
                if ( io.check( runtime._listStockCount.size() == saved._listStockCount.size() ) == false )
                    return;
                runtime = std::move( saved );
                break;
            }
        }
        _eventBuffer.clear();
    }

} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<ShopCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( ShopCatalog, ShopCatalog, SW_GAME_API, ShopCatalog::kAssetType.withLoader( AssetTypeLoader::of<ShopCatalog>( MemoryTag::Game ) ) );
} // namespace sw
