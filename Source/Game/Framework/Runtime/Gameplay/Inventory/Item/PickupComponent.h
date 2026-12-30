/**
 * @file PickupComponent.h
 * @brief 월드에 놓인 아이템(떨어뜨린 것 · 씬에 둔 것)입니다. 캐릭터 가방이 주워 가면 오브젝트가 사라지고, 가방에 자리가 없으면 그대로 남습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Time/RewindComponent.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct ItemDef;

    /**
     * @class PickupComponent
     * @brief 아이템 조각 하나를 월드에 둡니다(언리얼 Lyra 의 `ALyraWorldCollectable` · 유니티 픽업 프리팹 자리).
     * @details 씬 데이터는 `_itemID` · `_count` 를 적고, 버리기(`CharacterEquipmentComponent::dropItem`)로 생긴 것은 `spawn` 이 꺼낸 조각(내구도 · 꾸미기째)을 그대로 든다.
     *          주인은 같은 오브젝트의 상호작용(`InteractableComponent`)을 끝낸 쪽, `_bPickUpOnTouch` 면 닿은 쪽이다 — 그 가방(`IItemCollector`)에 조각째 넣는다(`giveTo`).
     *          닿은 쪽은 활성자 볼륨(`TriggerComponent`)의 진입 거름을 지난 것이다(`ItemBoxComponent` 와 같은 판정 자리 Local — 서버로는 가방 복제를 본 뒤 둘을 함께 옮긴다).
     *          줍기(`giveTo` · `pickUp`)는 전부 들어갈 때만 한다(겹치는 것은 칸 · 무게, 개체는 빈 칸) — 반만 주워 바닥에 남은 수가 갈라지지 않는다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "World Item", Tooltip = "An item stack lying in the world that a character bag can pick up" )
    class SW_GAME_API PickupComponent : public TriggerComponent
    {
    public:
        /** @brief AI 가 줍는 것을 찾아 가는 범위입니다(`PickupComponent::collectNearest`). */
        struct Search
        {
            float3  _center{};       ///< 찾는 원의 가운데(동료는 주인, 자동 사냥은 시작 자리)
            float3  _bodyPosition{}; ///< 줍는 몸의 자리
            float32 _radius{ 0.0f }; ///< 찾는 반지름
            float32 _reach{ 0.0f };  ///< 이 안이면 바로 줍는다
        };

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( PickupComponent );

        static constexpr const utf8* kSpawnedName = "Pickup"; ///< `spawn` 이 만든 오브젝트의 이름(같은 이름이면 저장소가 `_2` 를 붙인다)
        /** @brief 든 조각을 코덱 상태 바이트로만 싣습니다(`io.reflected`, 조각은 값 코덱 `InventorySlot::serializeState`). */
        static constexpr bool kStateBytesRoot = true;
        /** @brief `collectNearest` 가 쓰는 블랙보드 칸입니다. 쓰는 조종자가 선언합니다. */
        static constexpr BlackboardKey<float3>  kPositionKey{ "PickupPosition" };
        static constexpr BlackboardKey<float32> kDistanceKey{ "PickupDistance" };

        /**
         * @brief @p search 의 원 안에서 가장 가까운 줍는 것을 찾아, 닿았으면 @p bagOwner 의 가방에 넣고 아니면 그 자리를 칸에 적습니다.
         * @details 게임 스레드(틱 밖)에서 부른다. @p inoutRefused 는 건너뛰고, 가방이 받지 않으면 거기에 적고 false 입니다.
         */
        [[nodiscard]] static bool collectNearest( Blackboard& blackboard, GameObjectManager& manager, const GameObject& bagOwner, const Search& search, GameObjectHandle& inoutRefused );

        explicit PickupComponent( GameObject& owner );
        ~PickupComponent() override;

        /** @brief 씬 데이터의 아이템(`_itemID` · `_count`)을 조각으로 세우고(`spawn` 이 넣은 조각이 있으면 그대로 둔다) 같은 오브젝트의 상호작용 완료를 듣습니다. */
        void onBeginPlay() override;

        /**
         * @brief 프리팹 @p prefabPath(모습 · 상호작용 · 이 컴포넌트)를 @p position 에 세워 아이템 조각 @p item 을 쥐입니다. 못 세우면 오류를 남기고 nullptr 입니다(빈 조각이면 조용히 nullptr).
         * @details 버리기 화면 · 서버의 버리기 처리가 부른다. 모습과 줍는 상호작용은 프리팹 데이터다(`CharacterEquipmentComponent` 의 `_pickupPrefab`) — 세운 것은 다시 상호작용으로 주울 수 있다.
         *          부르는 쪽은 nullptr 이면 조각을 가방에 돌려준다(잃지 않는다).
         */
        [[nodiscard]] static GameObject* spawn( GameObjectManager& manager, string_view prefabPath, const InventorySlot& item, const float3& position );

        /**
         * @brief 가방 @p bag(캐릭터의 것 — 명령 `CharacterEquipmentComponent::pickUpItem` 이 입구를 지난 뒤 넘긴다)에 이 조각을 모두 넣고 오브젝트를 없앱니다.
         * @details @p bagObject 는 그 가방의 주인 오브젝트다(되감기가 그 `IItemCollector` 에서 도로 뺀다). 다 들어가지 않으면 `NoRoom`, 전리품을 서버가 지급하는
         *          협동 클라이언트(`CoopGroupComponent::canGrantLoot`)면 `NotUsable` 이고 아무것도 바꾸지 않는다. 협동 파티의 서버에서는 `giveTo` 와 같이 전리품 규칙이 고른 사람의 가방에 들어간다.
         */
        [[nodiscard]] InventoryCommandResult pickUp( Inventory& bag, const GameObject& bagObject );
        /** @brief 개발 명령 `pickup.give <object> <target>` — 이름 @p targetName 의 오브젝트가 이 조각을 줍습니다(`giveTo`). 시나리오가 입력 없이 줍기를 만든다. */
        FUNCTION( DevCommand = "pickup.give", Tooltip = "Make the named object pick this world item up" )
        bool giveToNamed( const hashed_string& targetName );

        const InventorySlot& getItem() const { return _item; }
        /** @brief `spawn` 이 이것을 세운 프리팹 경로입니다. 씬에 둔 것은 비어 있습니다 — 복제가 씬 픽업(두 쪽에 이미 있다)과 플레이 중 생긴 것(클라이언트에 세워야 한다)을 이것으로 가릅니다. */
        const string& getSpawnPrefab() const { return _spawnPrefab; }

        /** @brief 든 조각의 개체 상태(내구도 · 꾸미기 · 뗀 부품)까지입니다(`Inventory::serializeSlot`). id · 수만 실리면 주운 물건이 새것이 된다. */
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );

    protected:
        /** @brief 닿은 몸이 줍습니다(`_bPickUpOnTouch`, 받을 가방이 있는 몸만 — 없는 몸은 조용히 지나간다). */
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        /** @brief 상호작용을 끝낸 쪽이 줍습니다. */
        void handleUsed( const GameObject& user );
        /** @brief 조각을 비우고 오브젝트를 없앱니다. 가방 주인 @p bagObject 와 넘긴 조각을 적어 두어 파괴를 되감을 때 도로 거둡니다(`undoPickUp`). */
        void consume( const GameObject& bagObject, bool bLootTurnTaken );
        /**
         * @brief 주워 간 조각을 가방에서 도로 거둡니다(`DestroyUndo`). 넘긴 협동 파티의 줍기 차례도 되돌립니다.
         * @details 가방 주인이 되감기 기록을 가졌으면 손으로 빼지 않고, 그 기록이 주운 순간 앞으로 돌아갔을 때만 `Undone` 이다. 예산이 다했거나 막혀 돌아가지 못한 가방에는
         *          조각이 남으므로 `NotYet` 으로 답해 이 오브젝트가 되살아나지 않는다(조각이 둘이 되지 않는다).
         */
        DestroyUndoResult undoPickUp( GameObjectManager& manager, const ObjectRemovalKey& key );
        /** @brief 든 조각을 정합니다. 시작 전에 부릅니다(`spawn` · 테스트). */
        FUNCTION( TestCallable )
        void setItem( const InventorySlot& item );
        /**
         * @brief @p target 이 받을 가방(`IItemCollector::findForTarget`)에 이 조각을 모두 넣고 오브젝트를 없앱니다. 받을 가방이 없거나 차면 경고를 남기고 그대로 둡니다(false).
         * @details 게임 스레드(틱 밖)에서 부른다 — 가방은 다른 오브젝트의 상태다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool giveTo( const GameObject& target );

    private:
        Subscription _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
        PROPERTY( NoSave )
        InventorySlot _taken{}; ///< 주워 간 조각. 델리게이트 인라인 버퍼(40 B)에 담지 못해 여기 둔다 — 같은 id 의 다른 개체를 빼지 않게 내용째 든다
        PROPERTY( NoSave )
        GameObjectHandle _takenBy{}; ///< 조각을 받은 가방 주인 오브젝트
        PROPERTY( NoSave )
        optional<RewindMark> _takenMark{}; ///< 가방 주인이 되감기 기록을 가졌으면 주운 순간의 표시
        PROPERTY( RuntimeState )
        InventorySlot _item{}; ///< 든 조각(개체 상태째)
        PROPERTY( RuntimeState )
        string _spawnPrefab{}; ///< 세운 프리팹(`getSpawnPrefab`). 세이브에서 되살린 떨군 것도 다시 복제된다
        PROPERTY( DisplayName = "Item", Tooltip = "Item id of the stack (scene data; a dropped stack keeps its own instance)" )
        CatalogKey<ItemDef> _itemID{};
        PROPERTY( DisplayName = "Count", Min = 1 )
        int32 _count{ 1 };
        PROPERTY( DisplayName = "Pick Up On Touch", Tooltip = "Touching it picks it up (needs a trigger body); off: only this object's interaction" )
        uint8 _bPickUpOnTouch : 1;
        PROPERTY( NoSave )
        uint8 _bLootTurnTaken : 1; ///< 주울 때 협동 파티의 줍기 차례를 넘겼다(되감으면 되돌린다)
    };
} // namespace sw
