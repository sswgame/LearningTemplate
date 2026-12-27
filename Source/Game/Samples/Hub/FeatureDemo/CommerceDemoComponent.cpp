/**
 * @file CommerceDemoComponent.cpp
 * @brief 상점 · 진열대 · 은행 · 창고 · 택배 · 배달 의뢰 · 노점 · 거래소 시연입니다. 같은 씬 캐릭터의 가방 위에 규칙 객체들을 한 지갑으로 묶습니다.
 * @details 시나리오: `dev/game/automation/gameplay/commerce.scenario.xml`. 조작은 개발 명령 `exec <오브젝트> <함수> …` 이고 모두 명령 입구(`ControlSystem::acceptCommand`)를 지나 리플레이에 실립니다.
 *          진열대는 이름이 `Shelf_<아이템>_<번호>` 인 오브젝트이며 보이는 수는 가게 재고에서 바구니 몫을 뺀 값입니다. 종이가방은 `PaperBag` 오브젝트입니다.
 */
#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/CommerceDemoComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/FormatString.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/ICommandable.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/BankAccount.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ParcelTracker.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/AuctionHouse.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/PlayerStall.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShoppingBasket.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Samples/Hub/FeatureDemo/DeliveryCarrierComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct CommerceDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "CMDM" };
            static constexpr uint32          kOddsDigits         = 1; ///< 상자 확률을 보이는 소수 자리
            static constexpr int32           kMaxNameBytes       = 64;
            static constexpr float32         kPercent            = 100.0f;
            static constexpr const utf8*     kPaperBagName       = "PaperBag";
            static constexpr const utf8*     kCargoName          = "CargoCrate"; ///< 동료가 지는 배달 화물
            static constexpr float32         kCrateAboveCarrier  = 0.4f;         ///< 화물 상자가 운반자 위에 얹힌 높이
            static constexpr const utf8*     kShopPanel          = "Shop";
            static constexpr const utf8*     kStoragePanel       = "Storage";
            static constexpr const utf8*     kPostPanel          = "Post";
            static constexpr const utf8*     kAuctionPanel       = "Auction";
            static constexpr const utf8*     kGuildPanel         = "Guild";
            static constexpr const utf8*     kBoxPanel           = "Boxes";
            static constexpr int32           kBankStep           = 10; ///< 창구 단추 한 번의 금액
            static constexpr const utf8*     kShelfFormat        = "Shelf_%#_%#";
            static constexpr const utf8*     kPlayerName         = "Player"; ///< 거래소의 판매자 · 입찰자 이름
            static constexpr int32           kMaxAuctionListings = 3;
            static constexpr int32           kAuctionHistory     = 16;

            /** @brief @p pType 이 내장 타입 @p T 이면 true 입니다. */
            template <typename T>
            static bool isBuiltin( const ReflectTypeOps* pType )
            {
                return pType != nullptr && pType->_builtinIndex == ReflectBuiltinOf<T>::kIndex;
            }

            /**
             * @brief 명령 @p command 의 인자를 @p function 의 선언 차례로 @p outListArgument 에 담습니다.
             * @return 명령 함수의 꼴(`bool` 을 돌려주고 인자가 `hashed_string` 하나 · `int32` 셋까지)이 아니면 false 입니다 — 기록의 이름으로 다른 꼴의 반사 함수를 부르지 않는다.
             */
            [[nodiscard]] static bool tryMakeArguments( const FunctionInfo& function, const CommerceCommand& command, vector<ReflectedValue>& outListArgument )
            {
                if ( isBuiltin<bool>( function._pReturnType ) == false )
                    return false;
                int32 nameCount   = 0;
                int32 numberCount = 0;
                for ( const FunctionParameterInfo& parameter : function._listParameter )
                {
                    if ( isBuiltin<hashed_string>( parameter._pType ) && nameCount == 0 )
                    {
                        outListArgument.push_back( ReflectedValue::make( command._name ) );
                        ++nameCount;
                    }
                    else if ( isBuiltin<int32>( parameter._pType ) && numberCount < CommerceCommand::kMaxNumbers )
                    {
                        outListArgument.push_back( ReflectedValue::make( command._arrNumber[numberCount] ) );
                        ++numberCount;
                    }
                    else
                    {
                        return false;
                    }
                }
                return true;
            }
        };
    } // namespace

    CommerceDemoComponent::CommerceDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pBoxLoot{}
        , _pShops{}
        , _pItemCatalog{}
        , _shop{}
        , _bank{}
        , _partnerBank{}
        , _vault{}
        , _board{}
        , _stall{}
        , _auction{}
        , _guild{}
        , _contract{}
        , _basket{}
        , _currency{}
        , _lastResult{}
        , _listCounterRow{}
        , _listCounterCommand{}
        , _counterType{}
        , _counterPlace{}
        , _bShelvesDirty{ SW_TRUE }
        , _bApplying{ SW_FALSE }
        , _conditionContext{}
    {
    }

    CommerceDemoComponent::~CommerceDemoComponent() = default;

    bool CommerceDemoComponent::selectKiosk( const hashed_string& type, const hashed_string& place )
    {
        if ( isStarted() == false )
            return false;
        _counterType  = type;
        _counterPlace = place;
        vector<CommerceKioskRow> listRow;
        collectKioskRows( listRow );
        return listRow.empty() == false;
    }

    bool CommerceDemoComponent::pickRow( int32 row )
    {
        vector<CommerceKioskRow> listRow;
        collectKioskRows( listRow ); // 누른 때의 상태로 줄과 명령을 다시 맞춘다
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        if ( bInRange == false || listRow[static_cast<size_t>( row )]._bEnabled == false )
            return false;
        const CommerceCommand command = _listCounterCommand[static_cast<size_t>( row )];
        return submitCommand( command ); // 거절된 까닭은 `Commerce.LastResult` 다
    }

    string CommerceDemoComponent::describePanelRow( int32 row ) const
    {
        const bool bInRange = 0 <= row && row < static_cast<int32>( _listCounterRow.size() );
        // 줄 글은 현지화 메시지일 수 있다 — 감시 값은 화면의 글 위젯처럼 풀어서 낸다(풀지 않으면 구분 문자가 든 메시지 본문이 나간다)
        return bInRange ? LocalizedText::resolveNow( _listCounterRow[static_cast<size_t>( row )]._label ) : string{};
    }

    void CommerceDemoComponent::addHeaderRow( string label )
    {
        _listCounterRow.push_back( CommerceKioskRow{ std::move( label ), false } );
        _listCounterCommand.push_back( CommerceCommand{} );
    }

    void CommerceDemoComponent::collectKioskRows( vector<CommerceKioskRow>& outListRow )
    {
        _listCounterRow.clear();
        _listCounterCommand.clear();
        GameObjectManager* const           pManager   = findMutableManager();
        CharacterEquipmentComponent* const pCharacter = pManager != nullptr ? CharacterEquipmentComponent::findStarted( *pManager, _characterName ) : nullptr;
        if ( isStarted() == false || pCharacter == nullptr )
        {
            outListRow.clear();
            return;
        }
        refreshConditionContext(); // 진열 값이 점원 호감 할인을 읽는다
        const Inventory& bag = pCharacter->requireBag();

        StringBuilder<constant::buffer::kMax256> title;
        title.appendFormat( "%#   %# %#   %#", _counterType.c_str(), getGold(), _currency.c_str(), _lastResult.c_str() );
        addHeaderRow( string( title.view() ) );
        if ( _counterType == hashed_string( CommerceDemoComponentInternal::kShopPanel ) )
            collectShopKioskRows( bag, *pCharacter );
        else if ( _counterType == hashed_string( CommerceDemoComponentInternal::kStoragePanel ) )
            collectStorageKioskRows( bag );
        else if ( _counterType == hashed_string( CommerceDemoComponentInternal::kPostPanel ) )
            collectPostKioskRows( bag );
        else if ( _counterType == hashed_string( CommerceDemoComponentInternal::kAuctionPanel ) )
            collectAuctionKioskRows( bag );
        else if ( _counterType == hashed_string( CommerceDemoComponentInternal::kGuildPanel ) )
            collectGuildKioskRows();
        else if ( _counterType == hashed_string( CommerceDemoComponentInternal::kBoxPanel ) )
            collectBoxKioskRows();
        outListRow = _listCounterRow;
    }

    void CommerceDemoComponent::collectShopKioskRows( const Inventory& bag, const CharacterEquipmentComponent& character )
    {
        const ShopDef* const pShop = _pShops->find( _shopID );
        if ( pShop == nullptr )
            return;
        const ItemCatalog& catalog = bag.getCatalog();
        for ( const ShopStockDef& stock : pShop->_listStock )
        {
            const hashed_string   itemID  = stock._itemID.key();
            const ItemDef* const  pItem   = catalog.find( itemID );
            const optional<int32> price   = _shop->computeBuyPrice( _shopID, itemID );
            const bool            bListed = pItem != nullptr && price.has_value();
            if ( bListed == false || countDisplayed( itemID ) == 0 )
                continue;
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "%#   %#", itemID.c_str(), *price );
            if ( pItem->isEquipment() )
            {
                // 비교: 같은 부위에 낀 것과의 능력치 차이
                const ItemDef* pWorn = nullptr;
                for ( const EquipmentSlot& slot : character.requireEquipment().getSlots() )
                {
                    if ( slot._accept == pItem->_equipSlot && slot._item.isEmpty() == false )
                    {
                        pWorn = catalog.find( slot._item._itemID );
                        break;
                    }
                }
                const string delta = pItem->describeStatDelta( pWorn );
                if ( delta.empty() == false )
                    line.appendFormat( "   (%#)", delta.c_str() );
            }
            addCommandRow( string( line.view() ), "pick", itemID, 1 );
        }
        int64 total = 0;
        for ( const ShopStockDef& stock : pShop->_listStock )
        {
            const hashed_string   itemID = stock._itemID.key();
            const int32           picked = countPicked( itemID );
            const optional<int32> price  = _shop->computeBuyPrice( _shopID, itemID );
            if ( picked <= 0 )
                continue;
            total += price.has_value() ? static_cast<int64>( *price ) * picked : 0;
            addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "InBasket" ).addText( "item", itemID.c_str() ).addInteger( "count", picked ).str(), "returnItem", itemID, 1 );
        }
        if ( _basket->getItems().isEmpty() == false )
            addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "Checkout" ).addInteger( "total", total ).str(), "checkout" );
    }

    void CommerceDemoComponent::collectStorageKioskRows( const Inventory& bag )
    {
        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 아이템 · 도착지는 데이터의 id 그대로다.
        constexpr int32 kStep = CommerceDemoComponentInternal::kBankStep;
        addHeaderRow( SW_LOCALIZED_MESSAGE( "Commerce", "Bank" ).addInteger( "savings", getSavings() ).addInteger( "debt", getDebt() ).str() );
        addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "Deposit" ).addInteger( "amount", kStep ).str(), "deposit", kStep );
        addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "Withdraw" ).addInteger( "amount", kStep ).str(), "withdraw", kStep );
        addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "Borrow" ).addInteger( "amount", kStep ).str(), "borrow", kStep );
        addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "Repay" ).addInteger( "amount", kStep ).str(), "repay", kStep );
        addCommandRow( SW_LOCKEYREF( "Commerce", "BuyTab" ), "buyTab" );
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot* const pPiece = bag.findFilledSlot( slot );
            if ( pPiece == nullptr )
                continue;
            addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "Store" ).addText( "item", pPiece->_itemID.c_str() ).addInteger( "count", pPiece->_count ).str(), "storeItem", slot, pPiece->_count );
        }
        for ( int32 tab = 0; tab < _vault->getTabCount(); ++tab )
        {
            const Inventory& content = _vault->getTab( tab );
            for ( int32 slot = 0; slot < content.getSlotCount(); ++slot )
            {
                const InventorySlot* const pPiece = content.findFilledSlot( slot );
                if ( pPiece == nullptr )
                    continue;
                const string label = SW_LOCALIZED_MESSAGE( "Commerce", "Take" ).addInteger( "tab", tab ).addText( "item", pPiece->_itemID.c_str() ).addInteger( "count", pPiece->_count ).str();
                addCommandRow( label, "takeItem", tab, slot, pPiece->_count );
            }
        }
        // 송금 줄은 맨 뒤에 둔다(앞줄의 번호가 유지된다)
        addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "Transfer" ).addInteger( "amount", kStep ).addInteger( "savings", getPartnerSavings() ).str(), "transfer", kStep );
    }

    void CommerceDemoComponent::collectPostKioskRows( const Inventory& bag )
    {
        for ( const DeliveryParcel& parcel : _board->getParcels() )
        {
            LocalizedMessage label = parcel._bReturned == SW_TRUE ? SW_LOCALIZED_MESSAGE( "Commerce", "ParcelReturned" ) : SW_LOCALIZED_MESSAGE( "Commerce", "Parcel" );
            label.addInteger( "id", parcel._id ).addText( "destination", parcel._destination.c_str() ).addInteger( "days", parcel._daysLeft ).addInteger( "fee", parcel._feeDue );
            addCommandRow( label.str(), "claimParcel", _counterPlace, parcel._id ); // 도착지가 아니면 `NotHere` 다
        }
        if ( _contract.isActive() )
        {
            // 적재 표시: 동료가 지는 화물의 상태 · 남은 날
            const string cargo = SW_LOCALIZED_MESSAGE( "Commerce", "Cargo" ).addInteger( "percent", getCargoPercent() ).addInteger( "days", _contract.getDaysLeft() ).addText( "destination", _contract.getJob()._destination.c_str() ).str();
            addCommandRow( cargo, "completeJob", _counterPlace );
            if ( _contract.isLoaded() )
            {
                const string walk = SW_LOCALIZED_MESSAGE( "Commerce", "Walk" ).addText( "carrier", _contract.getCarrier()._name.c_str() ).addInteger( "percent", getCargoProgress() ).str();
                addCommandRow( walk, "moveCargo", static_cast<int32>( DeliveryMovement::Walk ) );
                addCommandRow( SW_LOCKEYREF( "Commerce", "Run" ), "moveCargo", static_cast<int32>( DeliveryMovement::Run ) );
                addCommandRow( SW_LOCKEYREF( "Commerce", "Stop" ), "moveCargo", static_cast<int32>( DeliveryMovement::Stop ) );
            }
            else
            {
                for ( const hashed_string& carrierName : { _companionName, _cartName } )
                {
                    addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "LoadCargo" ).addText( "carrier", carrierName.c_str() ).str(), "loadCargo", carrierName );
                }
            }
        }
        else
        {
            addCommandRow( SW_LOCKEYREF( "Commerce", "TakeJob" ), "acceptJob" );
        }
        if ( countAuctionMail() > 0 )
            addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "ClaimAuctionMail" ).addInteger( "count", countAuctionMail() ).str(), "auctionClaim" );
        if ( _counterPlace != _depotName )
            return; // 소포는 발송지 창구에서만 부친다
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot* const pPiece = bag.findFilledSlot( slot );
            if ( pPiece == nullptr )
                continue;
            for ( const int32 cashOnDelivery : { 0, 1 } )
            {
                LocalizedMessage label = cashOnDelivery != 0 ? SW_LOCALIZED_MESSAGE( "Commerce", "SendParcelCod" ) : SW_LOCALIZED_MESSAGE( "Commerce", "SendParcel" );
                label.addText( "item", pPiece->_itemID.c_str() ).addInteger( "count", pPiece->_count ).addText( "destination", _jobDestination.c_str() );
                addCommandRow( label.str(), cashOnDelivery != 0 ? "sendParcelCollect" : "sendParcel", _jobDestination, slot, pPiece->_count );
            }
        }
    }

    void CommerceDemoComponent::collectAuctionKioskRows( const Inventory& bag )
    {
        const hashed_string player( CommerceDemoComponentInternal::kPlayerName );
        for ( const AuctionListing& listing : _auction->getListings() )
        {
            const string label = SW_LOCALIZED_MESSAGE( "Commerce", "Listing" )
                                     .addText( "item", listing._piece._itemID.c_str() )
                                     .addInteger( "count", listing._piece._count )
                                     .addInteger( "bid", listing._bid )
                                     .addInteger( "buyout", listing._buyoutPrice )
                                     .addInteger( "average", _auction->computeAveragePrice( listing._piece._itemID ) )
                                     .addInteger( "days", listing._daysLeft )
                                     .str();
            if ( listing._seller == player )
                addCommandRow( label, "auctionCancel", listing._id );
            else
                addCommandRow( label, "auctionBid", player, listing._id, static_cast<int32>( _auction->computeMinBid( listing ) ) );
        }
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot* const pPiece = bag.findFilledSlot( slot );
            const ItemDef* const       pItem  = pPiece != nullptr ? bag.getCatalog().find( pPiece->_itemID ) : nullptr;
            if ( pItem == nullptr || pItem->_bBound )
                continue;
            const int32 start  = pItem->_value > 0 ? pItem->_value : 1;
            const int32 buyout = start * 2;
            addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "Sell" ).addText( "item", pPiece->_itemID.c_str() ).addInteger( "start", start ).addInteger( "buyout", buyout ).str(), "auctionList", slot, start, buyout );
        }
        if ( countAuctionMail() > 0 )
            addCommandRow( SW_LOCKEYREF( "Commerce", "ClaimMail" ), "auctionClaim" );
    }

    void CommerceDemoComponent::collectGuildKioskRows()
    {
        const NPCGuildRules& rules = _guild->getRules();
        if ( _guild->isMember() == false )
        {
            addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "GuildJoin" ).addInteger( "fee", rules._joinFee ).str(), "guildJoin" );
            return;
        }
        addHeaderRow( SW_LOCALIZED_MESSAGE( "Commerce", "GuildStatus" )
                          .addInteger( "rank", _guild->getRank() )
                          .addInteger( "max", rules._maxRank )
                          .addInteger( "reputation", _guild->getReputation() )
                          .addInteger( "discount", _guild->getDiscountPercent() )
                          .str() );
        const string commission = SW_LOCALIZED_MESSAGE( "Commerce", "Commission" ).addText( "item", rules._commissionItem.c_str() ).addInteger( "count", rules._commissionCount ).addInteger( "reward", rules._commissionReward ).str();
        addCommandRow( commission, "guildTurnIn" );
    }

    void CommerceDemoComponent::collectBoxKioskRows()
    {
        const LootTableDef* const pTable = _pBoxLoot->find( _boxTable );
        if ( pTable == nullptr )
            return;
        // 확률 표시: 살 때 굴리는 표의 가중치에서 그대로 셈한다
        for ( const LootEntry& entry : pTable->_listEntry )
        {
            addHeaderRow( SW_LOCALIZED_MESSAGE( "Commerce", "BoxOdds" ).addText( "item", entry._itemID.c_str() ).addDecimal( "percent", getBoxOdds( entry._itemID ), CommerceDemoComponentInternal::kOddsDigits ).str() );
        }
        addCommandRow( SW_LOCALIZED_MESSAGE( "Commerce", "OpenBox" ).addInteger( "price", _boxPrice ).addInteger( "today", _boxesToday ).addInteger( "limit", _boxDailyLimit ).str(), "openBox" );
    }

    bool CommerceDemoComponent::startGame()
    {
        _shop.reset(); // 시작이 실패하면 가게가 없는 채로 둔다
        const bool bCatalogsBound = acquireRequired( _shopsPath, _pShops ) && acquireBoundCatalog( _pItemCatalog ) && acquireRequired( _boxLootPath, _pBoxLoot );
        if ( bCatalogsBound == false )
            return false;
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr || pState->isInitialized() == false )
        {
            SW_LOG_ERROR_ID( "CommerceDemo.NoGameState", "Commerce demo needs an open GameStateComponent in front of it for the game date" );
            return false;
        }
        _boxesToday  = 0;
        _boxesOpened = 0;
        _shop.emplace( *_pShops, *_pItemCatalog );
        // 카탈로그에 있어도 가게 관리자가 열지 않은 가게(되파는 값보다 싸게 파는 진열)는 상태가 없다
        if ( _shop->findRuntime( _shopID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "CommerceDemo.NoShop", "Commerce demo needs the shop '%#' in %#", _shopID.c_str(), _shopsPath.c_str() );
            return false;
        }
        _currency    = _shop->getCurrency( _shopID ); // 창고 · 노점 · 계좌 · 택배가 이 통화를 쓴다
        _vault       = makeVault();
        _bank        = makeBank();
        _partnerBank = makeBank();
        _board       = makeBoard();
        _stall       = makeStall();
        _auction     = makeAuction();
        _guild       = makeGuild();
        _basket.emplace( _shopID );
        _wallet.clear();
        if ( _startingGold > 0 )
            _wallet.add( _currency, _startingGold );
        _npcWallet.clear();
        if ( _npcStartingGold > 0 )
            _npcWallet.add( _currency, _npcStartingGold );
        _bShelvesDirty = SW_TRUE;
        return true;
    }

    StorageVault CommerceDemoComponent::makeVault() const
    {
        StorageVaultDesc desc{};
        desc._currency    = _currency;
        desc._tabPrice    = _tabPrice;
        desc._slotsPerTab = _slotsPerTab;
        desc._maxTabs     = _maxTabs;
        return StorageVault{ *_pItemCatalog, desc };
    }

    PlayerStall CommerceDemoComponent::makeStall() const
    {
        StallRules desc{};
        desc._currency          = _currency;
        desc._maxListings       = _maxListings;
        desc._commissionPercent = _commissionPercent;
        desc._expiryDays        = _expiryDays;
        return PlayerStall{ *_pItemCatalog, desc };
    }

    AuctionHouse CommerceDemoComponent::makeAuction() const
    {
        AuctionRules rules{};
        rules._currency             = _currency;
        rules._maxListingsPerSeller = CommerceDemoComponentInternal::kMaxAuctionListings;
        rules._durationDays         = _auctionDays;
        rules._depositPercent       = _auctionDepositPercent;
        rules._commissionPercent    = _auctionCommissionPercent;
        rules._historyLimit         = CommerceDemoComponentInternal::kAuctionHistory;
        return AuctionHouse{ *_pItemCatalog, rules };
    }

    NPCGuild CommerceDemoComponent::makeGuild() const
    {
        NPCGuildRules rules{};
        rules._currency             = _currency;
        rules._commissionItem       = _guildItem;
        rules._joinFee              = _guildJoinFee;
        rules._commissionReward     = _guildReward;
        rules._commissionCount      = _guildItemCount;
        rules._commissionReputation = _guildReputation;
        rules._rankStep             = _guildRankStep;
        rules._maxRank              = _guildMaxRank;
        rules._discountPerRank      = _guildDiscount;
        return NPCGuild{ rules };
    }

    void CommerceDemoComponent::applyGuildDiscount()
    {
        const float32 buy = 1.0f - static_cast<float32>( _guild->getDiscountPercent() ) / CommerceDemoComponentInternal::kPercent;
        if ( _shop->setPriceModifier( _shopID, buy, 1.0f ) == false )
            _lastResult = hashed_string( "DiscountRefused" ); // 되파는 값보다 싸지는 할인은 가게가 거절한다
    }

    BankAccount CommerceDemoComponent::makeBank() const
    {
        BankRules terms{};
        terms._currency    = _currency;
        terms._loanLimit   = _loanLimit;
        terms._depositRate = _depositRate;
        terms._loanRate    = _loanRate;
        return BankAccount{ terms };
    }

    ParcelTracker CommerceDemoComponent::makeBoard() const
    {
        DeliveryRules rates{};
        rates._currency       = _currency;
        rates._baseFee        = _baseFee;
        rates._feePerDistance = _feePerDistance;
        rates._distancePerDay = _distancePerDay;
        return ParcelTracker{ rates };
    }

    int32 CommerceDemoComponent::countDisplayed( const hashed_string& itemID ) const
    {
        return _shop.has_value() && _basket.has_value() ? _basket->getDisplayedCount( *_shop, itemID ) : 0;
    }

    int32 CommerceDemoComponent::getCargoPercent() const
    {
        return _contract.isActive() ? MathUtil::roundToInt<int32>( _contract.getCondition() * CommerceDemoComponentInternal::kPercent ) : 0;
    }

    bool CommerceDemoComponent::submitCommand( const CommerceCommand& command )
    {
        const string_view function  = command._function.view();
        const string_view text      = command._name.view();
        const size_t      maxBytes  = static_cast<size_t>( CommerceDemoComponentInternal::kMaxNameBytes );
        const bool        bTooLong  = function.size() > maxBytes || text.size() > maxBytes;
        const bool        bNotReady = isStarted() == false;
        if ( bNotReady || bTooLong )
            return false;
        BitWriter bytes;
        bytes.writeBlob( reinterpret_cast<const uint8*>( function.data() ), static_cast<int32>( function.size() ) );
        for ( const int32 number : command._arrNumber )
        {
            bytes.writeVarInt( number );
        }
        bytes.writeBlob( reinterpret_cast<const uint8*>( text.data() ), static_cast<int32>( text.size() ) );
        return ControlSystem::acceptCommand( getOwner(), bytes, [this, &command]( const AcceptedGameCommand& accepted )
        { run( command, accepted ); } );
    }

    void CommerceDemoComponent::receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted )
    {
        CommerceCommand command{};
        vector<uint8>   functionBytes;
        const bool      bFunctionRead = reader.readBlob( functionBytes, CommerceDemoComponentInternal::kMaxNameBytes );
        for ( int32& number : command._arrNumber )
        {
            number = reader.readVarInt<int32>();
        }
        vector<uint8> nameBytes;
        const bool    bNameRead = reader.readBlob( nameBytes, CommerceDemoComponentInternal::kMaxNameBytes );
        // 기록의 함수 이름은 바깥 글이라 이름 표에 새로 넣지 않는다 — 이미 있는 이름(함수 이름)만 찾는다.
        command._function  = hashed_string::findInterned( string_view( reinterpret_cast<const utf8*>( functionBytes.data() ), functionBytes.size() ) );
        const bool bRead   = bFunctionRead && bNameRead && reader.hasFailed() == false;
        const bool bBroken = bRead == false || command._function.empty();
        if ( bBroken || isStarted() == false )
        {
            SW_LOG_ERROR_ID( "CommerceDemo.RecordedCommandSkipped", "A recorded commerce command could not be replayed (broken bytes or the demo has not started)" );
            return;
        }
        command._name = hashed_string( string_view( reinterpret_cast<const utf8*>( nameBytes.data() ), nameBytes.size() ) );
        run( command, accepted );
    }

    void CommerceDemoComponent::run( const CommerceCommand& command, const AcceptedGameCommand& accepted )
    {
        const TypeInfo* const     pType     = getCachedTypeInfo();
        const FunctionInfo* const pFunction = pType != nullptr ? pType->findMethod( command._function ) : nullptr;
        vector<ReflectedValue>    listArgument;
        if ( pFunction == nullptr || CommerceDemoComponentInternal::tryMakeArguments( *pFunction, command, listArgument ) == false )
        {
            SW_LOG_ERROR_ID( "CommerceDemo.CommandUnknown", "'%#' 에 시연 명령 '%#' 이 없습니다 — `bool` 을 돌려주고 `hashed_string` 하나 · `int32` 셋까지 받는 `FUNCTION` 만 명령입니다", getOwnerName().c_str(),
                             command._function.c_str() );
            return;
        }
        _bShelvesDirty = SW_TRUE;
        refreshConditionContext();
        GameObjectManager* const           pManager   = findMutableManager();
        CharacterEquipmentComponent* const pCharacter = pManager != nullptr ? CharacterEquipmentComponent::findStarted( *pManager, _characterName ) : nullptr;
        _pCommandBag                                  = pCharacter != nullptr ? pCharacter->getMutableBag( accepted ) : nullptr;
        _bApplying                                    = SW_TRUE;
        // 컴포넌트는 기반이 하나라 기반 주소가 객체 주소다(반사 호출기는 `void*` 를 그 형식으로 읽는다).
        const ReflectCallResult called = ReflectionInvoke::call( *pFunction, this, listArgument );
        _bApplying                     = SW_FALSE;
        _pCommandBag                   = nullptr;
        if ( called != ReflectCallResult::Ok )
            SW_LOG_ERROR_ID( "CommerceDemo.CommandCallFailed", "시연 명령 '%#' 을 부르지 못했습니다: %#", command._function.c_str(), getEnumName( called ) );
    }

    Inventory* CommerceDemoComponent::findCommandBag()
    {
        if ( _pCommandBag == nullptr )
            _lastResult = hashed_string( "NoCharacter" );
        return _pCommandBag;
    }

    void CommerceDemoComponent::refreshConditionContext()
    {
        _conditionContext                             = GameplayContext{};
        GameObjectManager* const           pManager   = findMutableManager();
        CharacterEquipmentComponent* const pCharacter = pManager != nullptr ? CharacterEquipmentComponent::findStarted( *pManager, _characterName ) : nullptr;
        if ( pCharacter != nullptr )
            PlayerConditions::fill( pCharacter->getOwner(), pManager, _conditionContext );
        _shop->setConditionContext( &_conditionContext );
    }

    bool CommerceDemoComponent::talk()
    {
        if ( isApplying() == false )
            return submit( "talk" );
        GameObjectManager* const           pManager    = findMutableManager();
        CharacterEquipmentComponent* const pCharacter  = pManager != nullptr ? CharacterEquipmentComponent::findStarted( *pManager, _characterName ) : nullptr;
        ReputationComponent* const         pReputation = pCharacter != nullptr ? pCharacter->getOwner().getComponent<ReputationComponent>() : nullptr;
        if ( pReputation == nullptr || pReputation->isOpen() == false )
        {
            _lastResult = hashed_string( "NoReputation" );
            return true;
        }
        // 날은 가게가 지낸 날 수다(시계의 날 넘김과 `advanceDay` 명령이 함께 올린다)
        setResult( pReputation->requireReputation().performRequired( _shopFaction, BondRules::kTalkActivity, _shop->findRuntime( _shopID )->_dayCount ) );
        return true;
    }

    bool CommerceDemoComponent::pick( const hashed_string& itemID, int32 count )
    {
        if ( isApplying() == false )
            return submit( "pick", itemID, count );
        _lastResult = hashed_string( _basket->pick( *_shop, itemID, count ) ? "Ok" : "Refused" );
        return true;
    }

    bool CommerceDemoComponent::returnItem( const hashed_string& itemID, int32 count )
    {
        if ( isApplying() == false )
            return submit( "returnItem", itemID, count );
        _lastResult = hashed_string( _basket->returnItem( itemID, count ) ? "Ok" : "Refused" );
        return true;
    }

    bool CommerceDemoComponent::checkout()
    {
        if ( isApplying() == false )
            return submit( "checkout" );
        Inventory* const pBag = findCommandBag();
        if ( pBag == nullptr )
            return true;
        setResult( _basket->checkout( *_shop, _wallet, *pBag ) );
        return true;
    }

    bool CommerceDemoComponent::deposit( int32 amount )
    {
        if ( isApplying() == false )
            return submit( "deposit", amount );
        setResult( _bank->deposit( _wallet, amount ) );
        return true;
    }

    bool CommerceDemoComponent::withdraw( int32 amount )
    {
        if ( isApplying() == false )
            return submit( "withdraw", amount );
        setResult( _bank->withdraw( _wallet, amount ) );
        return true;
    }

    bool CommerceDemoComponent::borrow( int32 amount )
    {
        if ( isApplying() == false )
            return submit( "borrow", amount );
        setResult( _bank->borrow( _wallet, amount ) );
        return true;
    }

    bool CommerceDemoComponent::repay( int32 amount )
    {
        if ( isApplying() == false )
            return submit( "repay", amount );
        setResult( _bank->repay( _wallet, amount ) );
        return true;
    }

    bool CommerceDemoComponent::transfer( int32 amount )
    {
        if ( isApplying() == false )
            return submit( "transfer", amount );
        setResult( _bank->transferTo( *_partnerBank, amount ) );
        return true;
    }

    bool CommerceDemoComponent::buyTab()
    {
        if ( isApplying() == false )
            return submit( "buyTab" );
        setResult( _vault->buyTab( _wallet ) );
        return true;
    }

    bool CommerceDemoComponent::storeItem( int32 bagSlot, int32 count )
    {
        if ( isApplying() == false )
            return submit( "storeItem", bagSlot, count );
        Inventory* const pBag = findCommandBag();
        if ( pBag == nullptr )
            return true;
        setResult( _vault->deposit( *pBag, bagSlot, count ) );
        return true;
    }

    bool CommerceDemoComponent::takeItem( int32 tab, int32 slot, int32 count )
    {
        if ( isApplying() == false )
            return submit( "takeItem", tab, slot, count );
        Inventory* const pBag = findCommandBag();
        if ( pBag == nullptr )
            return true;
        setResult( _vault->withdraw( *pBag, tab, slot, count ) );
        return true;
    }

    bool CommerceDemoComponent::sendParcel( const hashed_string& destination, int32 bagSlot, int32 count )
    {
        if ( isApplying() == false )
            return submit( "sendParcel", destination, bagSlot, count );
        sendFromBag( destination, bagSlot, count, false );
        return true;
    }

    bool CommerceDemoComponent::sendParcelCollect( const hashed_string& destination, int32 bagSlot, int32 count )
    {
        if ( isApplying() == false )
            return submit( "sendParcelCollect", destination, bagSlot, count );
        sendFromBag( destination, bagSlot, count, true );
        return true;
    }

    void CommerceDemoComponent::sendFromBag( const hashed_string& destination, int32 bagSlot, int32 count, bool bCollectOnDelivery )
    {
        Inventory* const pBag = findCommandBag();
        if ( pBag != nullptr )
            setResult( _board->send( *pBag, bagSlot, count, _depotName, destination, _routeDistance, true, bCollectOnDelivery, _wallet ) );
    }

    bool CommerceDemoComponent::claimParcel( const hashed_string& place, int32 parcelID )
    {
        if ( isApplying() == false )
            return submit( "claimParcel", place, parcelID );
        setResult( _board->claim( parcelID, place, *_vault, _wallet ) );
        return true;
    }

    bool CommerceDemoComponent::acceptJob()
    {
        if ( isApplying() == false )
            return submit( "acceptJob" );
        DeliveryJobDef job{};
        job._destination = _jobDestination;
        job._currency    = _currency;
        job._reward      = _jobReward;
        job._daysLimit   = _jobDays;
        job._distance    = _jobDistance;
        setResult( _contract.accept( job ) );
        return true;
    }

    bool CommerceDemoComponent::damageCargo( int32 percent )
    {
        if ( isApplying() == false )
            return submit( "damageCargo", percent );
        _contract.damage( static_cast<float32>( percent ) / CommerceDemoComponentInternal::kPercent );
        _lastResult = hashed_string( "Ok" );
        return true;
    }

    bool CommerceDemoComponent::loadCargo( const hashed_string& carrierName )
    {
        if ( isApplying() == false )
            return submit( "loadCargo", carrierName );
        GameObjectManager* const              pManager = findMutableManager();
        GameObject* const                     pObject  = pManager != nullptr ? pManager->findGameObjectByName( carrierName ) : nullptr;
        const DeliveryCarrierComponent* const pCarrier = pObject != nullptr ? pObject->getComponent<DeliveryCarrierComponent>() : nullptr;
        setResult( _contract.load( pCarrier != nullptr ? pCarrier->makeDef() : DeliveryCarrierDef{} ) );
        return true;
    }

    bool CommerceDemoComponent::moveCargo( int32 movement )
    {
        if ( isApplying() == false )
            return submit( "moveCargo", movement );
        const bool bValid = _contract.isLoaded() && 0 <= movement && movement < static_cast<int32>( DeliveryMovement::Count );
        if ( bValid )
            _contract.setMovement( static_cast<DeliveryMovement>( movement ) );
        _lastResult = hashed_string( bValid ? "Ok" : "Refused" );
        return true;
    }

    bool CommerceDemoComponent::completeJob( const hashed_string& place )
    {
        if ( isApplying() == false )
            return submit( "completeJob", place );
        int64 paid = 0;
        setResult( _contract.complete( place, _wallet, paid ) );
        return true;
    }

    bool CommerceDemoComponent::listStall( int32 bagSlot, int32 count, int32 price )
    {
        if ( isApplying() == false )
            return submit( "listStall", bagSlot, count, price );
        Inventory* const pBag = findCommandBag();
        if ( pBag == nullptr )
            return true;
        setResult( _stall->list( *pBag, bagSlot, count, price ) );
        return true;
    }

    bool CommerceDemoComponent::collectStall()
    {
        if ( isApplying() == false )
            return submit( "collectStall" );
        setResult( _stall->collect( _wallet ) );
        return true;
    }

    bool CommerceDemoComponent::reclaimStall()
    {
        if ( isApplying() == false )
            return submit( "reclaimStall" );
        Inventory* const pBag = findCommandBag();
        if ( pBag == nullptr )
            return true;
        setResult( _stall->reclaim( *pBag ) );
        return true;
    }

    bool CommerceDemoComponent::advanceDay()
    {
        if ( isApplying() == false )
            return submit( "advanceDay" );
        runDayAdvance();
        _lastResult = hashed_string( "Ok" );
        return true;
    }

    bool CommerceDemoComponent::auctionList( int32 bagSlot, int32 startPrice, int32 buyoutPrice )
    {
        if ( isApplying() == false )
            return submit( "auctionList", bagSlot, startPrice, buyoutPrice );
        Inventory* const pBag = findCommandBag();
        if ( pBag == nullptr )
            return true;
        setResult( _auction->list( hashed_string( CommerceDemoComponentInternal::kPlayerName ), *pBag, _wallet, bagSlot, 1, startPrice, buyoutPrice ) );
        return true;
    }

    bool CommerceDemoComponent::auctionBid( const hashed_string& bidder, int32 listingID, int32 amount )
    {
        if ( isApplying() == false )
            return submit( "auctionBid", bidder, listingID, amount );
        const bool bPlayer = bidder == hashed_string( CommerceDemoComponentInternal::kPlayerName );
        setResult( _auction->bid( bidder, bPlayer ? _wallet : _npcWallet, listingID, amount ) );
        return true;
    }

    bool CommerceDemoComponent::auctionCancel( int32 listingID )
    {
        if ( isApplying() == false )
            return submit( "auctionCancel", listingID );
        setResult( _auction->cancel( hashed_string( CommerceDemoComponentInternal::kPlayerName ), listingID ) );
        return true;
    }

    bool CommerceDemoComponent::auctionClaim()
    {
        if ( isApplying() == false )
            return submit( "auctionClaim" );
        Inventory* const pBag = findCommandBag();
        if ( pBag == nullptr )
            return true;
        setResult( _auction->claim( hashed_string( CommerceDemoComponentInternal::kPlayerName ), _wallet, *pBag ) );
        return true;
    }

    bool CommerceDemoComponent::guildJoin()
    {
        if ( isApplying() == false )
            return submit( "guildJoin" );
        setResult( _guild->join( _wallet ) );
        return true;
    }

    bool CommerceDemoComponent::guildTurnIn()
    {
        if ( isApplying() == false )
            return submit( "guildTurnIn" );
        Inventory* const pBag = findCommandBag();
        if ( pBag == nullptr )
            return true;
        setResult( _guild->turnIn( *pBag, _wallet ) );
        applyGuildDiscount();
        return true;
    }

    bool CommerceDemoComponent::openBox()
    {
        if ( isApplying() == false )
            return submit( "openBox" );
        Inventory* const pBag = findCommandBag();
        if ( pBag == nullptr )
            return true;
        runOpenBox( *pBag );
        return true;
    }

    float32 CommerceDemoComponent::getBoxOdds( const hashed_string& itemID ) const
    {
        return _pBoxLoot != nullptr ? _pBoxLoot->computeDropChance( _boxTable, itemID ) * CommerceDemoComponentInternal::kPercent : 0.0f;
    }

    void CommerceDemoComponent::runOpenBox( Inventory& bag )
    {
        static const hashed_string s_lootboxRule( "commerce.lootbox" );
        if ( ContentRatingSubsystem::isAllowed( s_lootboxRule ) == false )
        {
            _lastResult = hashed_string( "AgeRestricted" ); // 확률형 상자는 나이를 확인한 기기만
            return;
        }
        if ( _boxesToday >= _boxDailyLimit )
        {
            _lastResult = hashed_string( "SoldOut" );
            return;
        }
        if ( _wallet.canAfford( _currency, _boxPrice ) == false )
        {
            _lastResult = hashed_string( "NotEnoughMoney" );
            return;
        }
        // 회차로 씨앗을 정해 리플레이 · 세이브 불러오기에서 같은 상자는 같은 것이 나온다
        DeterministicRandom32 random{ DeterministicRandom32::deriveSeed( static_cast<uint32>( _boxSeed ), static_cast<uint32>( _boxesOpened ) + 1 ) };
        ItemStackList         drops;
        if ( _pBoxLoot->roll( _boxTable, random, drops ) == false )
        {
            _lastResult = hashed_string( "Refused" );
            return;
        }
        Inventory filled = bag;
        for ( const ItemStack& stack : drops.getItems() )
        {
            if ( filled.addItem( stack._itemID, stack._count ) != stack._count )
            {
                _lastResult = hashed_string( "NoRoom" );
                return;
            }
        }
        (void)_wallet.trySpend( _currency, _boxPrice ); // 위에서 잔액을 확인했다
        for ( const ItemStack& stack : drops.getItems() )
        {
            (void)bag.addItem( stack._itemID, stack._count ); // 사본에 넣어 자리를 확인했다
        }
        ++_boxesToday;
        ++_boxesOpened;
        _lastResult = hashed_string( "Ok" );
    }

    void CommerceDemoComponent::runDayAdvance()
    {
        _shop->advanceDay();
        _bank->advanceDay();
        _partnerBank->advanceDay();
        _board->advanceDay();
        _contract.advanceDay();
        _stall->advanceDay();
        _auction->advanceDay();
        _boxesToday    = 0;
        _bShelvesDirty = SW_TRUE;
    }

    int32 CommerceDemoComponent::getCargoProgress() const
    {
        return static_cast<int32>( _contract.getProgress() * CommerceDemoComponentInternal::kPercent );
    }

    void CommerceDemoComponent::placeCargo()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const float32        progress = _contract.getProgress();
        const float3         crate    = _cargoStart + ( _cargoEnd - _cargoStart ) * progress;
        GameObject* const    pCargo   = pManager->findGameObjectByName( hashed_string( CommerceDemoComponentInternal::kCargoName ) );
        MeshComponent* const pMesh    = pCargo != nullptr ? pCargo->getComponent<MeshComponent>() : nullptr;
        if ( pMesh != nullptr )
        {
            pMesh->setLocalPosition( crate );
            pMesh->setVisible( _contract.isActive() );
        }
        // 실은 운반자만 화물 밑에서 같이 간다
        GameObject* const    pCarrier     = _contract.isLoaded() ? pManager->findGameObjectByName( _contract.getCarrier()._name ) : nullptr;
        MeshComponent* const pCarrierMesh = pCarrier != nullptr ? pCarrier->getComponent<MeshComponent>() : nullptr;
        if ( pCarrierMesh != nullptr )
            pCarrierMesh->setLocalPosition( float3( crate._x, crate._y - CommerceDemoComponentInternal::kCrateAboveCarrier, crate._z ) );
    }

    void CommerceDemoComponent::updateGame( GameSeconds frameTime )
    {
        // 화물을 지는 동료는 게임 시간으로 걷는다. 빠르기만 명령이라 재생은 같은 시간으로 같은 길을 간다
        const bool bCarrying = _contract.isActive() && _contract.getMovement() != DeliveryMovement::Stop;
        if ( bCarrying )
        {
            _contract.advance( frameTime );
            placeCargo();
        }
        // 시계에서 온 날 넘김은 명령 입구를 지나지 않는다 — 재생의 시계가 같은 날을 다시 낸다
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState != nullptr )
        {
            for ( const WorldClockEvent& event : pState->getClockEvents() )
            {
                if ( event._type == WorldClockEvent::Type::DayChanged )
                    runDayAdvance();
            }
        }
        if ( _bShelvesDirty == SW_TRUE )
            refreshShelves();
    }

    void CommerceDemoComponent::refreshShelves()
    {
        GameObjectManager* const pManager = findMutableManager();
        const ShopDef* const     pShop    = _pShops != nullptr ? _pShops->find( _shopID ) : nullptr;
        const bool               bNoScene = pManager == nullptr || pShop == nullptr;
        const bool               bNoShop  = _shop.has_value() == false || _basket.has_value() == false;
        if ( bNoScene || bNoShop )
            return;
        refreshConditionContext(); // 진열 잠금 조건을 읽는다(시계의 날 넘김은 `run` 을 지나지 않는다)
        for ( const ShopStockDef& stock : pShop->_listStock )
        {
            const int32 displayed = countDisplayed( stock._itemID.key() );
            for ( int32 index = 0;; ++index )
            {
                fixed_string<constant::buffer::kMax256> name;
                if ( formatInto( name, CommerceDemoComponentInternal::kShelfFormat, stock._itemID.key().c_str(), index ).isTruncated() )
                    break; // 잘린 이름은 다른 오브젝트를 가리킨다
                GameObject* const    pObject = pManager->findGameObjectByName( hashed_string( name.c_str() ) );
                MeshComponent* const pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
                if ( pMesh == nullptr )
                    break;
                pMesh->setVisible( displayed < 0 || index < displayed ); // 무한 재고(-1)는 늘 찬 진열이다
            }
        }
        placeCargo();
        GameObject* const    pBagObject = pManager->findGameObjectByName( hashed_string( CommerceDemoComponentInternal::kPaperBagName ) );
        MeshComponent* const pBagMesh   = pBagObject != nullptr ? pBagObject->getComponent<MeshComponent>() : nullptr;
        if ( pBagMesh != nullptr )
            pBagMesh->setVisible( _basket->getItems().isEmpty() == false );
        _bShelvesDirty = SW_FALSE;
    }

    void CommerceDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( CommerceDemoComponentInternal::kStateFormat ); // 지갑은 상태 칸이라 `reflectedAs` 가 싣는다
        if ( io.validateFilled( _shop ) == false )                // 열린 판만 카탈로그를 쥔다
            return;
        const bool bShopRead = io.optionalValue( _shop, [this]()
        { return optional<ShopManager>{
              ShopManager{ *_pShops, *_pItemCatalog }
 }; } );
        if ( bShopRead == false )
            return;
        const bool bBankRead = io.optionalValue( _bank, [this]()
        { return optional<BankAccount>{ makeBank() }; } );
        if ( bBankRead == false )
            return;
        const bool bPartnerRead = io.optionalValue( _partnerBank, [this]()
        { return optional<BankAccount>{ makeBank() }; } );
        if ( bPartnerRead == false )
            return;
        const bool bVaultRead = io.optionalValue( _vault, [this]()
        { return optional<StorageVault>{ makeVault() }; } );
        if ( bVaultRead == false )
            return;
        const bool bBoardRead = io.optionalValue( _board, [this]()
        { return optional<ParcelTracker>{ makeBoard() }; } );
        if ( bBoardRead == false )
            return;
        const bool bStallRead = io.optionalValue( _stall, [this]()
        { return optional<PlayerStall>{ makeStall() }; } );
        if ( bStallRead == false )
            return;
        const bool bAuctionRead = io.optionalValue( _auction, [this]()
        { return optional<AuctionHouse>{ makeAuction() }; } );
        if ( bAuctionRead == false )
            return;
        const bool bGuildRead = io.optionalValue( _guild, [this]()
        { return optional<NPCGuild>{ makeGuild() }; } );
        if ( bGuildRead == false )
            return;
        const bool bBasketRead = io.optionalValue( _basket, [this]()
        { return optional<ShoppingBasket>{ ShoppingBasket{ _shopID } }; } );
        if ( bBasketRead == false )
            return;
        io.value( _contract );
        io.value( _boxesToday );
        io.value( _boxesOpened );
        if ( io.isReading() )
            _bShelvesDirty = SW_TRUE;
    }
} // namespace sw
