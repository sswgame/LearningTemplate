/**
 * @file CommerceDemoComponent.cpp
 * @brief 상점 · 진열대 · 은행 · 창고 · 택배 · 배달 의뢰 · 노점 시연입니다. 같은 씬 캐릭터의 가방 위에 규칙 객체들을 한 지갑으로 묶습니다.
 * @details 시나리오: `dev/automation/testbed/commerce.scenario.xml`. 조작은 개발 명령 `exec <오브젝트> <함수> …` 이고 모두 명령 입구(`ControlSystem::acceptCommand`)를 지나 리플레이에 실립니다.
 *          진열대는 이름이 `Shelf_<아이템>_<번호>` 인 오브젝트이며 보이는 수는 가게 재고에서 바구니 몫을 뺀 값입니다. 종이가방은 `PaperBag` 오브젝트입니다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/Name/hashed_string.h"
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

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/ICommandable.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/BankAccount.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/DeliveryBoard.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/PlayerStall.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ShoppingBasket.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 시연 명령의 종류입니다. 리플레이 바이트에 실리므로 뒤에만 더한다. */
    ENUM()
    enum class CommerceOp : uint8
    {
        Pick = 0,
        ReturnItem,
        Checkout,
        Deposit,
        Withdraw,
        Borrow,
        Repay,
        BuyTab,
        StoreItem,
        TakeItem,
        SendParcel,
        ClaimParcel,
        AcceptJob,
        DamageCargo,
        CompleteJob,
        ListStall,
        CollectStall,
        ReclaimStall,
        AdvanceDay,
        Talk
    };

    /** @brief 시연 명령 하나입니다. 인자의 뜻은 종류마다 다릅니다(`CommerceDemoComponent` 의 개발 명령). */
    struct CommerceCommand
    {
        hashed_string _name{};
        int32         _first{ 0 };
        int32         _second{ 0 };
        int32         _third{ 0 };
        CommerceOp    _op{ CommerceOp::AdvanceDay };
    };

    /**
     * @class CommerceDemoComponent
     * @brief 지갑 하나와 가게 · 바구니 · 계좌 · 창고 · 택배 · 의뢰 · 노점을 든 시연 컴포넌트입니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Commerce Demo", Tooltip = "Shelf shopping, bank, storage, parcel, delivery job and stall over a character's bag" )
    class CommerceDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit CommerceDemoComponent( GameObject& owner );
        ~CommerceDemoComponent() override;

        /** @brief `ICommandable` 포트의 몸통입니다 — 재생이 기록된 명령을 다시 냅니다. */
        void receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted );

        // 아래 명령은 입구가 받았으면 true 이고, 규칙의 결과는 `Commerce.LastResult` 로 본다.
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool pick( const hashed_string& itemID, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool returnItem( const hashed_string& itemID, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool checkout();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool deposit( int32 amount );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool withdraw( int32 amount );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool borrow( int32 amount );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool repay( int32 amount );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool buyTab();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool storeItem( int32 bagSlot, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool takeItem( int32 tab, int32 slot, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool sendParcel( const hashed_string& destination, int32 bagSlot, int32 count );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool claimParcel( const hashed_string& place, int32 parcelID );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool acceptJob();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool damageCargo( int32 percent );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool completeJob( const hashed_string& place );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool listStall( int32 bagSlot, int32 count, int32 price );
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool collectStall();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool reclaimStall();
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool advanceDay();
        /** @brief 점원에게 말을 겁니다. 캐릭터의 평판에서 점원 호감이 올라(하루 상한은 호감 데이터) 단계 할인이 열립니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool talk();

        FUNCTION( Watch = "Commerce.Gold", Tooltip = "Wallet balance of the commerce demo" )
        int64 getGold() const { return _wallet.getBalance( _currency ); }
        FUNCTION( Watch = "Commerce.Savings", Tooltip = "Bank savings of the commerce demo" )
        int64 getSavings() const { return _bank.has_value() ? _bank->getSavings() : 0; }
        FUNCTION( Watch = "Commerce.Debt", Tooltip = "Bank debt of the commerce demo" )
        int64 getDebt() const { return _bank.has_value() ? _bank->getDebt() : 0; }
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
        FUNCTION( Watch = "Commerce.CargoPercent", Tooltip = "Condition of the carried cargo (0 without a job)" )
        int32 getCargoPercent() const;
        FUNCTION( Watch = "Commerce.LastResult", Tooltip = "Result name of the last commerce command" )
        string describeLastResult() const { return string( _lastResult.view() ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 명령을 바이트로 적어 입구에 넣습니다. 시작 전이거나 입구가 거절하면(재생 중) false 입니다. */
        [[nodiscard]] bool submit( CommerceOp op, const hashed_string& name, int32 first, int32 second, int32 third );
        /** @brief 입구를 지난 명령을 적용합니다(라이브와 재생이 함께 쓴다). */
        void run( const CommerceCommand& command, const AcceptedGameCommand& accepted );
        /** @brief 가방이 필요한 명령입니다. 캐릭터 가방이 없으면 `NoCharacter` 를 남깁니다. */
        void runWithBag( const CommerceCommand& command, Inventory& bag );
        /** @brief 진열대 · 종이가방 메시의 보임을 재고에 맞춥니다. */
        void refreshShelves();
        /** @brief 가게의 잠금 · 할인 조건이 읽을 문맥을 캐릭터의 평판 · 플래그로 다시 채웁니다. */
        void refreshConditionContext();
        /** @brief `talk` 의 몸통입니다. */
        void talkToShop();

        template <typename TResult>
        void setResult( TResult result )
        {
            _lastResult = hashed_string( getEnumName( result ) );
        }

        [[nodiscard]] optional<ShopManager>  makeShop() const;
        [[nodiscard]] optional<StorageVault> makeVault() const;
        [[nodiscard]] optional<PlayerStall>  makeStall() const;
        [[nodiscard]] BankAccount            makeBank() const;
        [[nodiscard]] DeliveryBoard          makeBoard() const;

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
        PROPERTY( Category = "Stall", DisplayName = "Max Listings", Min = 1 )
        int32 _maxListings{ 1 };
        PROPERTY( Category = "Stall", DisplayName = "Commission Percent", Min = 0, Max = 100 )
        int32 _commissionPercent{ 0 };
        PROPERTY( Category = "Stall", DisplayName = "Expiry Days", Min = 1 )
        int32 _expiryDays{ 1 };

        BoundAssetRef<ShopCatalog> _pShops;
        PROPERTY( CustomState )
        optional<ShopManager> _shop;
        PROPERTY( CustomState )
        optional<BankAccount> _bank;
        PROPERTY( CustomState )
        optional<StorageVault> _vault;
        PROPERTY( CustomState )
        optional<DeliveryBoard> _board;
        PROPERTY( CustomState )
        optional<PlayerStall> _stall;
        PROPERTY( CustomState )
        DeliveryContract _contract;
        PROPERTY( CustomState )
        optional<ShoppingBasket> _basket; ///< 재고는 계산할 때만 바뀌므로 집은 것은 여기에만 있다
        PROPERTY( RuntimeState )
        Wallet _wallet{};
        PROPERTY( Transient )
        hashed_string _currency;
        PROPERTY( Transient )
        hashed_string _lastResult;
        PROPERTY( Transient )
        uint8           _bShelvesDirty : 1;
        GameplayContext _conditionContext{}; ///< 명령마다 다시 채운다(포인터는 그 호출 동안만 유효)
        PROPERTY( Interface = ICommandable )
        GameCommandReceiverPort<CommerceDemoComponent> _commandReceiverPort{ *this };
    };
} // namespace sw

namespace sw
{
    namespace
    {
        struct CommerceDemoInternal
        {
            static constexpr FormatDesc  kStateFormat{ "CMDM" };
            static constexpr int32       kMaxNameBytes = 64;
            static constexpr float32     kPercent      = 100.0f;
            static constexpr const utf8* kPaperBagName = "PaperBag";
            static constexpr const utf8* kShelfFormat  = "Shelf_%#_%#";
        };
    } // namespace

    CommerceDemoComponent::CommerceDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pShops{}
        , _shop{}
        , _bank{}
        , _vault{}
        , _board{}
        , _stall{}
        , _contract{}
        , _basket{}
        , _currency{}
        , _lastResult{}
        , _bShelvesDirty{ SW_TRUE }
        , _conditionContext{}
    {
    }

    CommerceDemoComponent::~CommerceDemoComponent() = default;

    bool CommerceDemoComponent::startGame()
    {
        if ( acquireRequired( _shopsPath, _pShops ) == false )
            return false;
        _shop = makeShop();
        if ( _shop.has_value() == false || _pShops->find( _shopID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "CommerceDemo.NoItemsOrShop", "Commerce demo needs the item catalog (AppearanceDatabase) and the shop '%#' in %#", _shopID.c_str(), _shopsPath.c_str() );
            return false;
        }
        _currency = _shop->getCurrency( _shopID ); // 창고 · 노점 · 계좌 · 택배가 이 통화를 쓴다
        _vault    = makeVault();
        _bank     = makeBank();
        _board    = makeBoard();
        _stall    = makeStall();
        _basket.emplace( _shopID );
        _wallet.clear();
        if ( _startingGold > 0 )
            _wallet.add( _currency, _startingGold );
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
        const bool    bBroken   = bNameRead == false || reader.hasFailed() || op > static_cast<uint32>( CommerceOp::Talk );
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
                setResult( _contract.accept( job ) );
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
                _shop->advanceDay();
                _bank->advanceDay();
                _board->advanceDay();
                _contract.advanceDay();
                _stall->advanceDay();
                _lastResult = hashed_string( "Ok" );
                break;
            }
            case CommerceOp::Checkout:
            case CommerceOp::StoreItem:
            case CommerceOp::TakeItem:
            case CommerceOp::SendParcel:
            case CommerceOp::ListStall:
            case CommerceOp::ReclaimStall:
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
        // 날은 가게가 지낸 날 수다(이 시연에는 월드 시계가 없다)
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
                setResult( _board->send( bag, command._first, command._second, _depotName, command._name, _routeDistance, true, false, _wallet ) );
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

    void CommerceDemoComponent::updateGame( GameSeconds /*frameTime*/ )
    {
        if ( _bShelvesDirty == SW_TRUE )
            refreshShelves();
    }

    void CommerceDemoComponent::refreshShelves()
    {
        GameObjectManager* const pManager = findMutableManager();
        const ShopDef* const     pShop    = _pShops != nullptr ? _pShops->find( _shopID ) : nullptr;
        const bool               bNoScene = pManager == nullptr || pShop == nullptr;
        if ( bNoScene || _basket.has_value() == false )
            return;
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
        const bool bBasketRead = io.valueMade( _basket, [this]()
        { return optional<ShoppingBasket>{ ShoppingBasket{ _shopID } }; } );
        if ( bBasketRead == false )
            return;
        io.value( _contract );
        if ( io.isReading() )
            _bShelvesDirty = SW_TRUE;
    }
} // namespace sw

#include "CommerceDemoComponent.cpp.gen.inl"
