/**
 * @file InventoryShopDemoComponent.h
 * @brief 인벤토리 · 오프라인 상점 시연입니다. 같은 씬의 캐릭터(장비 컴포넌트 — 가방 · 장비 칸 · 외형)에 지갑과 가게를 붙여, 엔진 런타임 UI 의 인벤토리 화면 · 상점 화면을 엽니다.
 * @details 시나리오: `dev/game/automation/gameplay/inventory.scenario.xml` · `shop_offline.scenario.xml`. 지갑(상태 칸)과 가게(`serializeGameState`)는 게임 세이브에 싣고, 가방 · 장비는 장비 컴포넌트가 싣는다.
 *          허브 게임(Hub)으로 옮길 때 이 컴포넌트를 그대로 옮긴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/ICommandable.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/IShopPurchaseProvider.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BitReader;
    class CharacterEquipmentComponent;

    /**
     * @class InventoryShopDemoComponent
     * @brief 지갑 · 가게(`ShopManager`)를 들고, 캐릭터 가방 위에 오프라인 구매 공급자(`LocalShopPurchaseProvider`)를 세웁니다. 화면은 개발 명령 `exec <오브젝트> openInventory` · `openShop` 이 엽니다.
     */
    REFLECT( Category = "KitDemo", DisplayName = "Inventory Shop Demo", Tooltip = "Wallet and shop over a character bag; opens the runtime inventory and shop screens" )
    class InventoryShopDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit InventoryShopDemoComponent( GameObject& owner );
        ~InventoryShopDemoComponent() override;

        void onEndPlay() override;
        /** @brief `ICommandable` 포트의 몸통입니다 — 재생이 기록된 명령 함수 호출(`buy`)을 다시 냅니다. 화면 · 공급자 없이 가게에서 바로 산다. */
        void receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted );
        /**
         * @brief 구매 명령 함수입니다. 상품 @p productID 를 @p count 개 가게에서 사 캐릭터 가방에 넣습니다. 화면의 공급자(`ShopPurchaseCommand`)와 재생이 같이 부릅니다.
         * @details 처음 부르면 제 이름과 인자를 적어 명령 입구에 넣고, 입구를 지나 다시 불릴 때 삽니다. 캐릭터가 없거나 시작 전이면 비어 있고 아무것도 바뀌지 않는다.
         */
        [[nodiscard]] FUNCTION( Command )
        optional<ShopResult> buy( string_view productID, int32 count );

        /** @brief 인벤토리 화면을 엽니다. 이미 열렸거나 캐릭터가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool openInventory();
        /** @brief 상점 화면을 엽니다. 이미 열렸거나 판이 열리지 않았으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool openShop();

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 이 컴포넌트와 같은 오브젝트 관리자의 캐릭터 장비 컴포넌트입니다(시작했을 때만 — 재생 세계에서도 그 세계의 캐릭터를 찾는다). */
        CharacterEquipmentComponent* findCharacter() const;
        void                         closeScreens();
        /**
         * @brief 시작한 판의 가게입니다. 시작 전이면 호출 순서의 결함이라 모든 구성에서 멈춘다(빈 값으로 답하지 않는다).
         * @details 진열 잠금(`requires`)이 읽을 씬의 월드 플래그를 여기서 걸어 둔다 — 사기 · 화면 · 걸음이 모두 이 길을 지나 걸음마다 새로 걸린다.
         */
        ShopManager& requireShop();
        /** @brief 명령 함수 @p function 의 호출을 적어 명령 입구에 넣고, 지나면 적은 바이트를 되읽어 부릅니다(`runRecordedPurchase`). */
        [[nodiscard]] optional<ShopResult> submitPurchase( string_view function, string_view productID, int32 count );
        /** @brief 입구를 지난 구매 호출 바이트를 캐릭터 가방을 빌려 냅니다. 가방을 빌릴 수 없거나 바이트가 깨졌으면 비어 있습니다. */
        [[nodiscard]] optional<ShopResult> runRecordedPurchase( BitReader& reader, const AcceptedGameCommand& accepted );
        /** @brief 가게 알림 @p type 에 낼 소리 칸입니다. 되사기는 산 소리를 같이 쓴다. */
        const hashed_string& findSound( ShopManager::Event::Type type ) const;

    private:
        PROPERTY( Category = "Data", DisplayName = "Shops", Tooltip = "Shop catalog (stock, prices)" )
        AssetRef<ShopCatalog> _shopsPath;
        PROPERTY( Category = "Data", DisplayName = "Shop", Tooltip = "Shop id in the catalog" )
        hashed_string _shopID{};
        PROPERTY( Category = "Data", DisplayName = "Starting Gold", Min = 0, Tooltip = "Gold a new game starts with" )
        int32 _startingGold{ 0 };
        PROPERTY( Category = "Scene", DisplayName = "Character", Tooltip = "Object with the CharacterEquipmentComponent whose bag the screens show" )
        hashed_string _characterName{};
        PROPERTY( Category = "UI", DisplayName = "Inventory Document" )
        AssetRef<UIDocumentAsset> _inventoryDocument;
        PROPERTY( Category = "UI", DisplayName = "Shop Document" )
        AssetRef<UIDocumentAsset> _shopDocument;
        PROPERTY( Required, Category = "Sound", DisplayName = "Bought Sound", Tooltip = "Sound event of a purchase or a buyback" )
        hashed_string _boughtSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Sold Sound" )
        hashed_string _soldSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Restocked Sound" )
        hashed_string _restockedSound{};

        BoundAssetRef<ShopCatalog> _pShops;
        BoundAssetRef<ItemCatalog> _pItemCatalog; ///< 게임 범위의 아이템 카탈로그. 가게가 빌린다
        PROPERTY( NoSave )
        GameplayContext _shopContext; ///< 가게가 주소를 빌려 조건을 평가하는 문맥(`requireShop`)
        PROPERTY( CustomSave )
        optional<ShopManager> _shop; ///< 비어 있으면 열리지 않은 판이다(카탈로그를 받아야 만들 수 있다)
        PROPERTY( NoSave )
        vector<ShopManager::Event> _listShopEvent; ///< 이번 프레임의 가게 알림(용량만 넘긴다)
        PROPERTY( RuntimeState )
        Wallet _wallet{}; ///< 공급자가 주소를 빌린다 — 읽기는 제자리에 대입해 주소가 그대로다
        PROPERTY( NoSave )
        hashed_string _currency;
        PROPERTY( NoSave )
        unique_ptr<LocalShopPurchaseProvider> _provider;
        PROPERTY( NoSave )
        UIOwnedScreen _inventoryScreen;
        PROPERTY( NoSave )
        UIOwnedScreen _shopScreen;
        PROPERTY( NoSave )
        Inventory* _pCommandBag{ nullptr }; ///< 입구를 지난 구매를 내는 동안만 캐릭터 가방을 가리킨다(`runRecordedPurchase`)
        PROPERTY( Interface = ICommandable )
        GameCommandReceiverPort<InventoryShopDemoComponent> _commandReceiverPort{ *this };

        static constexpr StateFormatDesc kStateFormat{ "IVSD" };
    };
} // namespace sw
