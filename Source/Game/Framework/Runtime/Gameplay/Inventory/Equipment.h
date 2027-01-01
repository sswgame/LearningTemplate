/**
 * @file Equipment.h
 * @brief 장비 슬롯입니다. 슬롯 이름과 받는 종류(반지 슬롯 두 개가 같은 "Ring" 을 받음), 장착 조건, 끼기와 벗기, 인벤토리와 주고받기, 능력치 합을 다룹니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/EquipmentCondition.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;

    class ItemCatalog;
    class StatBlock;

    /** @brief 장비 슬롯 하나입니다. */
    REFLECT( DevReflect )
    struct EquipmentSlot
    {
        REFLECT_BODY( DevReflect );
        InventorySlot _item{};
        hashed_string _name{};                  ///< "Ring1"
        hashed_string _accept{};                ///< 받는 `ItemDef::_equipSlot`("Ring")
        uint8         _bSuppressed{ SW_FALSE }; ///< 장착 조건이 깨져 낀 채로 숨겨졌는지 여부(`EquipBreakPolicy::KeepHidden`). 숨겨진 슬롯은 능력치와 다른 조건에서 세지 않는다
    };

    /** @brief 끼기와 벗기의 결과입니다. */
    ENUM( Data = "InventoryCommandResult" )
    enum class EquipResult : uint8
    {
        Ok                 ENUMERATOR( Data = InventoryCommandResult::Ok ) = 0,
        UnknownSlot        ENUMERATOR( Data = InventoryCommandResult::InvalidSlot ),
        UnknownItem        ENUMERATOR( Data = InventoryCommandResult::Refused ),
        WrongSlot          ENUMERATOR( Data = InventoryCommandResult::Refused ),   ///< 그 슬롯이 받지 않는 아이템
        InventoryFull      ENUMERATOR( Data = InventoryCommandResult::NoRoom ),    ///< 벗은 것을 둘 인벤토리 공간이 없다
        ConditionNotMet    ENUMERATOR( Data = InventoryCommandResult::Refused ),   ///< 아이템의 장착 조건(`<Requires>`)이 맞지 않는다
        RefusedByDependent ENUMERATOR( Data = InventoryCommandResult::Refused ),   ///< 이 변화가 다른 장비의 조건을 깨는데 그 장비가 벗기를 거부한다(`EquipBreakPolicy::RefuseUnequip`)
        EmptySlot          ENUMERATOR( Data = InventoryCommandResult::EmptySlot ), ///< 벗을 것이 없다
        Excluded           ENUMERATOR( Data = InventoryCommandResult::Refused ),   ///< 다른 칸의 장비와 함께 낄 수 없는 조합이다(`<Exclusive>`)
        BodyUnsupported    ENUMERATOR( Data = InventoryCommandResult::Refused ),   ///< 이 몸이 받지 못하는 채널을 아이템이 꼭 써야 한다(`<BodyChannel required>`)
        Count,
    };

    /**
     * @class Equipment
     * @brief 한 캐릭터의 장비입니다. 슬롯 구성은 장르마다 다르므로 데이터로 받습니다. 예를 들어 `"Head,Body,MainHand,Ring1:Ring,Ring2:Ring"` 처럼 "이름:받는 종류" 로 적고, 종류를 생략하면 이름과 같습니다.
     * @details 능력치 합(`computeStats`)은 낀 아이템 중 숨김이 아닌 것의 `ItemDef::_stats` 와 강화 단계의 능력치를 더한 값이다. 착용 효과(`collectWornEffects`)와 함께
     *          `CharacterEquipmentComponent` 가 어빌리티 시스템에 건다.
     *
     *          장착 조건: 끼기는 "끼운 뒤의 상태" 에서 그 아이템의 조건을 판정한다. 끼기, 벗기, 캐릭터 태그 변경, 체형 변경 같은 모든 변화 뒤에는 다른 장비의 조건을
     *          다시 검사하고, 깨진 것을 아이템의 정책대로 처리한다. 정책은 함께 벗기(@p outListRemoved 로 돌려줌), 낀 채 숨기기, 거부하기 중 하나이다.
     *          조건끼리 순환하는 데이터는 로드 오류이므로(`EquipmentCondition::tryGetConditionCycle`) 이 처리는 항상 끝난다. 세트 조건은 만들 때 받은 세트 정보로 검사한다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API Equipment
    {
    public:
        REFLECT_BODY( DevReflect );

        /**
         * @brief 칸 구성을 정하고 모두 비운 장비를 만듭니다. 카탈로그와 세트 정보는 소유하지 않고 참조만 합니다(복사 · 대입이 되도록 포인터로 쥔다).
         * @param pSetLookup 세트 조건이 참조할 세트 정보입니다. 세트가 없는 게임은 nullptr 를 적는다 — 그때 세트 조건은 맞지 않습니다.
         * @param pCharacter 캐릭터 조건(태그 · 체형)이 참조할 정보입니다. 그런 조건이 없는 게임은 nullptr 를 적는다 — 그때 태그와 체형은 비어 있습니다.
         */
        Equipment( const ItemCatalog& catalog, string_view slotLayout, const IEquipmentSetLookup* pSetLookup, const EquipmentCharacterContext* pCharacter );
        /** @brief 빌린 캐릭터 정보가 바뀌었습니다 — 조건을 다시 검사합니다. 함께 벗겨진 것은 @p inventory 로 가고, 자리가 없으면 그 넘침 목록으로 간다. */
        void settleCharacterChange( Inventory& inventory );

        /**
         * @brief @p slot 에 @p item 을 낍니다. 원래 끼고 있던 것과 조건이 깨져 함께 벗겨진 것은 @p outListRemoved 로 나옵니다. 원래 끼고 있던 것이 먼저 나옵니다.
         * @details 실패하면 아무것도 바뀌지 않는다.
         */
        EquipResult equip( const hashed_string& slot, const InventorySlot& item, vector<InventorySlot>& outListRemoved );
        /** @brief 인벤토리 슬롯의 아이템을 낍니다. 빈 장비 슬롯을 자동으로 고르려면 @p slot 을 비웁니다. 벗은 것은 인벤토리로 가며, 공간이 없으면 모두 되돌립니다. */
        EquipResult equipFromInventory( Inventory& inventory, int32 inventorySlot, const hashed_string& slot = hashed_string{} );
        /** @brief 함께 벗겨진 것까지 포함해 벗고 인벤토리에 넣습니다. 공간이 없거나 거부되면 그대로 두고 false 를 반환합니다. */
        [[nodiscard]] bool unequipToInventory( const hashed_string& slot, Inventory& inventory );
        /**
         * @brief 차림을 저장된 @p listWorn 으로 통째로 바꿉니다(이름과 아이템만 봅니다). 지금 낀 것은 사라진다 — 저장 이전의 차림이다.
         * @details 모두 놓은 뒤 조건을 한 번 정리한다 — 하나씩 `equip` 하면 아직 놓지 않은 칸에 기대는 조건이 깨진 것으로 보이고, 낀 채 숨김인 아이템은 늘 거부된다.
         *          낄 수 없는 것(없어진 칸 · 아이템, 받지 않는 칸, 조건이 깨져 함께 벗는 것)은 @p inventory 로 가고, 자리가 없으면 그 넘침 목록으로 간다(잃지 않는다).
         */
        void restoreWorn( const vector<EquipmentSlot>& listWorn, Inventory& inventory );
        /**
         * @brief 낀 칸의 목록(칸 이름 + 아이템 인스턴스 `Inventory::serializeSlot`)을 씁니다 · 읽습니다. 쓸 때는 지금 낀 칸을, 읽을 때는 읽은 칸을 @p outListWorn 에 둡니다.
         * @details 읽은 목록은 부르는 쪽이 끝까지 읽은 뒤 `restoreWorn` 에 넘긴다 — 그 사이에 인스턴스 값을 지금 판으로 올리는 쪽(`CharacterEquipmentComponent`)이 있어 읽기와 끼기를 나눴다.
         */
        void serializeWorn( StateIO& io, vector<EquipmentSlot>& outListWorn ) const;
        /** @brief 낀 아이템의 인스턴스 상태(피해, 떨어져 나간 부품, 꾸미기 값)를 바꿉니다. 슬롯이 비어 있으면 false 입니다. */
        [[nodiscard]] bool setEquippedInstance( const hashed_string& slot, const InventorySlot& item );
        /** @brief 칸의 장비를 없앱니다(강화 파괴). 조건이 깨진 다른 장비는 @p inventory 로 가고 자리가 없으면 넘침 목록으로 간다. 비었으면 false 입니다. */
        [[nodiscard]] bool destroyEquipped( const hashed_string& slot, Inventory& inventory );
        /** @brief 낀 장비가 주는 지속 이펙트를 모읍니다. 숨김이 아닌 장비의 `wornEffects`, 끼운 아이템의 `wornEffects`, 채운 세트 효과 · 태그 수 효과입니다. */
        void collectWornEffects( vector<EquipmentWornEffect>& outListEffect ) const;
        /**
         * @brief @p listSlot 의 낀 장비(빈 칸 · 숨김 칸 제외) 가운데 @p tag 나 그 하위 태그를 단 것의 수입니다. 끼운 아이템(보석)의 태그는 세지 않습니다.
         * @details 태그 수 효과(`EquipmentTagSetDef`)가 단계를 고르는 값이고 화면 · 감시 값(`Equipment.WornTagCount`)이 같은 값을 보인다.
         */
        static int32 countWornTag( const vector<EquipmentSlot>& listSlot, const ItemCatalog& catalog, TagID tag );

        /** @brief 끼기의 결과를 상태를 바꾸지 않고 미리 확인합니다. 슬롯 종류, 장착 조건, 다른 장비의 거부까지 검사합니다. */
        EquipResult evaluateEquip( const hashed_string& slot, const hashed_string& itemID ) const;
        bool        canEquip( const hashed_string& slot, const hashed_string& itemID ) const { return evaluateEquip( slot, itemID ) == EquipResult::Ok; }
        /** @brief 그 아이템을 받는 슬롯입니다. 빈 슬롯을 먼저 고르고, 빈 슬롯이 없으면 첫 슬롯을 고릅니다. 받는 슬롯이 없으면 빈 이름입니다. */
        hashed_string        findSlotFor( const hashed_string& itemID ) const;
        const InventorySlot* findEquipped( const hashed_string& slot ) const;
        /** @brief 슬롯의 아이템이 조건이 깨져 숨김 상태이면 true 입니다. */
        bool isSuppressed( const hashed_string& slot ) const;
        void computeStats( StatBlock& outStats ) const;
        /** @brief 낀 아이템 중 숨김이 아닌 것의 능력치(강화 포함)에서 @p name 한 칸의 합입니다. `computeStats` 와 같은 값을 `StatBlock` 할당 없이 구하니 프레임마다 읽는 값(HUD)이 쓴다. */
        float32                      sumStat( const hashed_string& name ) const;
        const vector<EquipmentSlot>& getSlots() const { return _listSlot; }
        bool                         hasSlot( const hashed_string& slot ) const { return findSlotIndex( slot ).has_value(); }
        const ItemCatalog&           getCatalog() const { return *_pCatalog; }
        /** @brief 슬롯, 아이템, 숨김 상태가 바뀔 때마다 늘어납니다. 외형 해석이 이 값을 보고 다시 계산합니다. */
        uint32 getRevision() const { return _revision; }
        /** @brief 개정 번호를 @p previous 보다 크게 잇습니다(`Inventory::continueRevisionAfter` 와 같은 까닭). */
        void continueRevisionAfter( uint32 previous ) { _revision = _revision > previous ? _revision : previous + 1; }

    private:
        [[nodiscard]] optional<int32> findSlotIndex( const hashed_string& slot ) const;
        /** @brief 능력치를 주는 슬롯의 정의입니다. 비었거나 숨김이거나 모르는 아이템이면 nullptr 입니다(`computeStats` · `sumStat` 이 함께 쓴다). */
        const ItemDef* findStatDef( const EquipmentSlot& slot ) const;
        /** @brief 능력치의 원천을 차례로 넘깁니다 — 낀 아이템과 강화 단계의 묶음은 @p visitBlock, 부옵션 한 줄은 @p visitValue 다. `computeStats` 와 `sumStat` 이 같은 원천을 읽는다. */
        template <typename BlockVisitor, typename ValueVisitor>
        void forEachStatSource( BlockVisitor&& visitBlock, ValueVisitor&& visitValue ) const;
        /** @brief 지금 몸이 그 아이템을 입을 수 있는지입니다(`EquipmentCharacterContext::_canBodyWear`). 묻는 곳이 없는 게임은 늘 입는다. */
        bool canBodyWear( const hashed_string& itemID ) const;
        bool isEveryConditionMet( const ItemDef& def, const vector<EquipmentSlot>& listSlot, int32 slotIndex ) const;
        /** @brief @p itemID 가 @p selfSlotIndex 밖의 낀 장비와 함께 못 끼는 조합인지입니다(숨김 칸도 낀 것이다). */
        bool isExcludedByWorn( const hashed_string& itemID, const vector<EquipmentSlot>& listSlot, int32 selfSlotIndex ) const;
        /**
         * @brief @p inoutListSlot 의 깨진 조건을 정책대로 정리합니다. @p bAllowRefuse 가 true 이면 거부 정책이 결과를 `RefusedByDependent` 로 만듭니다.
         * @details 조건이 다시 맞으면 숨김을 해제하는 것도 여기서 한다.
         */
        EquipResult settleConditions( vector<EquipmentSlot>& inoutListSlot, bool bAllowRefuse, vector<InventorySlot>& outListRemoved ) const;
        /** @brief 슬롯 @p slotIndex 에 @p item 을 둔 시험 상태를 만들고 판정합니다. */
        EquipResult makeTrialEquip( const optional<int32> foundSlot, const InventorySlot& item, vector<EquipmentSlot>& outListSlot, vector<InventorySlot>& outListRemoved ) const;
        /** @brief 시험해 본 상태를 실제 상태로 반영하고, 실제로 바뀌었으면 버전을 올립니다. */
        void commitSlots( vector<EquipmentSlot>&& listSlot );
        /** @brief 슬롯을 비웁니다. 벗은 것과 함께 벗겨진 것이 @p outListRemoved 로 나오고, 벗은 것이 먼저입니다. 실패하면 아무것도 바뀌지 않습니다. */
        EquipResult unequip( const hashed_string& slot, vector<InventorySlot>& outListRemoved );

    private:
        vector<EquipmentSlot>            _listSlot;
        const ItemCatalog*               _pCatalog;
        const IEquipmentSetLookup*       _pSetLookup;
        const EquipmentCharacterContext* _pCharacter; ///< 캐릭터가 든 조건 정보(빌림)
        uint32                           _revision;
    };
} // namespace sw
