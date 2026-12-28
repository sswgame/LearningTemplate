/**
 * @file InventoryCommand.h
 * @brief 가방 명령의 결과와, 가방 · 장비만으로 판정하고 적용하는 가방 명령의 몸통입니다.
 * @details 가방 명령 하나는 `CharacterEquipmentComponent` 의 반사 함수 하나다(`moveItem` · `splitItem` …, 클라이언트가 부를 수 있는 것은 `FUNCTION( Server, Reliable, Validate )`).
 *          화면 · 패드 · 개발 명령 · 서버 · 리플레이가 그 함수 하나를 지나고, 명령 종류의 열거 · `switch` 는 없다 — 명령을 더하면 그 함수 하나를 더한다
 *          (언리얼 Lyra 의 인벤토리 이동 서버 RPC, 유니티 Netcode 의 ServerRpc). 리플레이 명령 트랙의 바이트는 함수 이름과 인자다(`GameCommandCall`).
 *          여기의 함수는 그 명령 함수가 부르는 판정 · 적용이다(강화 · 끼우기 · 분해 · 진화는 `ItemWorkshop`). 범위 밖 칸 · 0 이하 수량 · 가진 것보다 많은 수량(복제) ·
 *          같은 칸으로의 이동은 적용 전에 거절하고, 거절하면 아무것도 바뀌지 않는다. 클라이언트가 보낸 값은 모두 여기서 서버의 가방 · 장비와 견준다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;
    class Equipment;
    struct InventorySlot;

    /** @brief 명령 검사 · 적용의 결과입니다. 가방 화면의 상태 줄은 `DisplayName` 이다(`LocalizedText::makeEnumKey`). */
    ENUM()
    enum class InventoryCommandResult : uint8
    {
        Ok           ENUMERATOR( DisplayName = "Done." ) = 0,
        InvalidSlot  ENUMERATOR( DisplayName = "That slot cannot take it." ),    ///< 범위 밖 칸, 같은 칸으로의 이동, 없는 장비 칸
        EmptySlot    ENUMERATOR( DisplayName = "The slot is empty." ),           ///< 빈 칸을 옮기거나 쓰려 했다
        InvalidCount ENUMERATOR( DisplayName = "That amount is not possible." ), ///< 0 이하이거나 가진 것보다 많은 수량(복제 요청), 나누기에 전부를 적음
        NoRoom       ENUMERATOR( DisplayName = "Your bag is full." ),            ///< 빈 칸 · 무게가 모자라다
        Refused      ENUMERATOR( DisplayName = "You cannot equip this there." ), ///< 장비 조건 · 종류가 맞지 않는다
        NotUsable    ENUMERATOR( DisplayName = "This cannot be used." ),         ///< 쓰임이 없는 아이템이다
        OutOfReach   ENUMERATOR( DisplayName = "That is too far away." ),        ///< 주울 것이 손 닿는 거리(`CharacterEquipmentComponent::_pickupReach`) 밖이다
    };

    /**
     * @struct InventoryCommand
     * @brief 가방과 장비만으로 되는 가방 명령의 판정 · 적용입니다. 적용은 판정을 먼저 거치고, 실패하면 아무것도 바뀌지 않습니다.
     */
    struct SW_GAME_API InventoryCommand
    {
        /** @brief "칸 없음" 인자입니다(대상이 장비 칸일 때의 가방 칸 자리). */
        static constexpr int32 kNoSlot = -1;

        /** @brief 칸 @p fromSlot 의 것을 칸 @p toSlot 으로 옮깁니다. 같은 아이템이면 합치고(넘치면 남김) 다르면 바꿉니다. */
        [[nodiscard]] static InventoryCommandResult moveItem( Inventory& bag, int32 fromSlot, int32 toSlot );
        /** @brief 칸 @p fromSlot 에서 @p count 개를 떼어 빈 칸에 둡니다. 전부를 떼면 옮기기이고 가진 것보다 많으면 복제 요청이라 `InvalidCount` 입니다. */
        [[nodiscard]] static InventoryCommandResult splitItem( Inventory& bag, int32 fromSlot, int32 count );
        /** @brief 칸 @p fromSlot 에서 @p count 개를 꺼내 개체 상태째 @p outDroppedList 뒤에 붙입니다 — 월드에 놓는 일은 부르는 쪽이다. 귀속 · 서버 개체는 `Refused` 입니다. */
        [[nodiscard]] static InventoryCommandResult dropItem( Inventory& bag, int32 fromSlot, int32 count, vector<InventorySlot>& outDroppedList );
        /** @brief 칸 @p fromSlot 의 아이템을 장비 칸 @p equipSlot(비우면 받는 칸을 고른다)에 낄 수 있는지 봅니다. 바꾸지 않습니다. */
        [[nodiscard]] static InventoryCommandResult evaluateEquipItem( const Inventory& bag, const Equipment& equipment, int32 fromSlot, const hashed_string& equipSlot );
        /** @brief 칸 @p fromSlot 의 아이템을 장비 칸 @p equipSlot 에 낍니다. 벗겨진 것은 가방으로 갑니다. */
        [[nodiscard]] static InventoryCommandResult equipItem( Inventory& bag, Equipment& equipment, int32 fromSlot, const hashed_string& equipSlot );
        /** @brief 장비 칸 @p equipSlot 을 벗겨 가방에 넣습니다. */
        [[nodiscard]] static InventoryCommandResult unequipItem( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot );
        /** @brief 칸 @p fromSlot 의 아이템을 쓸 수 있는지 봅니다(쓰임 `ItemDef::_useEffect` 가 있고 서버 개체가 아니다). 바꾸지 않습니다. */
        [[nodiscard]] static InventoryCommandResult evaluateUseItem( const Inventory& bag, int32 fromSlot );
        /** @brief 칸 @p fromSlot 의 아이템 하나를 소비합니다. 쓰임의 효과는 부르는 쪽(`CharacterEquipmentComponent::useItem`)이 건다. */
        [[nodiscard]] static InventoryCommandResult useItem( Inventory& bag, int32 fromSlot );
        /** @brief 새 아이템 @p itemID 를 @p count 개 가방에 넣습니다. 모르는 아이템은 `Refused`, 0 이하 수량은 `InvalidCount`, 다 들어가지 않으면 `NoRoom` 입니다. */
        [[nodiscard]] static InventoryCommandResult giveItem( Inventory& bag, const hashed_string& itemID, int32 count );
    };
} // namespace sw
