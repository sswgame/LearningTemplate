/**
 * @file ItemWorkshop.h
 * @brief 장비 개체를 손보는 일 — 어빌리티 칸에 끼우기 · 빼기, 강화, 부옵션 재설정, 분해, 진화 · 되돌리기입니다. 가방 명령(`InventoryCommand`)과 서버가 같은 검사를 거칩니다.
 * @details 대상은 장비 칸 이름이 있으면 낀 장비, 없으면 가방 칸입니다(언리얼 Lyra 의 인벤토리 아이템 인스턴스처럼 상태는 그 개체가 든다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Equipment;
    class Inventory;
    class ItemCatalog;
    struct DeterministicRandom32;
    struct EnhanceLevelDef;
    struct InventorySlot;
    struct ItemDef;

    /** @brief 마지막 강화의 결과입니다. */
    ENUM()
    enum class EnhanceResult : uint8
    {
        None       ENUMERATOR( DisplayName = "No enhancement yet." ) = 0,                     ///< 강화를 한 적이 없다
        Success    ENUMERATOR( DisplayName = "Enhancement succeeded." ),                      ///< 한 단계 올랐다
        Kept       ENUMERATOR( DisplayName = "Enhancement failed. The level is unchanged." ), ///< 실패했고 단계는 그대로다
        Downgraded ENUMERATOR( DisplayName = "Enhancement failed and the level dropped." ),   ///< 실패해 한 단계 내려갔다
        Destroyed  ENUMERATOR( DisplayName = "The item was destroyed." ),                     ///< 실패해 장비가 사라졌다
    };

    /** @brief 가방 명령 하나의 결과 기록입니다. 원격으로 부른 쪽은 결과를 나중에 받으므로 화면은 반환값 대신 이 기록의 `_count` 가 바뀐 것을 본다. */
    REFLECT()
    struct InventoryCommandReport
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _count{ 0 }; ///< 지금까지 답한 명령 수. 0 이면 아직 결과가 없다
        PROPERTY()
        InventoryCommandResult _result{ InventoryCommandResult::Ok };
        PROPERTY()
        EnhanceResult _enhance{ EnhanceResult::None }; ///< 이 명령이 강화를 굴렸으면 그 결과, 아니면 `None`
    };

    /**
     * @struct ItemWorkshop
     * @brief 장비 개체 상태(끼운 것 · 강화 단계)를 바꾸는 연산입니다. 실패하면 아무것도 바뀌지 않습니다.
     */
    struct SW_GAME_API ItemWorkshop
    {
        /** @brief 대상 장비입니다. @p equipSlot 이 있으면 그 칸에 낀 것, 없으면 가방 칸 @p bagSlot 입니다. 비었거나 서버 개체(`InventorySlot::_instanceID`)면 nullptr 입니다. */
        static const InventorySlot* findTarget( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot );

        /** @brief 가방 칸 @p gemSlot 의 아이템을 대상의 어빌리티 칸 @p socket 에 끼울 수 있는지입니다. 이미 끼운 칸이면 바꿔 끼운다. 개체 상태가 있는 것(강화 · 꾸미기 · 서버 개체)은 끼우면 그 상태를 잃으므로 `Refused` 입니다. */
        [[nodiscard]] static InventoryCommandResult evaluateSocket( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 gemSlot, int32 socket );
        /** @brief 끼웁니다. 칸에는 끼운 묶음의 품질까지 남고, 그 칸에 있던 것은 품질째 가방으로 돌아온다(자리가 없으면 `NoRoom`). */
        [[nodiscard]] static InventoryCommandResult socket( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 gemSlot, int32 socket );
        [[nodiscard]] static InventoryCommandResult evaluateUnsocket( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 socket );
        /** @brief 가방 칸 @p gemSlot 의 것을 끼울 첫 빈 어빌리티 칸입니다(화면의 "끼우기"). 빈 칸이 없거나 종류가 맞는 칸이 없으면 없음입니다. */
        static optional<int32> findFreeSocket( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 gemSlot );
        /** @brief 대상의 끼운 것 가운데 마지막 어빌리티 칸입니다(화면의 "빼기"). 끼운 것이 없으면 없음입니다. */
        static optional<int32> findLastFilledSocket( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot );
        /** @brief 어빌리티 칸 @p socket 의 것을 빼 가방에 넣습니다. */
        [[nodiscard]] static InventoryCommandResult unsocket( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 socket );

        /** @brief 대상을 한 단계 강화할 수 있는지입니다. 재료는 개체 상태가 없는 것만 셉니다(강화 · 끼운 장비가 재료로 사라지지 않게). 돈은 지갑을 든 쪽이 봅니다. */
        [[nodiscard]] static InventoryCommandResult evaluateEnhance( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot );
        /** @brief 대상의 다음 강화 단계 줄입니다. 강화할 수 없으면 nullptr 입니다. */
        static const EnhanceLevelDef* findNextEnhanceLevel( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot );
        /** @brief 다음 강화의 성공 확률(%, 실패 누적 포함)입니다. 강화할 단계가 없으면 없음입니다. */
        static optional<float32> findEnhanceChancePercent( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot );
        /**
         * @brief 재료를 쓰고 @p random 을 한 번 굴려 강화합니다. 파괴되면 끼운 것은 가방(자리가 없으면 넘침 목록)으로 돌아옵니다.
         * @param outResult 성공했을 때(`Ok` 를 돌려줄 때)만 씁니다.
         */
        [[nodiscard]] static InventoryCommandResult enhance( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, DeterministicRandom32& random, EnhanceResult& outResult );

        /** @brief 대상의 부옵션을 앞의 @p lockedCount 줄만 두고 다시 굴릴 수 있는지입니다. 부옵션이 없는 아이템은 `NotUsable`, 붙지 않은 줄이나 전부를 잠그면 `InvalidCount` 입니다. 돈은 지갑을 든 쪽이 봅니다. */
        [[nodiscard]] static InventoryCommandResult evaluateReroll( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 lockedCount );
        [[nodiscard]] static InventoryCommandResult reroll( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 lockedCount, DeterministicRandom32& random );

        /** @brief 대상이 지금 진화할 수 있는 아이템 id 입니다(적힌 순서, 화면의 분기 선택). 조건 · 재료 · 새 형태를 받을 수 있는지까지 봅니다. */
        static void collectEvolveTargets( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, vector<hashed_string>& outListTarget );
        /**
         * @brief 대상을 @p targetID 아이템으로 바꿀 수 있는지입니다. 조건(강화 단계 · 아이템 · 재료)이 안 맞으면 `NotUsable`,
         *        새 아이템이 지금 상태(칸 종류 · 끼운 것 · 강화 단계 · 장착 조건)를 받지 못하면 `Refused` 입니다.
         */
        [[nodiscard]] static InventoryCommandResult evaluateEvolve( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, const hashed_string& targetID );
        /** @brief 아이템 · 재료를 가방에서 빼고 대상을 바꿉니다. 끼운 것 · 강화 단계는 남고, 외형 상태(뗀 부품 · 피해 · 꾸미기)와 내구도는 새 아이템의 것이 됩니다. */
        [[nodiscard]] static InventoryCommandResult evolve( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, const hashed_string& targetID );
        [[nodiscard]] static InventoryCommandResult evaluateDevolve( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot );
        /** @brief 앞 아이템으로 되돌립니다(되돌릴 수 있는 분기를 지난 것만). 재료는 돌려주지 않습니다. */
        [[nodiscard]] static InventoryCommandResult devolve( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot );

        [[nodiscard]] static InventoryCommandResult evaluateDisassemble( const Inventory& bag, int32 bagSlot );
        /** @brief 가방 칸의 아이템 하나를 재료로 바꿉니다(`<Salvage>` + 강화 단계의 `<Salvage>`). 끼운 것은 돌려받습니다. */
        [[nodiscard]] static InventoryCommandResult disassemble( Inventory& bag, int32 bagSlot );

        /**
         * @brief @p level 단계로 올리는 강화를 @p random 으로 한 번 굴려 단계와 실패 누적을 고칩니다. 비용은 부르는 쪽이 치릅니다.
         * @details 가방의 강화와 온라인 서버의 강화(장비 개체)가 이 판정 하나를 쓴다. 파괴면 장비를 없애는 일도 부르는 쪽이 한다.
         */
        [[nodiscard]] static EnhanceResult rollEnhance( const EnhanceLevelDef& level, DeterministicRandom32& random, int32& inoutEnhanceLevel, int32& inoutFailCount );
        /** @brief 아이템 @p oldDef 의 개체가 @p newDef 로 바뀌어도 지금 상태(칸 종류 · 끼운 것의 id @p listSocketed · 강화 단계)를 그대로 받을 수 있는지입니다. 가방의 진화와 온라인 서버의 진화가 함께 씁니다. */
        [[nodiscard]] static bool canHoldForm( const ItemCatalog& catalog, const ItemDef& oldDef, const ItemDef& newDef, const vector<hashed_string>& listSocketed, int32 enhanceLevel );
    };
} // namespace sw
