/**
 * @file CommerceDemoComponent.cpp
 * @brief 상점 · 진열대 · 은행 · 창고 · 택배 · 배달 의뢰 · 노점 · 거래소 시연입니다. 같은 씬 캐릭터의 가방 위에 규칙 객체들을 한 지갑으로 묶습니다.
 * @details 시나리오: `dev/automation/testbed/commerce.scenario.xml`. 조작은 개발 명령 `exec <오브젝트> <함수> …` 이고 모두 명령 입구(`ControlSystem::acceptCommand`)를 지나 리플레이에 실립니다.
 *          진열대는 이름이 `Shelf_<아이템>_<번호>` 인 오브젝트이며 보이는 수는 가게 재고에서 바구니 몫을 뺀 값입니다. 종이가방은 `PaperBag` 오브젝트입니다.
 */
#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/CommerceDemoComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/ICommandable.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/AuctionHouse.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/BankAccount.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/DeliveryBoard.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/PlayerStall.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ShoppingBasket.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Samples/Hub/FeatureDemo/DeliveryCarrierComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        struct CommerceDemoInternal
        {
            static constexpr FormatDesc  kStateFormat{ "CMDM" };
            static constexpr int32       kMaxNameBytes       = 64;
            static constexpr float32     kPercent            = 100.0f;
            static constexpr const utf8* kPaperBagName       = "PaperBag";
            static constexpr const utf8* kCargoName          = "CargoCrate"; ///< 동료가 지는 배달 화물
            static constexpr float32     kCrateAboveCarrier  = 0.4f;         ///< 화물 상자가 운반자 위에 얹힌 높이
            static constexpr const utf8* kShopPanel          = "Shop";
            static constexpr const utf8* kStoragePanel       = "Storage";
            static constexpr const utf8* kPostPanel          = "Post";
            static constexpr const utf8* kAuctionPanel       = "Auction";
            static constexpr const utf8* kGuildPanel         = "Guild";
            static constexpr const utf8* kBoxPanel           = "Boxes";
            static constexpr int32       kBankStep           = 10; ///< 창구 단추 한 번의 금액
            static constexpr const utf8* kShelfFormat        = "Shelf_%#_%#";
            static constexpr const utf8* kPlayerName         = "Player"; ///< 거래소의 판매자 · 입찰자 이름
            static constexpr int32       kMaxAuctionListings = 3;
            static constexpr int32       kAuctionHistory     = 16;
        };
    } // namespace

    CommerceDemoComponent::CommerceDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pBoxLoot{}
        , _pShops{}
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
        , _counterKind{}
        , _counterPlace{}
        , _bShelvesDirty{ SW_TRUE }
        , _conditionContext{}
    {
    }

    CommerceDemoComponent::~CommerceDemoComponent() = default;

    bool CommerceDemoComponent::selectCounter( const hashed_string& kind, const hashed_string& place )
    {
        if ( isStarted() == false )
            return false;
        _counterKind  = kind;
        _counterPlace = place;
        vector<CommerceCounterRow> listRow;
        buildCounter( listRow );
        return listRow.empty() == false;
    }

    bool CommerceDemoComponent::pickRow( int32 row )
    {
        vector<CommerceCounterRow> listRow;
        buildCounter( listRow ); // 누른 때의 상태로 줄과 명령을 다시 맞춘다
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        if ( bInRange == false || listRow[static_cast<size_t>( row )]._bEnabled == false )
            return false;
        const CommerceCommand command = _listCounterCommand[static_cast<size_t>( row )];
        return submit( command._op, command._name, command._first, command._second, command._third ); // 거절된 까닭은 `Commerce.LastResult` 다
    }

    string CommerceDemoComponent::describePanelRow( int32 row ) const
    {
        const bool bInRange = 0 <= row && row < static_cast<int32>( _listCounterRow.size() );
        return bInRange ? _listCounterRow[static_cast<size_t>( row )]._label : string{};
    }

    void CommerceDemoComponent::addHeaderRow( string label )
    {
        _listCounterRow.push_back( CommerceCounterRow{ std::move( label ), false } );
        _listCounterCommand.push_back( CommerceCommand{} );
    }

    void CommerceDemoComponent::addCommandRow( string label, CommerceOp op, const hashed_string& name, int32 first, int32 second, int32 third )
    {
        _listCounterRow.push_back( CommerceCounterRow{ std::move( label ), true } );
        CommerceCommand command{};
        command._op     = op;
        command._name   = name;
        command._first  = first;
        command._second = second;
        command._third  = third;
        _listCounterCommand.push_back( command );
    }

    void CommerceDemoComponent::buildCounter( vector<CommerceCounterRow>& outListRow )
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
        title.appendFormat( "%#   %# %#   %#", _counterKind.c_str(), getGold(), _currency.c_str(), _lastResult.c_str() );
        addHeaderRow( string( title.view() ) );
        if ( _counterKind == hashed_string( CommerceDemoInternal::kShopPanel ) )
            buildShopCounter( bag, *pCharacter );
        else if ( _counterKind == hashed_string( CommerceDemoInternal::kStoragePanel ) )
            buildStorageCounter( bag );
        else if ( _counterKind == hashed_string( CommerceDemoInternal::kPostPanel ) )
            buildPostCounter( bag );
        else if ( _counterKind == hashed_string( CommerceDemoInternal::kAuctionPanel ) )
            buildAuctionCounter( bag );
        else if ( _counterKind == hashed_string( CommerceDemoInternal::kGuildPanel ) )
            buildGuildCounter();
        else if ( _counterKind == hashed_string( CommerceDemoInternal::kBoxPanel ) )
            buildBoxCounter();
        outListRow = _listCounterRow;
    }

    void CommerceDemoComponent::buildShopCounter( const Inventory& bag, const CharacterEquipmentComponent& character )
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
            addCommandRow( string( line.view() ), CommerceOp::Pick, itemID, 1, 0, 0 );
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
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "In basket: %# x %#", itemID.c_str(), picked );
            addCommandRow( string( line.view() ), CommerceOp::ReturnItem, itemID, 1, 0, 0 );
        }
        if ( _basket->getItems().isEmpty() == false )
        {
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "Checkout   total %#", total );
            addCommandRow( string( line.view() ), CommerceOp::Checkout, hashed_string{}, 0, 0, 0 );
        }
    }

    void CommerceDemoComponent::buildStorageCounter( const Inventory& bag )
    {
        constexpr int32                          kStep = CommerceDemoInternal::kBankStep;
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "Savings %#   Debt %#", getSavings(), getDebt() );
        addHeaderRow( string( line.view() ) );
        addCommandRow( "Deposit 10", CommerceOp::Deposit, hashed_string{}, kStep, 0, 0 );
        addCommandRow( "Withdraw 10", CommerceOp::Withdraw, hashed_string{}, kStep, 0, 0 );
        addCommandRow( "Borrow 10", CommerceOp::Borrow, hashed_string{}, kStep, 0, 0 );
        addCommandRow( "Repay 10", CommerceOp::Repay, hashed_string{}, kStep, 0, 0 );
        addCommandRow( "Buy storage tab", CommerceOp::BuyTab, hashed_string{}, 0, 0, 0 );
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot* const pPiece = bag.findFilledSlot( slot );
            if ( pPiece == nullptr )
                continue;
            line.clear();
            line.appendFormat( "Store: %# x %#", pPiece->_itemID.c_str(), pPiece->_count );
            addCommandRow( string( line.view() ), CommerceOp::StoreItem, pPiece->_itemID, slot, pPiece->_count, 0 );
        }
        for ( int32 tab = 0; tab < _vault->getTabCount(); ++tab )
        {
            const Inventory& content = _vault->getTab( tab );
            for ( int32 slot = 0; slot < content.getSlotCount(); ++slot )
            {
                const InventorySlot* const pPiece = content.findFilledSlot( slot );
                if ( pPiece == nullptr )
                    continue;
                line.clear();
                line.appendFormat( "Take (tab %#): %# x %#", tab, pPiece->_itemID.c_str(), pPiece->_count );
                addCommandRow( string( line.view() ), CommerceOp::TakeItem, pPiece->_itemID, tab, slot, pPiece->_count );
            }
        }
        // 송금 줄은 맨 뒤에 둔다(앞줄의 번호가 유지된다)
        line.clear();
        line.appendFormat( "Transfer 10 to partner   partner savings %#", getPartnerSavings() );
        addCommandRow( string( line.view() ), CommerceOp::Transfer, hashed_string{}, kStep, 0, 0 );
    }

    void CommerceDemoComponent::buildPostCounter( const Inventory& bag )
    {
        StringBuilder<constant::buffer::kMax256> line;
        for ( const DeliveryParcel& parcel : _board->getParcels() )
        {
            line.clear();
            line.appendFormat( "Parcel %# to %#   days %#   due %#%#", parcel._id, parcel._destination.c_str(), parcel._daysLeft, parcel._feeDue,
                               parcel._bReturned == SW_TRUE ? "   returned" : "" );
            addCommandRow( string( line.view() ), CommerceOp::ClaimParcel, _counterPlace, parcel._id, 0, 0 ); // 도착지가 아니면 `NotHere` 다
        }
        if ( _contract.isActive() )
        {
            // 적재 표시: 동료가 지는 화물의 상태 · 남은 날
            line.clear();
            line.appendFormat( "Cargo %# percent on carrier   days left %#   to %#", getCargoPercent(), _contract.getDaysLeft(), _contract.getJob()._destination.c_str() );
            addCommandRow( string( line.view() ), CommerceOp::CompleteJob, _counterPlace, 0, 0, 0 );
            if ( _contract.isLoaded() )
            {
                line.clear();
                line.appendFormat( "Walk %#   route %# percent", _contract.getCarrier()._name.c_str(), getCargoProgress() );
                addCommandRow( string( line.view() ), CommerceOp::MoveCargo, hashed_string{}, static_cast<int32>( DeliveryMovement::Walk ), 0, 0 );
                addCommandRow( "Run (damages cargo)", CommerceOp::MoveCargo, hashed_string{}, static_cast<int32>( DeliveryMovement::Run ), 0, 0 );
                addCommandRow( "Stop", CommerceOp::MoveCargo, hashed_string{}, static_cast<int32>( DeliveryMovement::Stop ), 0, 0 );
            }
            else
            {
                for ( const hashed_string& carrierName : { _companionName, _cartName } )
                {
                    line.clear();
                    line.appendFormat( "Load cargo on %#", carrierName.c_str() );
                    addCommandRow( string( line.view() ), CommerceOp::LoadCargo, carrierName, 0, 0, 0 );
                }
            }
        }
        else
        {
            addCommandRow( "Take delivery job", CommerceOp::AcceptJob, hashed_string{}, 0, 0, 0 );
        }
        if ( countAuctionMail() > 0 )
        {
            line.clear();
            line.appendFormat( "Claim %# auction mail", countAuctionMail() );
            addCommandRow( string( line.view() ), CommerceOp::AuctionClaim, hashed_string{}, 0, 0, 0 );
        }
        if ( _counterPlace != _depotName )
            return; // 소포는 발송지 창구에서만 부친다
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot* const pPiece = bag.findFilledSlot( slot );
            if ( pPiece == nullptr )
                continue;
            line.clear();
            line.appendFormat( "Send %# x %# to %#", pPiece->_itemID.c_str(), pPiece->_count, _jobDestination.c_str() );
            addCommandRow( string( line.view() ), CommerceOp::SendParcel, _jobDestination, slot, pPiece->_count, 0 );
            line.clear();
            line.appendFormat( "Send %# x %# to %#   collect on delivery", pPiece->_itemID.c_str(), pPiece->_count, _jobDestination.c_str() );
            addCommandRow( string( line.view() ), CommerceOp::SendParcel, _jobDestination, slot, pPiece->_count, 1 );
        }
    }

    void CommerceDemoComponent::buildAuctionCounter( const Inventory& bag )
    {
        StringBuilder<constant::buffer::kMax256> line;
        const hashed_string                      player( CommerceDemoInternal::kPlayerName );
        for ( const AuctionListing& listing : _auction->getListings() )
        {
            line.clear();
            line.appendFormat( "%# x %#   bid %#   buyout %#   avg %#   days %#", listing._piece._itemID.c_str(), listing._piece._count, listing._bid, listing._buyoutPrice,
                               _auction->computeAveragePrice( listing._piece._itemID ), listing._daysLeft );
            if ( listing._seller == player )
                addCommandRow( string( line.view() ), CommerceOp::AuctionCancel, listing._piece._itemID, listing._id, 0, 0 );
            else
                addCommandRow( string( line.view() ), CommerceOp::AuctionBid, player, listing._id, static_cast<int32>( _auction->computeMinBid( listing ) ), 0 );
        }
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot* const pPiece = bag.findFilledSlot( slot );
            const ItemDef* const       pItem  = pPiece != nullptr ? bag.getCatalog().find( pPiece->_itemID ) : nullptr;
            if ( pItem == nullptr || pItem->_bBound )
                continue;
            const int32 start = pItem->_value > 0 ? pItem->_value : 1;
            line.clear();
            line.appendFormat( "Sell %#   start %#   buyout %#", pPiece->_itemID.c_str(), start, start * 2 );
            addCommandRow( string( line.view() ), CommerceOp::AuctionList, pPiece->_itemID, slot, start, start * 2 );
        }
        if ( countAuctionMail() > 0 )
            addCommandRow( "Claim mail", CommerceOp::AuctionClaim, hashed_string{}, 0, 0, 0 );
    }

    void CommerceDemoComponent::buildGuildCounter()
    {
        const NPCGuildRules& rules = _guild->getRules();
        if ( _guild->isMember() == false )
        {
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "Join the guild   fee %#", rules._joinFee );
            addCommandRow( string( line.view() ), CommerceOp::GuildJoin, hashed_string{}, 0, 0, 0 );
            return;
        }
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "Rank %#/%#   reputation %#   shop discount %# percent", _guild->getRank(), rules._maxRank, _guild->getReputation(), _guild->getDiscountPercent() );
        addHeaderRow( string( line.view() ) );
        line.clear();
        line.appendFormat( "Commission: bring %# x %#   reward %#", rules._commissionItem.c_str(), rules._commissionCount, rules._commissionReward );
        addCommandRow( string( line.view() ), CommerceOp::GuildTurnIn, rules._commissionItem, 0, 0, 0 );
    }

    void CommerceDemoComponent::buildBoxCounter()
    {
        const LootTableDef* const pTable = _pBoxLoot->find( _boxTable );
        if ( pTable == nullptr )
            return;
        // 확률 표시: 살 때 굴리는 표의 가중치에서 그대로 셈한다
        for ( const LootEntry& entry : pTable->_listEntry )
        {
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "%#   %# percent", entry._itemID.c_str(), getBoxOdds( entry._itemID ) );
            addHeaderRow( string( line.view() ) );
        }
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "Open box   price %#   today %#/%#", _boxPrice, _boxesToday, _boxDailyLimit );
        addCommandRow( string( line.view() ), CommerceOp::OpenBox, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::startGame()
    {
        if ( acquireRequired( _shopsPath, _pShops ) == false )
            return false;
        if ( acquireRequired( _boxLootPath, _pBoxLoot ) == false )
            return false;
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr || pState->isInitialized() == false )
        {
            SW_LOG_ERROR_ID( "CommerceDemo.NoGameState", "Commerce demo needs an open GameStateComponent in front of it for the game date" );
            return false;
        }
        _boxesToday  = 0;
        _boxesOpened = 0;
        _shop        = makeShop();
        // 카탈로그에 있어도 가게 관리자가 열지 않은 가게(되파는 값보다 싸게 파는 진열)는 상태가 없다
        if ( _shop.has_value() == false || _shop->findRuntime( _shopID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "CommerceDemo.NoItemsOrShop", "Commerce demo needs the item catalog (AppearanceDatabase) and the shop '%#' in %#", _shopID.c_str(), _shopsPath.c_str() );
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

    optional<ShopManager> CommerceDemoComponent::makeShop() const
    {
        const AppearanceDatabase* const pDatabase = game::findSubsystem<AppearanceDatabase>();
        if ( _pShops == nullptr || pDatabase == nullptr )
            return nullopt;
        return ShopManager{ *_pShops, pDatabase->requireItemCatalog() };
    }

    optional<StorageVault> CommerceDemoComponent::makeVault() const
    {
        const AppearanceDatabase* const pDatabase = game::findSubsystem<AppearanceDatabase>();
        if ( pDatabase == nullptr )
            return nullopt;
        StorageVaultDesc desc{};
        desc._currency    = _currency;
        desc._tabPrice    = _tabPrice;
        desc._slotsPerTab = _slotsPerTab;
        desc._maxTabs     = _maxTabs;
        return StorageVault{ pDatabase->requireItemCatalog(), desc };
    }

    optional<PlayerStall> CommerceDemoComponent::makeStall() const
    {
        const AppearanceDatabase* const pDatabase = game::findSubsystem<AppearanceDatabase>();
        if ( pDatabase == nullptr )
            return nullopt;
        StallDesc desc{};
        desc._currency          = _currency;
        desc._maxListings       = _maxListings;
        desc._commissionPercent = _commissionPercent;
        desc._expiryDays        = _expiryDays;
        return PlayerStall{ pDatabase->requireItemCatalog(), desc };
    }

    optional<AuctionHouse> CommerceDemoComponent::makeAuction() const
    {
        const AppearanceDatabase* const pDatabase = game::findSubsystem<AppearanceDatabase>();
        if ( pDatabase == nullptr )
            return nullopt;
        AuctionRules rules{};
        rules._currency             = _currency;
        rules._maxListingsPerSeller = CommerceDemoInternal::kMaxAuctionListings;
        rules._durationDays         = _auctionDays;
        rules._depositPercent       = _auctionDepositPercent;
        rules._commissionPercent    = _auctionCommissionPercent;
        rules._historyLimit         = CommerceDemoInternal::kAuctionHistory;
        return AuctionHouse{ pDatabase->requireItemCatalog(), rules };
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
        const float32 buy = 1.0f - static_cast<float32>( _guild->getDiscountPercent() ) / CommerceDemoInternal::kPercent;
        if ( _shop->setPriceModifier( _shopID, buy, 1.0f ) == false )
            _lastResult = hashed_string( "DiscountRefused" ); // 되파는 값보다 싸지는 할인은 가게가 거절한다
    }

    BankAccount CommerceDemoComponent::makeBank() const
    {
        BankTerms terms{};
        terms._currency    = _currency;
        terms._loanLimit   = _loanLimit;
        terms._depositRate = _depositRate;
        terms._loanRate    = _loanRate;
        return BankAccount{ terms };
    }

    DeliveryBoard CommerceDemoComponent::makeBoard() const
    {
        DeliveryRates rates{};
        rates._currency       = _currency;
        rates._baseFee        = _baseFee;
        rates._feePerDistance = _feePerDistance;
        rates._distancePerDay = _distancePerDay;
        return DeliveryBoard{ rates };
    }

    int32 CommerceDemoComponent::countDisplayed( const hashed_string& itemID ) const
    {
        return _shop.has_value() && _basket.has_value() ? _basket->getDisplayedCount( *_shop, itemID ) : 0;
    }

    int32 CommerceDemoComponent::getCargoPercent() const
    {
        return _contract.isActive() ? static_cast<int32>( _contract.getCondition() * CommerceDemoInternal::kPercent + 0.5f ) : 0;
    }

    bool CommerceDemoComponent::submit( CommerceOp op, const hashed_string& name, int32 first, int32 second, int32 third )
    {
        const string_view text      = name.view();
        const bool        bTooLong  = text.size() > static_cast<size_t>( CommerceDemoInternal::kMaxNameBytes );
        const bool        bNotReady = isStarted() == false;
        if ( bNotReady || bTooLong )
            return false;
        CommerceCommand command{};
        command._op     = op;
        command._name   = name;
        command._first  = first;
        command._second = second;
        command._third  = third;
        BitWriter bytes;
        bytes.writeVarUint( static_cast<uint64>( op ) );
        bytes.writeVarInt( first );
        bytes.writeVarInt( second );
        bytes.writeVarInt( third );
        bytes.writeBlob( reinterpret_cast<const uint8*>( text.data() ), static_cast<int32>( text.size() ) );
        return ControlSystem::acceptCommand( getOwner(), bytes, [this, &command]( const AcceptedGameCommand& accepted )
        { run( command, accepted ); } );
    }

    void CommerceDemoComponent::receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted )
    {
        CommerceCommand command{};
        const uint32    op = reader.readVarUint<uint32>();
        command._first     = reader.readVarInt<int32>();
        command._second    = reader.readVarInt<int32>();
        command._third     = reader.readVarInt<int32>();
        vector<uint8> nameBytes;
        const bool    bNameRead = reader.readBlob( nameBytes, CommerceDemoInternal::kMaxNameBytes );
        const bool    bBroken   = bNameRead == false || reader.hasFailed() || op >= static_cast<uint32>( CommerceOp::Count );
        if ( bBroken || isStarted() == false )
        {
            SW_LOG_ERROR_ID( "CommerceDemo.RecordedCommandSkipped", "A recorded commerce command could not be replayed (broken bytes or the demo has not started)" );
            return;
        }
        command._op   = static_cast<CommerceOp>( op );
        command._name = hashed_string( string_view( reinterpret_cast<const utf8*>( nameBytes.data() ), nameBytes.size() ) );
        run( command, accepted );
    }

    void CommerceDemoComponent::run( const CommerceCommand& command, const AcceptedGameCommand& accepted )
    {
        _bShelvesDirty = SW_TRUE;
        refreshConditionContext();
        switch ( command._op )
        {
            case CommerceOp::Talk:
            {
                talkToShop();
                break;
            }
            case CommerceOp::Pick:
            {
                _lastResult = hashed_string( _basket->pick( *_shop, command._name, command._first ) ? "Ok" : "Refused" );
                break;
            }
            case CommerceOp::ReturnItem:
            {
                _lastResult = hashed_string( _basket->returnItem( command._name, command._first ) ? "Ok" : "Refused" );
                break;
            }
            case CommerceOp::Deposit:
            {
                setResult( _bank->deposit( _wallet, command._first ) );
                break;
            }
            case CommerceOp::Withdraw:
            {
                setResult( _bank->withdraw( _wallet, command._first ) );
                break;
            }
            case CommerceOp::Borrow:
            {
                setResult( _bank->borrow( _wallet, command._first ) );
                break;
            }
            case CommerceOp::Repay:
            {
                setResult( _bank->repay( _wallet, command._first ) );
                break;
            }
            case CommerceOp::BuyTab:
            {
                setResult( _vault->buyTab( _wallet ) );
                break;
            }
            case CommerceOp::ClaimParcel:
            {
                setResult( _board->claim( command._first, command._name, *_vault, _wallet ) );
                break;
            }
            case CommerceOp::AcceptJob:
            {
                DeliveryJobDef job{};
                job._destination = _jobDestination;
                job._currency    = _currency;
                job._reward      = _jobReward;
                job._daysLimit   = _jobDays;
                job._distance    = _jobDistance;
                setResult( _contract.accept( job ) );
                break;
            }
            case CommerceOp::LoadCargo:
            {
                GameObjectManager* const              pManager = findMutableManager();
                GameObject* const                     pObject  = pManager != nullptr ? pManager->findGameObjectByName( command._name ) : nullptr;
                const DeliveryCarrierComponent* const pCarrier = pObject != nullptr ? pObject->getComponent<DeliveryCarrierComponent>() : nullptr;
                setResult( _contract.load( pCarrier != nullptr ? pCarrier->makeDef() : DeliveryCarrierDef{} ) );
                break;
            }
            case CommerceOp::MoveCargo:
            {
                const bool bValid = _contract.isLoaded() && 0 <= command._first && command._first < static_cast<int32>( DeliveryMovement::Count );
                if ( bValid )
                    _contract.setMovement( static_cast<DeliveryMovement>( command._first ) );
                _lastResult = hashed_string( bValid ? "Ok" : "Refused" );
                break;
            }
            case CommerceOp::DamageCargo:
            {
                _contract.damage( static_cast<float32>( command._first ) / CommerceDemoInternal::kPercent );
                _lastResult = hashed_string( "Ok" );
                break;
            }
            case CommerceOp::CompleteJob:
            {
                int64 paid = 0;
                setResult( _contract.complete( command._name, _wallet, paid ) );
                break;
            }
            case CommerceOp::CollectStall:
            {
                setResult( _stall->collect( _wallet ) );
                break;
            }
            case CommerceOp::AdvanceDay:
            {
                runDayAdvance();
                _lastResult = hashed_string( "Ok" );
                break;
            }
            case CommerceOp::Transfer:
            {
                setResult( _bank->transferTo( *_partnerBank, command._first ) );
                break;
            }
            case CommerceOp::AuctionBid:
            {
                const bool bPlayer = command._name == hashed_string( CommerceDemoInternal::kPlayerName );
                setResult( _auction->bid( command._name, bPlayer ? _wallet : _npcWallet, command._first, command._second ) );
                break;
            }
            case CommerceOp::AuctionCancel:
            {
                setResult( _auction->cancel( hashed_string( CommerceDemoInternal::kPlayerName ), command._first ) );
                break;
            }
            case CommerceOp::GuildJoin:
            {
                setResult( _guild->join( _wallet ) );
                break;
            }
            case CommerceOp::Checkout:
            case CommerceOp::GuildTurnIn:
            case CommerceOp::OpenBox:
            case CommerceOp::StoreItem:
            case CommerceOp::TakeItem:
            case CommerceOp::SendParcel:
            case CommerceOp::ListStall:
            case CommerceOp::ReclaimStall:
            case CommerceOp::AuctionList:
            case CommerceOp::AuctionClaim:
            {
                GameObjectManager* const           pManager   = findMutableManager();
                CharacterEquipmentComponent* const pCharacter = pManager != nullptr ? CharacterEquipmentComponent::findStarted( *pManager, _characterName ) : nullptr;
                Inventory* const                   pBag       = pCharacter != nullptr ? pCharacter->getMutableBag( accepted ) : nullptr;
                if ( pBag == nullptr )
                    _lastResult = hashed_string( "NoCharacter" );
                else
                    runWithBag( command, *pBag );
                break;
            }
            case CommerceOp::Count:
            {
                break; // 명령이 아니다
            }
        }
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

    void CommerceDemoComponent::talkToShop()
    {
        GameObjectManager* const           pManager    = findMutableManager();
        CharacterEquipmentComponent* const pCharacter  = pManager != nullptr ? CharacterEquipmentComponent::findStarted( *pManager, _characterName ) : nullptr;
        ReputationComponent* const         pReputation = pCharacter != nullptr ? pCharacter->getOwner().getComponent<ReputationComponent>() : nullptr;
        if ( pReputation == nullptr || pReputation->isOpen() == false )
        {
            _lastResult = hashed_string( "NoReputation" );
            return;
        }
        // 날은 가게가 지낸 날 수다(시계의 날 넘김과 `advanceDay` 명령이 함께 올린다)
        setResult( pReputation->requireReputation().perform( _shopFaction, hashed_string{ "talk" }, _shop->findRuntime( _shopID )->_dayCount, hashed_string{} ) );
    }

    bool CommerceDemoComponent::talk()
    {
        return submit( CommerceOp::Talk, hashed_string{}, 0, 0, 0 );
    }

    void CommerceDemoComponent::runWithBag( const CommerceCommand& command, Inventory& bag )
    {
        switch ( command._op )
        {
            case CommerceOp::Checkout:
            {
                setResult( _basket->checkout( *_shop, _wallet, bag ) );
                break;
            }
            case CommerceOp::StoreItem:
            {
                setResult( _vault->deposit( bag, command._first, command._second ) );
                break;
            }
            case CommerceOp::TakeItem:
            {
                setResult( _vault->withdraw( bag, command._first, command._second, command._third ) );
                break;
            }
            case CommerceOp::SendParcel:
            {
                const bool bCollectOnDelivery = command._third != 0;
                setResult( _board->send( bag, command._first, command._second, _depotName, command._name, _routeDistance, true, bCollectOnDelivery, _wallet ) );
                break;
            }
            case CommerceOp::ListStall:
            {
                setResult( _stall->list( bag, command._first, command._second, command._third ) );
                break;
            }
            case CommerceOp::ReclaimStall:
            {
                setResult( _stall->reclaim( bag ) );
                break;
            }
            case CommerceOp::AuctionList:
            {
                setResult( _auction->list( hashed_string( CommerceDemoInternal::kPlayerName ), bag, _wallet, command._first, 1, command._second, command._third ) );
                break;
            }
            case CommerceOp::AuctionClaim:
            {
                setResult( _auction->claim( hashed_string( CommerceDemoInternal::kPlayerName ), _wallet, bag ) );
                break;
            }
            case CommerceOp::GuildTurnIn:
            {
                setResult( _guild->turnIn( bag, _wallet ) );
                applyGuildDiscount();
                break;
            }
            case CommerceOp::OpenBox:
            {
                runOpenBox( bag );
                break;
            }
            case CommerceOp::Pick:
            case CommerceOp::ReturnItem:
            case CommerceOp::Deposit:
            case CommerceOp::Withdraw:
            case CommerceOp::Borrow:
            case CommerceOp::Repay:
            case CommerceOp::BuyTab:
            case CommerceOp::ClaimParcel:
            case CommerceOp::AcceptJob:
            case CommerceOp::DamageCargo:
            case CommerceOp::CompleteJob:
            case CommerceOp::CollectStall:
            case CommerceOp::AdvanceDay:
            case CommerceOp::AuctionBid:
            case CommerceOp::AuctionCancel:
            case CommerceOp::GuildJoin:
            case CommerceOp::Transfer:
            case CommerceOp::MoveCargo:
            case CommerceOp::LoadCargo:
            case CommerceOp::Talk:
            case CommerceOp::Count:
            {
                break; // 가방이 필요 없는 명령은 `run` 이 처리한다
            }
        }
    }

    bool CommerceDemoComponent::pick( const hashed_string& itemID, int32 count )
    {
        return submit( CommerceOp::Pick, itemID, count, 0, 0 );
    }

    bool CommerceDemoComponent::returnItem( const hashed_string& itemID, int32 count )
    {
        return submit( CommerceOp::ReturnItem, itemID, count, 0, 0 );
    }

    bool CommerceDemoComponent::checkout()
    {
        return submit( CommerceOp::Checkout, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::deposit( int32 amount )
    {
        return submit( CommerceOp::Deposit, hashed_string{}, amount, 0, 0 );
    }

    bool CommerceDemoComponent::withdraw( int32 amount )
    {
        return submit( CommerceOp::Withdraw, hashed_string{}, amount, 0, 0 );
    }

    bool CommerceDemoComponent::borrow( int32 amount )
    {
        return submit( CommerceOp::Borrow, hashed_string{}, amount, 0, 0 );
    }

    bool CommerceDemoComponent::repay( int32 amount )
    {
        return submit( CommerceOp::Repay, hashed_string{}, amount, 0, 0 );
    }

    bool CommerceDemoComponent::transfer( int32 amount )
    {
        return submit( CommerceOp::Transfer, hashed_string{}, amount, 0, 0 );
    }

    bool CommerceDemoComponent::buyTab()
    {
        return submit( CommerceOp::BuyTab, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::storeItem( int32 bagSlot, int32 count )
    {
        return submit( CommerceOp::StoreItem, hashed_string{}, bagSlot, count, 0 );
    }

    bool CommerceDemoComponent::takeItem( int32 tab, int32 slot, int32 count )
    {
        return submit( CommerceOp::TakeItem, hashed_string{}, tab, slot, count );
    }

    bool CommerceDemoComponent::sendParcel( const hashed_string& destination, int32 bagSlot, int32 count )
    {
        return submit( CommerceOp::SendParcel, destination, bagSlot, count, 0 );
    }

    bool CommerceDemoComponent::claimParcel( const hashed_string& place, int32 parcelID )
    {
        return submit( CommerceOp::ClaimParcel, place, parcelID, 0, 0 );
    }

    bool CommerceDemoComponent::acceptJob()
    {
        return submit( CommerceOp::AcceptJob, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::damageCargo( int32 percent )
    {
        return submit( CommerceOp::DamageCargo, hashed_string{}, percent, 0, 0 );
    }

    bool CommerceDemoComponent::loadCargo( const hashed_string& carrierName )
    {
        return submit( CommerceOp::LoadCargo, carrierName, 0, 0, 0 );
    }

    bool CommerceDemoComponent::moveCargo( int32 movement )
    {
        return submit( CommerceOp::MoveCargo, hashed_string{}, movement, 0, 0 );
    }

    bool CommerceDemoComponent::completeJob( const hashed_string& place )
    {
        return submit( CommerceOp::CompleteJob, place, 0, 0, 0 );
    }

    bool CommerceDemoComponent::listStall( int32 bagSlot, int32 count, int32 price )
    {
        return submit( CommerceOp::ListStall, hashed_string{}, bagSlot, count, price );
    }

    bool CommerceDemoComponent::collectStall()
    {
        return submit( CommerceOp::CollectStall, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::reclaimStall()
    {
        return submit( CommerceOp::ReclaimStall, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::advanceDay()
    {
        return submit( CommerceOp::AdvanceDay, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::auctionList( int32 bagSlot, int32 startPrice, int32 buyoutPrice )
    {
        return submit( CommerceOp::AuctionList, hashed_string{}, bagSlot, startPrice, buyoutPrice );
    }

    bool CommerceDemoComponent::auctionBid( const hashed_string& bidder, int32 listingID, int32 amount )
    {
        return submit( CommerceOp::AuctionBid, bidder, listingID, amount, 0 );
    }

    bool CommerceDemoComponent::auctionCancel( int32 listingID )
    {
        return submit( CommerceOp::AuctionCancel, hashed_string{}, listingID, 0, 0 );
    }

    bool CommerceDemoComponent::auctionClaim()
    {
        return submit( CommerceOp::AuctionClaim, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::guildJoin()
    {
        return submit( CommerceOp::GuildJoin, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::guildTurnIn()
    {
        return submit( CommerceOp::GuildTurnIn, hashed_string{}, 0, 0, 0 );
    }

    bool CommerceDemoComponent::openBox()
    {
        return submit( CommerceOp::OpenBox, hashed_string{}, 0, 0, 0 );
    }

    float32 CommerceDemoComponent::getBoxOdds( const hashed_string& itemID ) const
    {
        return _pBoxLoot != nullptr ? _pBoxLoot->computeDropChance( _boxTable, itemID ) * CommerceDemoInternal::kPercent : 0.0f;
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
        return static_cast<int32>( _contract.getProgress() * CommerceDemoInternal::kPercent );
    }

    void CommerceDemoComponent::placeCargo()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const float32        progress = _contract.getProgress();
        const float3         crate    = _cargoStart + ( _cargoEnd - _cargoStart ) * progress;
        GameObject* const    pCargo   = pManager->findGameObjectByName( hashed_string( CommerceDemoInternal::kCargoName ) );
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
            pCarrierMesh->setLocalPosition( float3( crate._x, crate._y - CommerceDemoInternal::kCrateAboveCarrier, crate._z ) );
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
                if ( event._kind == WorldClockEvent::Kind::DayChanged )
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
                if ( formatInto( name, CommerceDemoInternal::kShelfFormat, stock._itemID.key().c_str(), index ).isTruncated() )
                    break; // 잘린 이름은 다른 오브젝트를 가리킨다
                GameObject* const    pObject = pManager->findGameObjectByName( hashed_string( name.c_str() ) );
                MeshComponent* const pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
                if ( pMesh == nullptr )
                    break;
                pMesh->setVisible( displayed < 0 || index < displayed ); // 무한 재고(-1)는 늘 찬 진열이다
            }
        }
        placeCargo();
        GameObject* const    pBagObject = pManager->findGameObjectByName( hashed_string( CommerceDemoInternal::kPaperBagName ) );
        MeshComponent* const pBagMesh   = pBagObject != nullptr ? pBagObject->getComponent<MeshComponent>() : nullptr;
        if ( pBagMesh != nullptr )
            pBagMesh->setVisible( _basket->getItems().isEmpty() == false );
        _bShelvesDirty = SW_FALSE;
    }

    void CommerceDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( CommerceDemoInternal::kStateFormat ); // 지갑은 상태 칸이라 `reflectedAs` 가 싣는다
        const bool bShopRead = io.valueMade( _shop, [this]()
        { return makeShop(); } );
        if ( bShopRead == false )
            return;
        const bool bBankRead = io.valueMade( _bank, [this]()
        { return optional<BankAccount>{ makeBank() }; } );
        if ( bBankRead == false )
            return;
        const bool bPartnerRead = io.valueMade( _partnerBank, [this]()
        { return optional<BankAccount>{ makeBank() }; } );
        if ( bPartnerRead == false )
            return;
        const bool bVaultRead = io.valueMade( _vault, [this]()
        { return makeVault(); } );
        if ( bVaultRead == false )
            return;
        const bool bBoardRead = io.valueMade( _board, [this]()
        { return optional<DeliveryBoard>{ makeBoard() }; } );
        if ( bBoardRead == false )
            return;
        const bool bStallRead = io.valueMade( _stall, [this]()
        { return makeStall(); } );
        if ( bStallRead == false )
            return;
        const bool bAuctionRead = io.valueMade( _auction, [this]()
        { return makeAuction(); } );
        if ( bAuctionRead == false )
            return;
        const bool bGuildRead = io.valueMade( _guild, [this]()
        { return optional<NPCGuild>{ makeGuild() }; } );
        if ( bGuildRead == false )
            return;
        const bool bBasketRead = io.valueMade( _basket, [this]()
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
