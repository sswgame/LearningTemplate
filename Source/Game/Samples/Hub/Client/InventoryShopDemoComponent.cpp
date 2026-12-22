#include "pch.h"

#include "Game/Samples/Hub/Client/InventoryShopDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Inventory/InventoryScreen.h"
#include "Game/Framework/Client/Shop/ShopScreen.h"
#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

namespace sw
{
    namespace
    {
        struct InventoryShopDemoInternal
        {
            static constexpr FormatDesc kStateFormat{ "IVSD" };
        };
    } // namespace

    InventoryShopDemoComponent::InventoryShopDemoComponent()
        : GameModeComponent{}
        , _pShops{}
        , _shopContext{}
        , _shop{}
        , _listShopEvent{}
        , _currency{}
        , _provider{}
        , _inventoryScreen{}
        , _shopScreen{}
    {
    }

    InventoryShopDemoComponent::~InventoryShopDemoComponent()
    {
        closeScreens();
    }

    void InventoryShopDemoComponent::onEndPlay()
    {
        closeScreens(); // 화면은 캐릭터 · 공급자를 빌려 쓴다 — 먼저 닫는다
        _provider.reset();
        GameModeComponent::onEndPlay();
    }

    void InventoryShopDemoComponent::closeScreens()
    {
        _inventoryScreen.reset();
        _shopScreen.reset();
    }

    bool InventoryShopDemoComponent::startGame()
    {
        if ( acquireRequired( _shopsPath, _pShops ) == false )
            return false;
        _shop = makeShop();
        if ( _shop.has_value() == false || _pShops->find( _shopID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "InventoryShopDemo.NoItemsOrShop", "Inventory shop demo needs the item catalog (AppearanceDatabase) and the shop '%#' in %#", _shopID.c_str(), _shopsPath.c_str() );
            return false;
        }
        _currency = _shop->getCurrency( _shopID );
        _wallet.clear();
        if ( _startingGold > 0 )
            _wallet.add( _currency, _startingGold ); // 새 판의 돈 — 세이브를 불러오면 복원이 덮는다
        return true;
    }

    void InventoryShopDemoComponent::updateGame( GameSeconds /*frameTime*/ )
    {
        _listShopEvent.clear();
        requireShop().pollEvents( _listShopEvent );
        for ( const ShopEvent& event : _listShopEvent )
        {
            getSoundQueue().queueEvent( findSound( event._kind ) );
        }
    }

    const hashed_string& InventoryShopDemoComponent::findSound( ShopEvent::Kind kind ) const
    {
        switch ( kind )
        {
            case ShopEvent::Kind::Bought:
            case ShopEvent::Kind::BoughtBack:
            {
                return _boughtSound;
            }
            case ShopEvent::Kind::Sold:
            {
                return _soldSound;
            }
            case ShopEvent::Kind::Restocked:
            {
                return _restockedSound;
            }
        }
        return _boughtSound; // 닿지 않는다(switch 가 종류를 모두 다룬다). 반환 없음 경고만 막는다
    }

    void InventoryShopDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( InventoryShopDemoInternal::kStateFormat ); // 지갑은 상태 칸이라 `reflectedAs` 가 싣는다
        // 다시 읽힌 카탈로그면 새 판으로 읽는다
        if ( io.valueMade( _shop, [this]()
        { return makeShop(); } ) == false )
            return;
    }

    optional<ShopManager> InventoryShopDemoComponent::makeShop() const
    {
        const AppearanceDatabase* const pDatabase = game::findSubsystem<AppearanceDatabase>();
        if ( _pShops == nullptr || pDatabase == nullptr )
            return nullopt;
        return ShopManager{ *_pShops, pDatabase->requireItemCatalog() };
    }

    ShopManager& InventoryShopDemoComponent::requireShop()
    {
        if ( _shop.has_value() == false )
            ::sw::internal::reportContractViolation( SW_FUNCTION_SIGNATURE );
        _shopContext.set<GameFlagsSlot>( IGameFlagsOwner::findOpen( findMutableManager() ) );
        _shop->setConditionContext( &_shopContext );
        return *_shop;
    }

    CharacterEquipmentComponent* InventoryShopDemoComponent::findCharacter() const
    {
        GameObjectManager* const pManager = findMutableManager();
        return pManager != nullptr ? CharacterEquipmentComponent::findStarted( *pManager, _characterName ) : nullptr;
    }

    void InventoryShopDemoComponent::receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted )
    {
        CharacterEquipmentComponent* pCharacter = findCharacter();
        Inventory*                   pBag       = pCharacter != nullptr ? pCharacter->getMutableBag( accepted ) : nullptr;
        InventoryCommand             command{};
        const bool                   bBuyRead   = command.read( reader ) && command._kind == InventoryCommandKind::Buy;
        const bool                   bShopReady = pBag != nullptr && isStarted();
        if ( bBuyRead == false || bShopReady == false )
        {
            SW_LOG_ERROR_ID( "InventoryShopDemo.RecordedPurchaseSkipped", "A recorded purchase could not be replayed (broken bytes, or no started character '%#' or shop) - skipped", _characterName.c_str() );
            return;
        }
        // 기록 때와 같은 사기다. 결과(재고 · 지갑 · 가방)는 가게가 정하므로 같은 상태면 같은 답이 나온다.
        (void)requireShop().buy( _shopID, command._itemID, command._count, _wallet, *pBag );
    }

    bool InventoryShopDemoComponent::openInventory()
    {
        UISubsystem*                 pUI        = game::findSubsystem<UISubsystem>();
        CharacterEquipmentComponent* pCharacter = findCharacter();
        const bool                   bCanOpen   = pUI != nullptr && pCharacter != nullptr;
        if ( bCanOpen == false || _inventoryScreen.find() != nullptr )
            return false;
        _inventoryScreen = UIOwnedScreen( *pUI, InventoryScreen::open( *pUI, _inventoryDocument.path(), *pCharacter ) );
        return _inventoryScreen.isHeld();
    }

    bool InventoryShopDemoComponent::openShop()
    {
        UISubsystem*                 pUI        = game::findSubsystem<UISubsystem>();
        CharacterEquipmentComponent* pCharacter = findCharacter();
        const bool                   bCanOpen   = pUI != nullptr && pCharacter != nullptr && isStarted();
        if ( bCanOpen == false || _shopScreen.find() != nullptr )
            return false;
        // 가방은 캐릭터의 것이다 — 산 것은 인벤토리 화면에 그대로 보인다(칸 · 무게가 모자라면 가게가 NoRoom 으로 거절한다).
        _provider   = make_unique<LocalShopPurchaseProvider>( *_pShops, pCharacter->requireBag().getCatalog(), requireShop(), _wallet, *pCharacter, _shopID, *getOwner() );
        _shopScreen = UIOwnedScreen( *pUI, ShopScreen::open( *pUI, _shopDocument.path(), *_provider ) );
        return _shopScreen.isHeld();
    }
} // namespace sw
