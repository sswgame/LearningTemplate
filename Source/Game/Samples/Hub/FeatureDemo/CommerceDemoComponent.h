/**
 * @file CommerceDemoComponent.h
 * @brief 상점 · 은행 · 창고 · 택배 · 배달 의뢰 · 노점 · 거래소 시연 컴포넌트입니다. 화면은 클라이언트의 `CommerceKioskComponent` 가 이 창구 줄을 보입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/ICommandable.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/BankAccount.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ParcelTracker.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/AuctionHouse.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/PlayerStall.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShoppingBasket.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/NPCGuild.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CharacterEquipmentComponent;
    class ItemCatalog;

    /** @brief 창구 화면의 한 줄입니다. */
    struct CommerceKioskRow
    {
        string _label{};
        bool   _bEnabled{ false };
    };

    /**
     * @brief 시연 명령 하나입니다 — 부를 명령 함수(`CommerceDemoComponent` 의 `FUNCTION`)의 이름과 그 인자이고, 리플레이 바이트도 이 꼴입니다.
     * @details 인자는 함수의 선언 차례로 채운다: 이름 인자(`hashed_string`, 하나까지)는 `_name`, 정수 인자(`int32`, `kMaxNumbers` 개까지)는 `_numbers` 의 앞에서부터다.
     *          번호가 아니라 함수 이름을 실어, 명령을 더하거나 끼워 넣어도 옛 기록이 다른 명령을 돌지 않는다.
     */
    struct CommerceCommand
    {
        static constexpr int32 kMaxNumbers = 3;

        hashed_string _function{};
        hashed_string _name{};
        int32         _numbers[kMaxNumbers]{};

        /** @brief 함수 @p pFunction 을 @p args 로 부르는 명령입니다. 인자가 꼴(이름 하나 · 정수 셋)을 넘으면 컴파일되지 않습니다. */
        template <typename... TArgs>
        static CommerceCommand make( const utf8* pFunction, const TArgs&... args )
        {
            static_assert( ( 0 + ... + ( std::is_same_v<TArgs, hashed_string> ? 1 : 0 ) ) <= 1, "a commerce command carries one name argument" );
            static_assert( ( 0 + ... + ( std::is_same_v<TArgs, hashed_string> ? 0 : 1 ) ) <= kMaxNumbers, "a commerce command carries up to kMaxNumbers integer arguments" );
            CommerceCommand command{};
            command._function                  = hashed_string( pFunction );
            [[maybe_unused]] int32 numberCount = 0; // 인자 없는 명령은 쓰지 않는다
            ( command.add( args, numberCount ), ... );
            return command;
        }

        void add( const hashed_string& name, int32& /*ioNumberCount*/ ) { _name = name; }
        void add( int32 number, int32& ioNumberCount ) { _numbers[ioNumberCount++] = number; }
    };

    /**
     * @class CommerceDemoComponent
     * @brief 지갑 하나와 가게 · 바구니 · 계좌 · 창고 · 택배 · 의뢰 · 노점 · 거래소를 든 시연 컴포넌트입니다.
     * @details 날짜는 같은 오브젝트 앞에 붙은 `GameStateComponent` 의 시계를 따른다(날이 바뀔 때마다 이자 · 소포 · 의뢰 · 재고가 하루 지난다).
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Commerce Demo", Tooltip = "Shelf shopping, bank, storage, parcel, delivery job, stall and auction house over a character's bag" )
    class CommerceDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit CommerceDemoComponent( GameObject& owner );
        ~CommerceDemoComponent() override;

        /** @brief `ICommandable` 포트의 몸통입니다 — 재생이 기록된 명령을 다시 냅니다. */
        void receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted );

        // 아래는 시연 명령이다. 명령 하나는 함수 하나다 — 처음 불리면 제 이름과 인자를 명령 입구에 넣고(`submit`), 입구를 지난 뒤(라이브 · 재생) 같은 함수가
        // 다시 불려 규칙을 적용한다(`isApplying`). 명령을 더하면 여기 함수 하나이고, 창구 줄 · 리플레이는 함수 이름을 싣는다(`CommerceCommand`).
        // 인자는 `hashed_string` 하나와 `int32` 셋까지다. 입구가 받았으면 true 이고, 규칙의 결과는 `Commerce.LastResult` 로 본다.
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool pick( const hashed_string& itemID, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool returnItem( const hashed_string& itemID, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool checkout();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool deposit( int32 amount );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool withdraw( int32 amount );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool borrow( int32 amount );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool repay( int32 amount );
        /** @brief 예금을 상대 계좌로 보냅니다(송금). */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool transfer( int32 amount );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool buyTab();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool storeItem( int32 bagSlot, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool takeItem( int32 tab, int32 slot, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool sendParcel( const hashed_string& destination, int32 bagSlot, int32 count );
        /** @brief 요금을 받는 쪽이 내는 소포(착불)를 부칩니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool sendParcelCollect( const hashed_string& destination, int32 bagSlot, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool claimParcel( const hashed_string& place, int32 parcelID );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool acceptJob();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool damageCargo( int32 percent );
        /** @brief 출발지의 화물을 운반자 오브젝트 @p carrierName(`DeliveryCarrierComponent`)에 싣습니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool loadCargo( const hashed_string& carrierName );
        /** @brief 화물을 실은 운반자를 움직입니다(`DeliveryMovement`: 0 멈춤 · 1 걷기 · 2 달리기). */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool moveCargo( int32 movement );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool completeJob( const hashed_string& place );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool listStall( int32 bagSlot, int32 count, int32 price );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool collectStall();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool reclaimStall();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool advanceDay();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool auctionList( int32 bagSlot, int32 startPrice, int32 buyoutPrice );
        /** @brief @p bidder 가 "Player" 면 시연 지갑, 아니면 손님(NPC) 지갑으로 입찰합니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool auctionBid( const hashed_string& bidder, int32 listingID, int32 amount );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool auctionCancel( int32 listingID );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool auctionClaim();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool guildJoin();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool guildTurnIn();
        /** @brief 확률 상자 하나를 게임 안 돈으로 삽니다. 하루 구매 제한이 있습니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool openBox();
        /** @brief 점원에게 말을 겁니다. 캐릭터의 평판에서 점원 호감이 올라(하루 상한은 호감 데이터) 단계 할인이 열립니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool talk();

        FUNCTION( Watch = "Commerce.BoxOdds", Tooltip = "Disclosed drop chance of the item key from the box, in percent" )
        float32 getBoxOdds( const hashed_string& itemID ) const;
        FUNCTION( Watch = "Commerce.BoxesToday", Tooltip = "Boxes bought today" )
        int32 getBoxesToday() const { return _boxesToday; }

        FUNCTION( Watch = "Commerce.GuildRank", Tooltip = "Rank in the NPC guild (0 to the maximum)" )
        int32 getGuildRank() const { return _guild.has_value() ? _guild->getRank() : 0; }
        FUNCTION( Watch = "Commerce.GuildReputation", Tooltip = "Reputation earned in the NPC guild" )
        int32 getGuildReputation() const { return _guild.has_value() ? _guild->getReputation() : 0; }

        /**
         * @brief 창구 종류(`Shop` 진열 비교 · 장바구니, `Storage` 은행 · 창고, `Post` 소포 · 화물, `Auction` 거래소, `Guild` NPC 길드, `Boxes` 확률 상자)와
         *        창구가 선 곳 @p place 를 정하고 줄을 만듭니다. 소포 받기 · 의뢰 넘기기는 그곳에서 이뤄집니다. 화면은 `CommerceKioskComponent`(클라이언트)가 엽니다.
         */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool selectKiosk( const hashed_string& type, const hashed_string& place );
        /** @brief 창구의 줄을 다시 만듭니다. 머리 줄은 누를 수 없습니다. */
        void collectKioskRows( vector<CommerceKioskRow>& outRows );
        /** @brief 지금 창구의 @p row 번째 줄을 누릅니다(화면의 줄 단추와 같은 길). 머리 줄이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool pickRow( int32 row );

        FUNCTION( Watch = "Commerce.PanelRows", Tooltip = "Rows of the commerce panel as last built" )
        int32 countPanelRows() const { return static_cast<int32>( _counterRows.size() ); }
        FUNCTION( Watch = "Commerce.PanelLabel", Tooltip = "Text of the panel row index" )
        string describePanelRow( int32 row ) const;
        FUNCTION( Watch = "Commerce.CargoShown", Tooltip = "Whether the carrier shows the delivery cargo" )
        bool isCargoShown() const { return _contract.isActive(); }

        FUNCTION( Watch = "Commerce.Gold", Tooltip = "Wallet balance of the commerce demo" )
        int64 getGold() const { return _wallet.getBalance( _currency ); }
        FUNCTION( Watch = "Commerce.Savings", Tooltip = "Bank savings of the commerce demo" )
        int64 getSavings() const { return _bank.has_value() ? _bank->getSavings() : 0; }
        FUNCTION( Watch = "Commerce.Debt", Tooltip = "Bank debt of the commerce demo" )
        int64 getDebt() const { return _bank.has_value() ? _bank->getDebt() : 0; }
        FUNCTION( Watch = "Commerce.PartnerSavings", Tooltip = "Savings of the account money is transferred to" )
        int64 getPartnerSavings() const { return _partnerBank.has_value() ? _partnerBank->getSavings() : 0; }
        FUNCTION( Watch = "Commerce.Displayed", Tooltip = "Items of the key left on the shelf (-1 unlimited)" )
        int32 countDisplayed( const hashed_string& itemID ) const;
        FUNCTION( Watch = "Commerce.Picked", Tooltip = "Items of the key in the paper bag" )
        int32 countPicked( const hashed_string& itemID ) const { return _basket.has_value() ? _basket->getPickedCount( itemID ) : 0; }
        FUNCTION( Watch = "Commerce.VaultCount", Tooltip = "Items of the key in the storage vault" )
        int32 countStored( const hashed_string& itemID ) const { return _vault.has_value() ? _vault->getItemCount( itemID ) : 0; }
        FUNCTION( Watch = "Commerce.Parcels", Tooltip = "Parcels on the way or waiting to be claimed" )
        int32 countParcels() const { return _board.has_value() ? static_cast<int32>( _board->getParcels().size() ) : 0; }
        FUNCTION( Watch = "Commerce.Listings", Tooltip = "Items listed at the player stall" )
        int32 countListings() const { return _stall.has_value() ? static_cast<int32>( _stall->getListings().size() ) : 0; }
        FUNCTION( Watch = "Commerce.Earnings", Tooltip = "Uncollected stall earnings" )
        int64 getEarnings() const { return _stall.has_value() ? _stall->getEarnings() : 0; }
        FUNCTION( Watch = "Commerce.AuctionListings", Tooltip = "Items listed at the auction house" )
        int32 countAuctionListings() const { return _auction.has_value() ? static_cast<int32>( _auction->getListings().size() ) : 0; }
        FUNCTION( Watch = "Commerce.AuctionMail", Tooltip = "Auction mail waiting for the player" )
        int32 countAuctionMail() const { return _auction.has_value() ? _auction->countMail( hashed_string( "Player" ) ) : 0; }
        FUNCTION( Watch = "Commerce.AuctionCheapest", Tooltip = "Cheapest buyout of the item key at the auction house (0 none)" )
        int64 getAuctionCheapest( const hashed_string& itemID ) const { return _auction.has_value() ? _auction->findCheapestBuyout( itemID ) : 0; }
        FUNCTION( Watch = "Commerce.AuctionAverage", Tooltip = "Average sale price of the item key (0 no sale)" )
        int64 getAuctionAverage( const hashed_string& itemID ) const { return _auction.has_value() ? _auction->computeAveragePrice( itemID ) : 0; }
        FUNCTION( Watch = "Commerce.NPCGold", Tooltip = "Wallet balance of the NPC bidder" )
        int64 getNPCGold() const { return _npcWallet.getBalance( _currency ); }
        FUNCTION( Watch = "Commerce.CargoPercent", Tooltip = "Condition of the carried cargo (0 without a job)" )
        int32 getCargoPercent() const;
        FUNCTION( Watch = "Commerce.CargoProgress", Tooltip = "Route covered by the cargo carrier in percent" )
        int32 getCargoProgress() const;
        FUNCTION( Watch = "Commerce.LastResult", Tooltip = "Result name of the last commerce command" )
        string describeLastResult() const { return string( _lastResult.view() ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 명령 함수의 첫머리가 제 이름과 인자로 부릅니다 — 명령을 입구에 넣고, 입구가 받으면 그 함수가 적용 중으로 다시 불립니다. */
        template <typename... TArgs>
        [[nodiscard]] bool submit( const utf8* pFunction, const TArgs&... args )
        {
            return submitCommand( CommerceCommand::make( pFunction, args... ) );
        }
        /** @brief 명령을 바이트로 적어 입구에 넣습니다. 시작 전이거나 입구가 거절하면(재생 중) false 입니다. */
        [[nodiscard]] bool submitCommand( const CommerceCommand& command );
        /** @brief 입구를 지난 명령의 함수를 적용 중으로 부릅니다(라이브와 재생이 함께 쓴다). 명령 함수의 꼴이 아닌 이름은 오류를 남기고 부르지 않습니다. */
        void run( const CommerceCommand& command, const AcceptedGameCommand& accepted );
        /** @brief 입구를 지난 명령을 적용하는 중이면 true 입니다(명령 함수가 넣기와 적용을 가른다). */
        bool isApplying() const { return _bApplying == SW_TRUE; }
        /** @brief 적용 중인 명령이 쓸 캐릭터 가방입니다. 없으면 `NoCharacter` 를 남기고 nullptr 입니다. */
        [[nodiscard]] Inventory* findCommandBag();
        void                     collectShopKioskRows( const Inventory& bag, const CharacterEquipmentComponent& character );
        void                     collectStorageKioskRows( const Inventory& bag );
        void                     collectPostKioskRows( const Inventory& bag );
        void                     collectAuctionKioskRows( const Inventory& bag );
        void                     collectGuildKioskRows();
        void                     collectBoxKioskRows();
        /** @brief 게임 날짜 하루를 넘깁니다(시계의 날 넘김과 개발 명령 `advanceDay` 가 함께 씁니다). */
        void runDayAdvance();
        /** @brief 상자를 굴려 가방에 넣습니다. 거절하면 돈 · 횟수가 그대로라 같은 상자를 다시 굴려 고를 수 없습니다. */
        void runOpenBox( Inventory& bag );
        /** @brief 길드 등급의 할인율을 가게 가격 배율에 겁니다. */
        void applyGuildDiscount();
        void addHeaderRow( string label );
        /** @brief 누르면 명령 함수 @p pFunction 을 @p args 로 부르는 줄입니다. */
        template <typename... TArgs>
        void addCommandRow( string label, const utf8* pFunction, const TArgs&... args )
        {
            _counterRows.push_back( CommerceKioskRow{ std::move( label ), true } );
            _counterCommands.push_back( CommerceCommand::make( pFunction, args... ) );
        }
        /** @brief 진열대 · 종이가방 · 화물 메시의 보임을 재고 · 의뢰에 맞춥니다. */
        void refreshShelves();
        /** @brief 화물 상자와 실은 운반자 메시를 간 거리만큼 옮깁니다. */
        void placeCargo();
        /** @brief 가게의 잠금 · 할인 조건이 읽을 문맥을 캐릭터의 평판 · 플래그로 다시 채웁니다. 가게를 읽기 전마다 부릅니다. */
        void refreshConditionContext();
        /** @brief `sendParcel` · `sendParcelCollect` 의 몸통입니다. */
        void sendFromBag( const hashed_string& destination, int32 bagSlot, int32 count, bool bCollectOnDelivery );

        template <typename TResult>
        void setResult( TResult result )
        {
            _lastResult = hashed_string( getEnumName( result ) );
        }

        [[nodiscard]] StorageVault  makeVault() const;
        [[nodiscard]] PlayerStall   makeStall() const;
        [[nodiscard]] AuctionHouse  makeAuction() const;
        [[nodiscard]] BankAccount   makeBank() const;
        [[nodiscard]] ParcelTracker makeBoard() const;
        [[nodiscard]] NPCGuild      makeGuild() const;

    private:
        PROPERTY( Category = "Data", DisplayName = "Shops", Tooltip = "Shop catalog of the shelf shop" )
        AssetRef<ShopCatalog> _shopsPath;
        PROPERTY( Category = "Data", DisplayName = "Shop", Tooltip = "Shop id in the catalog" )
        hashed_string _shopID{};
        PROPERTY( Category = "Scene", DisplayName = "Character", Tooltip = "Object with the CharacterEquipmentComponent whose bag is used" )
        hashed_string _characterName{};
        PROPERTY( Category = "Data", DisplayName = "Shop Faction", Tooltip = "Reputation faction of the shop assistant that talk raises" )
        hashed_string _shopFaction{};
        PROPERTY( Category = "Data", DisplayName = "Starting Gold", Min = 0 )
        int32 _startingGold{ 0 };
        PROPERTY( Category = "Bank", DisplayName = "Loan Limit", Min = 0 )
        int32 _loanLimit{ 0 };
        PROPERTY( Category = "Bank", DisplayName = "Deposit Rate", Min = 0, Tooltip = "Daily interest in basis points" )
        int32 _depositRate{ 0 };
        PROPERTY( Category = "Bank", DisplayName = "Loan Rate", Min = 0, Tooltip = "Daily interest in basis points" )
        int32 _loanRate{ 0 };
        PROPERTY( Category = "Storage", DisplayName = "Slots Per Tab", Min = 1 )
        int32 _slotsPerTab{ 1 };
        PROPERTY( Category = "Storage", DisplayName = "Max Tabs", Min = 1 )
        int32 _maxTabs{ 1 };
        PROPERTY( Category = "Storage", DisplayName = "Tab Price", Min = 0 )
        int32 _tabPrice{ 0 };
        PROPERTY( Category = "Parcel", DisplayName = "Base Fee", Min = 0 )
        int32 _baseFee{ 0 };
        PROPERTY( Category = "Parcel", DisplayName = "Fee Per Distance", Min = 0 )
        int32 _feePerDistance{ 0 };
        PROPERTY( Category = "Parcel", DisplayName = "Distance Per Day", Min = 1 )
        int32 _distancePerDay{ 1 };
        PROPERTY( Category = "Parcel", DisplayName = "Depot", Tooltip = "Place parcels are sent from" )
        hashed_string _depotName{};
        PROPERTY( Category = "Parcel", DisplayName = "Route Distance", Min = 0 )
        int32 _routeDistance{ 0 };
        PROPERTY( Category = "Job", DisplayName = "Destination" )
        hashed_string _jobDestination{};
        PROPERTY( Category = "Job", DisplayName = "Reward", Min = 0 )
        int32 _jobReward{ 0 };
        PROPERTY( Category = "Job", DisplayName = "Days Limit", Min = 1 )
        int32 _jobDays{ 1 };
        PROPERTY( Category = "Job", DisplayName = "Distance", Min = 0 )
        float32 _jobDistance{ 0.0f };
        PROPERTY( Category = "Job", DisplayName = "Companion", Tooltip = "Companion object that can carry the cargo" )
        hashed_string _companionName{};
        PROPERTY( Category = "Job", DisplayName = "Cart", Tooltip = "Cart object that can carry the cargo" )
        hashed_string _cartName{};
        PROPERTY( Category = "Job", DisplayName = "Cargo Start", Tooltip = "Cargo position when the job is taken" )
        float3 _cargoStart{};
        PROPERTY( Category = "Job", DisplayName = "Cargo End", Tooltip = "Cargo position on arrival" )
        float3 _cargoEnd{};
        PROPERTY( Category = "Stall", DisplayName = "Max Listings", Min = 1 )
        int32 _maxListings{ 1 };
        PROPERTY( Category = "Stall", DisplayName = "Commission Percent", Min = 0, Max = 100 )
        int32 _commissionPercent{ 0 };
        PROPERTY( Category = "Stall", DisplayName = "Expiry Days", Min = 1 )
        int32 _expiryDays{ 1 };
        PROPERTY( Category = "Auction", DisplayName = "Duration Days", Min = 1 )
        int32 _auctionDays{ 1 };
        PROPERTY( Category = "Auction", DisplayName = "Deposit Percent", Min = 0, Max = 100 )
        int32 _auctionDepositPercent{ 0 };
        PROPERTY( Category = "Auction", DisplayName = "Commission Percent", Min = 0, Max = 100 )
        int32 _auctionCommissionPercent{ 0 };
        PROPERTY( Category = "Auction", DisplayName = "NPC Gold", Min = 0, Tooltip = "Starting gold of the NPC bidder" )
        int32 _npcStartingGold{ 0 };

        PROPERTY( Category = "Guild", DisplayName = "Join Fee", Min = 0 )
        int32 _guildJoinFee{ 0 };
        PROPERTY( Category = "Guild", DisplayName = "Commission Item" )
        hashed_string _guildItem{};
        PROPERTY( Category = "Guild", DisplayName = "Commission Count", Min = 1 )
        int32 _guildItemCount{ 1 };
        PROPERTY( Category = "Guild", DisplayName = "Commission Reputation", Min = 0 )
        int32 _guildReputation{ 0 };
        PROPERTY( Category = "Guild", DisplayName = "Commission Reward", Min = 0 )
        int32 _guildReward{ 0 };
        PROPERTY( Category = "Guild", DisplayName = "Reputation Per Rank", Min = 1 )
        int32 _guildRankStep{ 1 };
        PROPERTY( Category = "Guild", DisplayName = "Max Rank", Min = 1 )
        int32 _guildMaxRank{ 1 };
        PROPERTY( Category = "Guild", DisplayName = "Discount Per Rank", Min = 0, Max = 20, Tooltip = "Shop discount percent per rank" )
        int32 _guildDiscount{ 0 };

        PROPERTY( Category = "Box", DisplayName = "Box Table", Tooltip = "Loot catalog holding the box table" )
        AssetRef<LootCatalog> _boxLootPath{};
        PROPERTY( Category = "Box", DisplayName = "Table" )
        hashed_string _boxTable{};
        PROPERTY( Category = "Box", DisplayName = "Price", Min = 0 )
        int32 _boxPrice{ 0 };
        PROPERTY( Category = "Box", DisplayName = "Daily Limit", Min = 1 )
        int32 _boxDailyLimit{ 1 };
        PROPERTY( Category = "Box", DisplayName = "Seed", Min = 1 )
        int32 _boxSeed{ 1 };

        PROPERTY( Transient )
        BoundAssetRef<LootCatalog> _pBoxLoot;
        PROPERTY( CustomState )
        int32 _boxesToday{ 0 };
        PROPERTY( CustomState )
        int32 _boxesOpened{ 0 }; ///< 난수 회차
        PROPERTY( Transient )
        BoundAssetRef<ShopCatalog> _pShops;
        PROPERTY( Transient )
        BoundAssetRef<ItemCatalog> _pItemCatalog; ///< 게임 범위의 아이템 카탈로그. 가게 · 창고 · 노점 · 거래소가 빌린다
        PROPERTY( CustomState )
        optional<ShopManager> _shop;
        PROPERTY( CustomState )
        optional<BankAccount> _bank;
        PROPERTY( CustomState )
        optional<BankAccount> _partnerBank; ///< 송금받는 상대 계좌
        PROPERTY( CustomState )
        optional<StorageVault> _vault;
        PROPERTY( CustomState )
        optional<ParcelTracker> _board;
        PROPERTY( CustomState )
        optional<PlayerStall> _stall;
        PROPERTY( CustomState )
        optional<AuctionHouse> _auction;
        PROPERTY( CustomState )
        optional<NPCGuild> _guild;
        PROPERTY( CustomState )
        DeliveryContract _contract;
        PROPERTY( CustomState )
        optional<ShoppingBasket> _basket; ///< 재고는 계산할 때만 바뀌므로 집은 것은 여기에만 있다
        PROPERTY( RuntimeState )
        Wallet _wallet{};
        PROPERTY( RuntimeState )
        Wallet _npcWallet{};
        PROPERTY( Transient )
        hashed_string _currency;
        PROPERTY( Transient )
        hashed_string _lastResult;
        PROPERTY( Transient )
        vector<CommerceKioskRow> _counterRows; ///< 마지막에 만든 창구 줄
        PROPERTY( Transient )
        vector<CommerceCommand> _counterCommands; ///< 줄마다의 명령(머리 줄의 것은 쓰지 않는다)
        PROPERTY( Transient )
        hashed_string _counterType;
        PROPERTY( Transient )
        hashed_string _counterPlace; ///< 마지막에 연 창구가 선 곳
        PROPERTY( Transient )
        Inventory* _pCommandBag{ nullptr }; ///< 명령을 적용하는 동안만 캐릭터 가방을 가리킨다(`run`)
        PROPERTY( Transient )
        uint8 _bShelvesDirty : 1;
        PROPERTY( Transient )
        uint8 _bApplying : 1; ///< 입구를 지난 명령의 함수를 부르는 중이다(`run`)
        PROPERTY( Transient )
        GameplayContext _conditionContext{}; ///< 가게를 읽기 전마다 다시 채운다(안의 포인터는 그때의 것이다)
        PROPERTY( Interface = ICommandable )
        GameCommandReceiverPort<CommerceDemoComponent> _commandReceiverPort{ *this };
    };
} // namespace sw
