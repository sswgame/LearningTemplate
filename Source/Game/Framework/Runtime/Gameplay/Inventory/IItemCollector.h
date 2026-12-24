/**
 * @file IItemCollector.h
 * @brief 아이템을 받는 가방 주인이 내보내는 리플렉션 인터페이스입니다. 아이템 상자 · 채집 지점 같은 범용 장치가 가방 주인의 구체 형식을 모르고 아이템을 넣습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/IDestroyHandler.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectHandle;
    class Inventory;
    struct InventorySlot;

    /** @brief `IItemCollector::receiveItem` 의 결과입니다. 넣거나 하나도 넣지 않는다(일부만 넣지 않는다). */
    enum class ItemGrantResult : uint8
    {
        Granted, ///< 모두 넣었다
        NoRoom,  ///< 가방에 모두 들어갈 자리(슬롯 · 무게)가 없다 — 아무것도 넣지 않았다. 가방이 없으면 받는 쪽이 없다(`findForTarget` 이 nullptr)
    };

    /**
     * @class IItemCollector
     * @brief 가방(`Inventory`) 하나에 아이템을 넣는 계약입니다. 가방 주인(조종자의 `InventoryComponent` · 캐릭터의 `CharacterEquipmentComponent`)이 포트 멤버로 내보내고(`PROPERTY( Interface = IItemCollector )`), 주는 쪽은
     *        `findForTarget` 으로 찾는다. 지갑 · 퀘스트 같은 다른 상태는 이 계약에 넣지 않는다.
     * @details 언리얼 Lyra 의 `ULyraInventoryManagerComponent::AddItemDefinition` 을 픽업이 부르는 자리이고, 찾기는 유니티 `GetComponent<IItemCollector>()` 와 같다.
     *          모두 넣거나 하나도 넣지 않으므로 주는 쪽은 거절이면 아이템을 소비하지 않는다(상자는 닫힌 채, 채집 횟수는 그대로).
     */
    REFLECT( Interface, Category = "Inventory", DisplayName = "Item Receiver", Tooltip = "Contract of the bag owner that accepts items from pickups, item boxes and gathering nodes" )
    struct SW_GAME_API IItemCollector
    {
        REFLECT_BODY();

        virtual ~IItemCollector() = default;

        /** @brief @p item × @p count 를 모두 넣습니다. 다 들어가지 않으면 아무것도 넣지 않고 그 까닭을 돌려줍니다. */
        [[nodiscard]] virtual ItemGrantResult receiveItem( const hashed_string& item, int32 count ) = 0;
        /** @brief 조각 @p stack 을 개체 상태(내구도 · 꾸미기)째 모두 넣습니다. 다 들어가지 않으면 아무것도 넣지 않습니다. 월드에 놓인 아이템(`PickupComponent`)을 주울 때 쓴다 — id 로 다시 넣으면 닳은 장비가 새것이 된다.
         *         넣었으면 @p outTakeBack 은 그 조각을 도로 거두는 일입니다(월드 아이템의 파괴를 되감을 때). 거둘 수 없는 가방은 거절하는 일을 줍니다. */
        [[nodiscard]] virtual ItemGrantResult receiveStack( const InventorySlot& stack, DestroyUndo& outTakeBack ) = 0;

        /**
         * @brief @p target 이 받을 가방입니다. @p target 자신이 내보내면 그것, 아니면 @p target 의 폰을 쥔 조종자 오브젝트가 내보내는 것입니다(가방은 조종자 쪽 — 언리얼 PlayerState 자리).
         * @return 없으면 nullptr 입니다. 다른 오브젝트를 읽으므로 게임 스레드(틱 밖)에서 부릅니다.
         */
        [[nodiscard]] static IItemCollector* findForTarget( const GameObject& target );

        /** @brief 가방 주인 포트의 `receiveItem` 몸통입니다. @p pBag 에 모두 들어갈 자리가 있을 때만 넣습니다. 가방이 없으면(아직 열리지 않음) 자리가 없다. */
        [[nodiscard]] static ItemGrantResult addItemToBag( Inventory* pBag, const hashed_string& item, int32 count );
        /** @brief 가방 주인 포트의 `receiveStack` 몸통입니다. 가방이 없으면 자리가 없다. */
        [[nodiscard]] static ItemGrantResult addStackToBag( Inventory* pBag, const InventorySlot& stack );
        /** @brief 가방 주인 오브젝트 @p bagObject 에서 아이템을 빼는 함수입니다(`makeBagTakeBack`). 모자라거나 가방이 없으면 아무것도 빼지 않고 false 입니다. */
        using BagRemoveFunction = bool ( * )( GameObject& bagObject, const hashed_string& item, int32 count );
        /** @brief 가방 주인 포트의 `makeTakeBack` 몸통입니다. 주인이 이번 되감기로 가방을 스스로 되돌리면 빼지 않습니다. */
        [[nodiscard]] static DestroyUndo makeBagTakeBack( const GameObjectHandle& bagObject, const InventorySlot& stack, BagRemoveFunction pRemove );
    };

    /**
     * @brief 주인 @p TOwner 의 공개 `receiveItem` · `receiveStack` 으로 아이템 받기 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = IItemCollector )` 를 붙인
     *        `ItemReceiverPort<TOwner> _port{ *this };` 멤버 하나로 계약을 내보낸다(포트 몸통을 클래스마다 다시 쓰지 않는다). 주인의 두 함수는 `addItemToBag` · `addStackToBag` 로 가방에 넣는다.
     */
    template <typename TOwner>
    struct ItemReceiverPort final : IItemCollector
    {
        explicit ItemReceiverPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        [[nodiscard]] ItemGrantResult receiveItem( const hashed_string& item, int32 count ) override { return _owner->receiveItem( item, count ); }
        [[nodiscard]] ItemGrantResult receiveStack( const InventorySlot& stack, DestroyUndo& outTakeBack ) override
        {
            const ItemGrantResult result = _owner->receiveStack( stack );
            if ( result == ItemGrantResult::Granted )
                outTakeBack = _owner->makeTakeBack( stack );
            return result;
        }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
