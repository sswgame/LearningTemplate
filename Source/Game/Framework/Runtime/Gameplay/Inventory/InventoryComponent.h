/**
 * @file InventoryComponent.h
 * @brief 플레이어 한 명의 가방(`Inventory`)을 조종자 오브젝트에 두는 컴포넌트입니다. 언리얼 Lyra `ULyraInventoryManagerComponent` 자리입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class ItemCatalog;

    /**
     * @brief 가방을 여는 설정입니다.
     * @details 슬롯 수의 범위는 `PROPERTY( Min )` 이고, 벗어나면 `InventoryComponent::initialize` 가 오류로 거절한다(`ConfigRangeUtil`). 가방이 없는 게임은 컴포넌트를 붙이지 않는다.
     */
    REFLECT()
    struct SW_GAME_API InventoryDesc
    {
        REFLECT_BODY();
        PROPERTY( Min = 1 )
        int32 _slotCount{ 0 }; ///< 가방의 슬롯 수. 기본값 0 은 범위 밖이라 여는 쪽이 반드시 적는다
    };

    /**
     * @class InventoryComponent
     * @brief 플레이어 한 명의 가방입니다. 조종자 오브젝트에 다른 플레이어 상태 컴포넌트와 함께 둡니다. 아이템 받기 계약(`IItemCollector`)을 포트로 내보냅니다.
     * @details - 가방 없음: 컴포넌트가 없는 것이다. 가방을 선택으로 빌리는 키트(`Inventory*`)에는 `getOwner().getComponent` 의 결과로 넘긴다.
     *          - 찾기 · 세이브: `PlayerComponentUtil` · `DeferredStateRestore`. 정의한 .cpp 가 `SW_COMPONENT_STATE_CODEC` 으로 모든 게임의 스냅샷에 올린다.
     */
    REFLECT( Category = "Framework", DisplayName = "Inventory", Tooltip = "One player's bag, on the controller object (or the director object in a scene without a controller); accepts items from pickups, item boxes and gathering nodes" )
    class SW_GAME_API InventoryComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( InventoryComponent );

        /** @brief 가방을 코덱 상태 바이트로만 싣습니다(`io.reflected`, 가방은 제 값 코덱 `Inventory::serializeState` 로 실린다). */
        static constexpr bool kStateBytesRoot = true;

        explicit InventoryComponent( GameObject& owner );
        ~InventoryComponent() override;

        /** @brief @p user 가 쓰는 가방입니다. 자신에게 없으면 그 폰을 쥔 조종자 오브젝트의 것입니다(`IItemCollector::findForTarget` 과 같은 길). 없으면 nullptr 이고, 게임 스레드(틱 밖)에서 부릅니다. */
        [[nodiscard]] static InventoryComponent* findForUser( const GameObject& user );
        /** @brief @p user 의 가방(`findForUser`)에서 @p itemID 를 @p count 개 냅니다. 0 이하면 낼 것이 없어 true 이고, 가방이 없거나 모자라면 아무것도 빼지 않고 false 입니다. */
        [[nodiscard]] static bool payFromUser( const GameObject& user, const hashed_string& itemID, int32 count );

        /**
         * @brief 가방을 엽니다. 첫 호출만 설정을 쓰고, 들고 있던 복원 바이트가 있으면 그것으로 복원합니다. 디렉터의 `startGame` 이 부릅니다(`PlayerComponentUtil::openOn`).
         * @return 새 판, 복원, 이미 열림, 거절(설정이 범위 밖 — 오류를 남겼다) 중 하나입니다.
         */
        [[nodiscard]] GameStateInitResult initialize( const ItemCatalog& itemCatalog, const InventoryDesc& settings );

        /** @brief `_openSlotCount` 가 있으면 게임의 아이템 카탈로그로 그 슬롯 수의 가방을 엽니다. */
        void onBeginPlay() override;
        /** @brief 다시 읽힌 카탈로그가 있으면 틱 뒤에 다시 묶습니다(`ReputationComponent` 와 같이 모든 구성에서 같은 모양이다). */
        void onTick( TickContext& context ) override;

        /** @brief 가방을 씁니다. 열리기 전이면 들고 있던 바이트를 그대로 씁니다. 읽기가 거절되면 읽기 전으로 되돌린다. `ComponentStateCodec::captureObject` 가 부릅니다. */
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );
        /** @brief 열리기 전에 받은 상태는 `_restore` 가 들고 있다가 열 때 적용합니다(`ComponentStateCodec` 계약). */
        SW_DEFERRED_STATE_RESTORE( _restore );

        /** @brief 열린 가방 @p leader 와 같은 카탈로그 · 칸 수로 빈 가방을 엽니다(협동 파티 자리의 새 가방). @p leader 가 열려 있어야 합니다. */
        [[nodiscard]] GameStateInitResult initializeLike( const InventoryComponent& leader );
        bool                              isOpen() const { return _restore.isOpen(); }
        /** @brief 가방을 열 때의 칸 수입니다(성장 · 구매로 더한 칸은 빼고). */
        int32 getOpenedSlotCount() const { return _slotCount; }
        /** @brief 새 판으로 열렸으면 true 입니다. 디렉터가 첫 아이템을 넣을지 볼 때 묻습니다. */
        bool isFreshGame() const { return _restore.isFreshGame(); }
        /** @brief 열린 가방입니다. 열리기 전에 부르면 오류를 남기고 멈춥니다(`isOpen` 으로 먼저 본다). */
        Inventory& requireInventory()
        {
            if ( _inventory.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_inventory;
        }
        const Inventory& requireInventory() const
        {
            if ( _inventory.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_inventory;
        }
        /** @brief 가방에 든 아이템 @p itemID 의 수입니다(`Inventory::getItemCount`). 열리기 전이면 0 입니다. */
        FUNCTION( Watch = "Inventory.ItemCount", Tooltip = "Count of the item (key) in the bag of the InventoryComponent on target" )
        int32 countItem( const hashed_string& itemID ) const { return _inventory.has_value() ? _inventory->getItemCount( itemID ) : 0; }
        /** @brief `IItemCollector` 포트의 몸통입니다 — 아이템을 모두 넣거나 하나도 넣지 않습니다. 열리기 전 가방은 없어서 자리가 없습니다(`NoRoom`). */
        [[nodiscard]] ItemGrantResult receiveItem( const hashed_string& item, int32 count ) { return IItemCollector::addItemToBag( _inventory.findValue(), item, count ); }
        /** @brief `IItemCollector` 포트의 몸통입니다 — 조각을 개체 상태째 모두 넣거나 하나도 넣지 않습니다. */
        [[nodiscard]] ItemGrantResult receiveStack( const InventorySlot& stack ) { return IItemCollector::addStackToBag( _inventory.findValue(), stack ); }
        /** @brief `IItemCollector` 포트의 몸통입니다 — 받은 @p stack 과 내용이 같은 것을 도로 뺍니다. 열리기 전이거나 없으면 false 입니다. */
        [[nodiscard]] bool removeStack( const InventorySlot& stack ) { return _inventory.has_value() && _inventory->removeStack( stack ); }
        /** @brief `IItemCollector` 포트의 몸통입니다 — @p item 을 @p count 개 씁니다. 열리기 전이거나 모자라면 아무것도 쓰지 않고 false 입니다. */
        [[nodiscard]] bool consumeItem( const hashed_string& item, int32 count ) { return _inventory.has_value() && _inventory->consumeItem( item, count ); }
        /** @brief `IItemCollector` 포트의 몸통입니다 — 조각 여럿을 모두 넣거나 하나도 넣지 않습니다. */
        [[nodiscard]] ItemGrantResult receiveStacks( const vector<InventorySlot>& listStack ) { return IItemCollector::addStacksToBag( _inventory.findValue(), listStack ); }
        /** @brief `IItemCollector` 포트의 몸통입니다 — 가방의 아이템 카탈로그입니다. 열리기 전이면 nullptr 입니다. */
        [[nodiscard]] const ItemCatalog* findItemCatalog() const { return _inventory.has_value() ? &_inventory->getCatalog() : nullptr; }

    private:
        /** @brief 가방을 지금 판의 카탈로그에 다시 묶습니다. */
        void relinkCatalog();
        /** @brief 묶은 카탈로그와 연 슬롯 수로 빈 가방을 만듭니다(`StateIO::optionalValue` 의 읽기). 카탈로그를 묶기 전이면 비어 있습니다. */
        [[nodiscard]] optional<Inventory> makeInventory() const;

    private:
        SharedAssetBinding<ItemCatalog> _catalog; ///< 연 카탈로그와 가방이 가리키는 판
        PROPERTY( CustomSave )
        optional<Inventory> _inventory; ///< 비어 있으면 열리지 않은 것이다
        PROPERTY( CustomSave )
        DeferredStateRestore _restore;

        PROPERTY( Interface = IItemCollector )
        ItemReceiverPort<InventoryComponent> _itemReceiverPort{ *this };

        PROPERTY( Min = 0, Tooltip = "Slots of the bag opened at begin play with the game's item catalog - only for scenes without a kit director; 0 = a director opens it" )
        int32 _openSlotCount{ 0 };
        PROPERTY( NoSave )
        int32 _slotCount; ///< 연 슬롯 수(다시 묶을 때 같은 수로 연다)
    };
} // namespace sw
