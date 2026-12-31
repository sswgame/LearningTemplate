#include "pch.h"

#include "Game/Samples/Hub/Client/InventoryShopDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Inventory/InventoryScreen.h"
#include "Game/Framework/Client/Shop/ShopScreen.h"
#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/GameCommandCall.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"

namespace sw
{
    InventoryShopDemoComponent::InventoryShopDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pShops{}
        , _pItemCatalog{}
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
        const bool bCatalogsBound = loadRequired( _shopsPath, _pShops ) && followBoundCatalog( _pItemCatalog );
        if ( bCatalogsBound == false )
        {
            // 가게가 없는 채로 둔다. 화면 · 공급자가 가게를 빌려 쓰므로 먼저 놓는다
            closeScreens();
            _provider.reset();
            _shop.reset();
            return false;
        }
        if ( _pShops->find( _shopID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "InventoryShopDemo.NoShop", "Inventory shop demo needs the shop '%#' in %#", _shopID.c_str(), _shopsPath.c_str() );
            return false;
        }
        _shop.emplace( *_pShops, *_pItemCatalog );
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
        for ( const ShopManager::Event& event : _listShopEvent )
        {
            getSoundQueue().queueEvent( findSound( event._type ) );
        }
    }

    const hashed_string& InventoryShopDemoComponent::findSound( ShopManager::Event::Type type ) const
    {
        switch ( type )
        {
            case ShopManager::Event::Type::Bought:
            case ShopManager::Event::Type::BoughtBack:
            {
                return _boughtSound;
            }
            case ShopManager::Event::Type::Sold:
            {
                return _soldSound;
            }
            case ShopManager::Event::Type::Restocked:
            {
                return _restockedSound;
            }
        }
        return _boughtSound; // 닿지 않는다(switch 가 종류를 모두 다룬다). 반환 없음 경고만 막는다
    }

    void InventoryShopDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( kStateFormat );                 // 지갑은 상태 칸이라 `reflectedAs` 가 싣는다
        if ( io.validateFilled( _shop ) == false ) // 열린 판만 카탈로그를 쥔다
            return;
        // 다시 읽힌 카탈로그면 새 판으로 읽는다
        if ( io.optionalValue( _shop, [this]()
        { return optional<ShopManager>{
              ShopManager{ *_pShops, *_pItemCatalog }
 }; } ) == false )
            return;
    }

    ShopManager& InventoryShopDemoComponent::requireShop()
    {
        if ( _shop.has_value() == false )
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
        const CharacterEquipmentComponent* const pCharacter = findCharacter();
        GameConditions::fillFlags( findManager(), pCharacter != nullptr ? &pCharacter->getOwner() : nullptr, _shopContext );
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
        if ( runRecordedPurchase( reader, accepted ).has_value() == false )
            SW_LOG_ERROR_ID( "InventoryShopDemo.RecordedPurchaseSkipped", "A recorded purchase could not be replayed (broken bytes, or no started character '%#' or shop) - skipped", _characterName.c_str() );
    }

    optional<ShopResult> InventoryShopDemoComponent::runRecordedPurchase( BitReader& reader, const AcceptedGameCommand& accepted )
    {
        CharacterEquipmentComponent* const pCharacter = findCharacter();
        const TypeInfo* const              pType      = getCachedTypeInfo();
        _pCommandBag                                  = pCharacter != nullptr && isStarted() ? pCharacter->getMutableBag( accepted ) : nullptr;
        if ( _pCommandBag == nullptr || pType == nullptr )
            return nullopt;
        // 컴포넌트는 기반이 하나라 기반 주소가 객체 주소다(반사 호출기는 `void*` 를 그 형식으로 읽는다).
        const optional<ShopResult> result = GameCommandCall::invoke<ShopResult>( reader, *pType, this );
        _pCommandBag                      = nullptr;
        return result;
    }

    optional<ShopResult> InventoryShopDemoComponent::submitPurchase( string_view function, string_view productID, int32 count )
    {
        const bool bCanBuy = isStarted() && findCharacter() != nullptr;
        BitWriter  bytes;
        if ( bCanBuy == false || GameCommandCall::write( bytes, function, productID, count ) == false )
            return nullopt;
        optional<ShopResult> result = nullopt;
        // 라이브도 적은 바이트를 되읽어 부른다 — 기록이 싣는 것과 재생이 부르는 것이 같은 길이다.
        (void)ControlSystem::acceptCommand( getOwner(), bytes, [this, &bytes, &result]( const AcceptedGameCommand& accepted )
        {
            BitReader reader( bytes.getBytes().data(), bytes.getByteCount() );
            result = runRecordedPurchase( reader, accepted );
        } );
        return result;
    }

    optional<ShopResult> InventoryShopDemoComponent::buy( string_view productID, int32 count )
    {
        if ( _pCommandBag == nullptr )
            return submitPurchase( SW_CURRENT_FUNCTION_NAME, productID, count );
        // 결과(재고 · 지갑 · 가방)는 가게가 정하므로 같은 상태면 같은 답이 나온다. 기록의 글은 이름 표에 새로 넣지 않는다.
        return requireShop().buy( _shopID, hashed_string::findInterned( productID ), count, _wallet, *_pCommandBag );
    }

    bool InventoryShopDemoComponent::openInventory()
    {
        UISubsystem*                 pUI        = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        CharacterEquipmentComponent* pCharacter = findCharacter();
        const bool                   bCanOpen   = pUI != nullptr && pCharacter != nullptr;
        if ( bCanOpen == false || _inventoryScreen.find() != nullptr )
            return false;
        _inventoryScreen = UIOwnedScreen( *pUI, InventoryScreen::open( *pUI, _inventoryDocument.path(), *pCharacter ) );
        return _inventoryScreen.isHeld();
    }

    bool InventoryShopDemoComponent::openShop()
    {
        UISubsystem*                 pUI        = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        CharacterEquipmentComponent* pCharacter = findCharacter();
        const bool                   bCanOpen   = pUI != nullptr && pCharacter != nullptr && isStarted();
        if ( bCanOpen == false || _shopScreen.find() != nullptr )
            return false;
        // 가방은 캐릭터의 것이다 — 산 것은 인벤토리 화면에 그대로 보인다(칸 · 무게가 모자라면 가게가 NoRoom 으로 거절한다).
        _provider   = make_unique<LocalShopPurchaseProvider>( *_pShops, pCharacter->requireBag().getCatalog(), requireShop(), _wallet, *pCharacter, _shopID,
                                                              SW_DELEGATE_METHOD( ShopPurchaseCommand, &InventoryShopDemoComponent::buy, this ) );
        _shopScreen = UIOwnedScreen( *pUI, ShopScreen::open( *pUI, _shopDocument.path(), *_provider ) );
        return _shopScreen.isHeld();
    }
} // namespace sw
