/**
 * @file InventoryCommand.h
 * @brief 가방을 바꾸는 명령 하나(칸 조작 · 장착 · 줍기 · 제작 · 사기)를 값 하나로 적은 명령입니다. 화면 · 패드 · 개발 명령 · 서버가 같은 명령과 같은 검사를 거치고, 리플레이 명령 트랙의 바이트도 이 형식 하나입니다.
 * @details 멀티플레이에서는 클라이언트가 이 명령을 요청으로 보내고 서버가 같은 `validate` 를 거쳐 정본 인벤토리에 적용한다(언리얼 Lyra 의 인벤토리 이동 서버 RPC, 유니티 Netcode 의 ServerRpc).
 *          검사는 형식 한 곳이다 — 범위 밖 칸 · 0 이하 수량 · 가진 것보다 많은 수량(복제) · 같은 칸으로의 이동은 적용 전에 거절한다. 그래서 화면에서 막은 길과 서버가 막는 길이 갈리지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Base/GameData/CustomizationValueSet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BitReader;
    class BitWriter;
    class Inventory;
    class Equipment;
    struct InventorySlot;

    /**
     * @brief 명령 종류입니다. 번호가 리플레이 · 서버 요청 바이트에 실리므로 뒤에만 더합니다.
     * @details 화면 명령(`UIScreen::runCommand`) · 줄 명령(`RowPanelScreen::runCommand`)처럼 함수 이름으로 바꾸지 않는다: 이 값은 한 객체의 함수 호출이 아니라 밖으로 나가는 데이터이고
     *          (요청마다 1 바이트, 받는 쪽이 `validate` 로 거른다) 종류마다 적용하는 주인이 다르다(가방 `apply` · `CharacterEquipmentComponent` · 제작 대기열 · 가게).
     *          이름을 실으면 요청마다 이름 글이 붙고, 서버가 클라이언트가 보낸 이름으로 반사 함수를 부르게 된다.
     *          종류를 더하면 여기 열거자 한 줄과 그 종류의 검사 · 적용 몸통(`validate` · `apply` 나 적용하는 주인)이다. `read` 의 범위는 열거 정보에서 읽는다.
     */
    ENUM()
    enum class InventoryCommandKind : uint8
    {
        Move = 0,         ///< 칸 → 칸. 같은 아이템이면 합치고(넘치면 남김) 다르면 바꾼다
        Split,            ///< 칸에서 `_count` 개를 떼어 빈 칸에 둔다
        Drop,             ///< 칸에서 `_count` 개를 꺼내 월드에 떨어뜨린다(꺼낸 조각은 부르는 쪽이 받는다)
        Equip,            ///< 칸의 아이템을 장비 칸 `_equipSlot` 에 낀다(비우면 받는 칸을 고른다)
        Unequip,          ///< 장비 칸 `_equipSlot` 을 벗겨 가방에 넣는다
        Use,              ///< 칸의 아이템 하나를 쓴다(쓰임 `ItemDef::_useEffect` 가 있는 것만)
        Sort,             ///< 가방을 정렬하고 겹칠 수 있는 것을 합친다
        Give,             ///< 새 아이템 `_itemID` 를 `_count` 개 가방에 넣는다(개발 명령 · 보상)
        SetCustomization, ///< 장비 칸 `_equipSlot` 에 낀 인스턴스의 꾸미기 값 `_value` 하나를 바꾼다(염색). 스키마가 필요해 `CharacterEquipmentComponent` 가 적용한다
        PickUp,           ///< 월드 아이템 오브젝트 `_pickupName` 을 통째로 가방에 줍는다. 월드가 필요해 `CharacterEquipmentComponent` 가 적용한다
        Craft,            ///< 레시피 `_itemID` 를 `_count` 번 제작 대기열에 넣는다(재료가 가방에서 나간다). 대기열을 든 쪽(`Crafter` 의 주인)이 적용한다
        CancelCraft,      ///< 제작 대기열 `_fromSlot` 번을 빼고 재료를 가방에 돌려준다. 대기열을 든 쪽이 적용한다
        Buy,              ///< 가게 상품 `_itemID` 를 `_count` 개 사서 가방에 넣는다. 가게 · 지갑을 든 쪽(`ShopManager` 의 주인)이 적용한다
        Socket,           ///< 가방 칸 `_fromSlot` 의 아이템을 대상의 어빌리티 칸 `_count` 번에 끼운다. 대상은 장비 칸 `_equipSlot`, 비우면 가방 칸 `_toSlot`
        Unsocket,         ///< 대상의 어빌리티 칸 `_count` 번의 것을 빼 가방에 넣는다
        Enhance,          ///< 대상을 한 단계 강화한다. 난수 · 지갑이 필요해 `CharacterEquipmentComponent` 가 적용한다
        Disassemble,      ///< 가방 칸 `_fromSlot` 의 아이템 하나를 분해한다
        Evolve,           ///< 대상을 아이템 `_itemID` 로 진화시킨다. 대상은 장비 칸 `_equipSlot`, 비우면 가방 칸 `_toSlot`
        Devolve,          ///< 대상을 진화 앞 아이템으로 되돌린다
        Reroll,           ///< 대상의 부옵션을 앞의 `_count` 줄만 두고 다시 굴린다. 난수 · 지갑이 필요해 `CharacterEquipmentComponent` 가 적용한다
    };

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
    };

    /**
     * @struct InventoryCommand
     * @brief 가방 조작 하나입니다. 필요 없는 칸은 기본값 그대로 둡니다.
     */
    struct SW_GAME_API InventoryCommand
    {
        static constexpr int32 kNoSlot = -1;
        /** @brief 이름 칸 하나의 바이트 상한입니다. `read` 가 이보다 긴 이름을 거절하므로 `write` 도 쓰지 않는다. */
        static constexpr int32 kMaxNameBytes = 64;

        hashed_string        _equipSlot{};         ///< `Equip` · `Unequip` · `SetCustomization` 의 장비 칸 이름, `Socket` · `Unsocket` · `Enhance` · `Reroll` 의 낀 대상
        hashed_string        _itemID{};            ///< `Give` · `Evolve` 의 아이템 id, `Craft` 의 레시피 id, `Buy` 의 상품 id
        hashed_string        _pickupName{};        ///< `PickUp` 의 월드 아이템 오브젝트 이름
        CustomizationValue   _value{};             ///< `SetCustomization` 의 값
        int32                _fromSlot{ kNoSlot }; ///< 가방 칸(Move · Split · Drop · Equip · Use · Socket 의 끼울 것 · Disassemble), `CancelCraft` 의 대기열 번호
        int32                _toSlot{ kNoSlot };   ///< 가방 칸(Move, `_equipSlot` 이 빈 Socket · Unsocket · Enhance · Reroll 의 대상)
        int32                _count{ 0 };          ///< Split · Drop · Give · Craft · Buy 의 수량, Socket · Unsocket 의 어빌리티 칸 번호, Reroll 의 잠근 줄 수
        InventoryCommandKind _kind{ InventoryCommandKind::Move };

        /**
         * @brief 지금 가방 @p bag 과 장비 @p equipment 에 대해 이 명령이 적용될 수 있는지 봅니다. 바꾸지 않습니다. 서버는 받은 요청을 이것으로 먼저 거른다.
         * @details `SetCustomization` 는 칸에 낀 것이 있는지까지 보고, `PickUp` · `Craft` · `CancelCraft` · `Buy` 는 늘 Ok 다. 값 · 월드 아이템 검사는 적용하는 `CharacterEquipmentComponent` 가,
         *          레시피 · 상품 검사는 대기열(`Crafter`) · 가게(`ShopManager`)가 한다.
         */
        [[nodiscard]] InventoryCommandResult validate( const Inventory& bag, const Equipment& equipment ) const;
        /**
         * @brief 검사한 뒤 적용합니다. 실패하면 아무것도 바뀌지 않습니다. `Drop` 이 꺼낸 조각(개체 상태째)은 @p outDroppedList 뒤에 붙습니다 — 월드에 놓는 일은 부르는 쪽이다.
         * @details `Use` 는 하나를 소비만 한다(쓰임 `_useEffect` 의 효과는 `CharacterEquipmentComponent` 가 건다). `SetCustomization` · `PickUp` · `Craft` · `CancelCraft` · `Buy` · `Enhance` · `Reroll` 은 가방 · 장비만으로 적용할 수 없어 `InvalidSlot` 이다.
         */
        [[nodiscard]] InventoryCommandResult apply( Inventory& bag, Equipment& equipment, vector<InventorySlot>& outDroppedList ) const;

        /**
         * @brief 리플레이 명령 트랙에 싣습니다(`ControlSystem::acceptCommand`).
         * @return 이름 칸이 `kMaxNameBytes` 를 넘으면 오류를 남기고 아무것도 쓰지 않은 채 false 입니다. 부르는 쪽은 명령을 적용하지 않는다(재생이 그 바이트를 읽지 못해 갈린다).
         */
        [[nodiscard]] bool write( BitWriter& writer ) const;
        /** @brief `write` 의 바이트를 읽습니다. 넘침이거나 종류가 범위 밖이면 false 이고 값은 그대로입니다. 칸 · 수량 검사는 `validate` 가 한다. */
        [[nodiscard]] bool read( BitReader& reader );
    };
} // namespace sw
