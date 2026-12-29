/**
 * @file HubBagComponent.h
 * @brief 접속한 허브에서 자기 가방을 여는 클라이언트 컴포넌트입니다. 액션 하나로 인벤토리 화면을 열고, 다른 하나로 가까운 바닥 아이템을 줍습니다.
 * @details 가방은 서버에 있다. 같은 오브젝트의 `CharacterEquipmentComponent` 가 그것을 비추고(`HubClientLink::bindBag`), 화면과 줍기는 그 장비의 명령 함수를 부른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CharacterEquipmentComponent;
    class GameObjectManager;

    /**
     * @class HubBagComponent
     * @brief 서버의 가방을 비추는 동안만 인벤토리 화면을 열고 줍기를 청합니다. 접속이 끊기면 화면을 닫습니다. 혼자 하는 허브에는 가방이 없다.
     */
    REFLECT( Category = "Hub", DisplayName = "Hub Bag", Tooltip = "Opens the inventory screen over the server's bag and picks up the nearest world item" )
    class HubBagComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HubBagComponent );

        explicit HubBagComponent( GameObject& owner );
        ~HubBagComponent() override;

        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 인벤토리 화면을 엽니다. 이미 열렸거나 서버의 가방이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Hub", DevCommand )
        bool openInventory();
        /** @brief 자기 폰에서 가장 가까운 바닥 아이템을 줍겠다고 서버에 청합니다. 보이는 것이 없거나 서버의 가방이 없으면 false 입니다. 거리와 자리는 서버가 본다. */
        [[nodiscard]] FUNCTION( Category = "Hub", DevCommand )
        bool pickUpNearest();

        /** @brief 인벤토리 화면이 떠 있으면 true 입니다. */
        bool isInventoryOpen() const { return _screen.find() != nullptr; }

    private:
        /** @brief 액션을 읽고 화면을 여닫습니다(틱 뒤 · 게임 스레드). */
        void updateBag( const GameObjectManager& manager );
        /** @brief 서버의 가방을 비추는 장비입니다. 접속하지 않았으면 nullptr 입니다. */
        CharacterEquipmentComponent* findRemoteBag() const;

    private:
        PROPERTY( Category = "UI", DisplayName = "Inventory Document" )
        AssetRef<UIDocumentAsset> _inventoryDocument{};
        PROPERTY( Category = "Input", DisplayName = "Open Action", Tooltip = "Input action that opens the bag (empty: none)" )
        hashed_string _openAction{};
        PROPERTY( Category = "Input", DisplayName = "Pick Up Action", Tooltip = "Input action that picks up the nearest world item (empty: none)" )
        hashed_string _pickUpAction{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
    };
} // namespace sw
