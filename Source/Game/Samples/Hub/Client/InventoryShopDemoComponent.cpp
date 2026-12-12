#include "pch.h"

#include "Game/Samples/Hub/Client/InventoryShopDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/UISubsystem.h"

#include "Game/Framework/Client/Inventory/InventoryScreen.h"
#include "Game/Framework/Client/Shop/ShopScreen.h"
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
        , _shop{}
        , _listShopEvent{}
        , _currency{}
        , _provider{}
        , _inventoryScreen{}
        , _shopScreen{}
        , _commandReceiverPort{}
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
        const AppearanceDatabase* pDatabase = game::findSubsystem<AppearanceDatabase>();
        const ItemCatalog*        pItems    = pDatabase != nullptr ? pDatabase->getItemCatalog() : nullptr;
        if ( pItems == nullptr || _pShops->find( _shopID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "InventoryShopDemo.NoItemsOrShop", "Inventory shop demo needs the item catalog (AppearanceDatabase) and the shop '%#' in %#", _shopID.c_str(), _shopsPath.c_str() );
            return false;
        }
        _shop.initialize( *_pShops, *pItems );
        _currency = _shop.getCurrency( _shopID );
        _wallet.clear();
        if ( _startingGold > 0 )
            _wallet.add( _currency, _startingGold ); // 새 판의 돈 — 세이브를 불러오면 복원이 덮는다
        return true;
    }

    void InventoryShopDemoComponent::updateGame( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        (void)deltaTime;
        _listShopEvent.clear();
        _shop.pollEvents( _listShopEvent );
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
        if ( io.valueInitialized( _shop, [this]( ShopManager& shop )
        {
            const AppearanceDatabase* const pDatabase = game::findSubsystem<AppearanceDatabase>();
            const ItemCatalog* const        pItems    = pDatabase != nullptr ? pDatabase->getItemCatalog() : nullptr;
            if ( _pShops == nullptr || pItems == nullptr )
                return false;
            shop.initialize( *_pShops, *pItems ); // 다시 읽힌 카탈로그면 새 판으로 읽는다
            return true;
        } ) == false )
            return;
    }

    CharacterEquipmentComponent* InventoryShopDemoComponent::findCharacter() const
    {
        GameObjectManager* const     pManager   = getOwner() != nullptr ? getOwner()->getMutableManager() : nullptr;
        GameObject*                  pObject    = pManager != nullptr ? pManager->findGameObjectByName( _characterName ) : nullptr;
        CharacterEquipmentComponent* pCharacter = pObject != nullptr ? pObject->getComponent<CharacterEquipmentComponent>() : nullptr;
        return pCharacter != nullptr && pCharacter->isStarted() ? pCharacter : nullptr;
    }

    void InventoryShopDemoComponent::CommandReceiverPort::receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted )
    {
        InventoryShopDemoComponent&  owner      = getPortOwner<InventoryShopDemoComponent>( *this, offsetof( InventoryShopDemoComponent, _commandReceiverPort ) );
        CharacterEquipmentComponent* pCharacter = owner.findCharacter();
        Inventory*                   pBag       = pCharacter != nullptr ? pCharacter->getMutableBag( accepted ) : nullptr;
        InventoryCommand             command{};
        const bool                   bBuyRead   = command.read( reader ) && command._kind == InventoryCommandKind::Buy;
        const bool                   bShopReady = pBag != nullptr && owner.isStarted();
        if ( bBuyRead == false || bShopReady == false )
        {
            SW_LOG_ERROR_ID( "InventoryShopDemo.RecordedPurchaseSkipped", "A recorded purchase could not be replayed (broken bytes, or no started character '%#' or shop) - skipped", owner._characterName.c_str() );
            return;
        }
        // 기록 때와 같은 사기다. 결과(재고 · 지갑 · 가방)는 가게가 정하므로 같은 상태면 같은 답이 나온다.
        (void)owner._shop.buy( owner._shopID, command._itemID, command._count, owner._wallet, *pBag );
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
        _provider   = make_unique<LocalShopPurchaseProvider>( *_pShops, *pCharacter->getBag().getCatalog(), _shop, _wallet, *pCharacter, _shopID, *getOwner() );
        _shopScreen = UIOwnedScreen( *pUI, ShopScreen::open( *pUI, _shopDocument.path(), *_provider ) );
        return _shopScreen.isHeld();
    }
} // namespace sw
