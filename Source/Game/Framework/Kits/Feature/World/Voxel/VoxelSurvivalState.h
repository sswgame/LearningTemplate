/**
 * @file VoxelSurvivalState.h
 * @brief 플레이어 한 사람의 가방 · 핫바 · 제작 대기열 · 도구 · 몸 상태 규칙입니다. 가방 · 제작 · 강화 · 허기는 공용 `Inventory` · `Crafter` · `ItemWorkshop` · `NeedSet` 을 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"

namespace sw
{
    class Archive;
    class ItemCatalog;
    class NeedCatalog;
    struct ItemDef;
    struct VoxelBlockDef;

    /** @brief 든 아이템에서 읽는 능력치의 이름입니다. 그 밖의 이름을 적은 아이템 표로는 플레이어가 시작하지 않는다. */
    struct VoxelItemStat
    {
        static constexpr utf8 kAttack[] = "attack";
        static constexpr utf8 kTier[]   = "tier";  ///< 얻을 수 있는 블록 등급
        static constexpr utf8 kSpeed[]  = "speed"; ///< 캐는 속도 배수. 강화 단계의 값은 그 위에 더한다

        static constexpr const utf8* kArrName[] = { kAttack, kTier, kSpeed };
    };

    /** @brief 블록 하나를 지금 든 것으로 캘 때의 값입니다. */
    struct VoxelMining
    {
        float32 _seconds{ 0.0f };
        bool    _bDrops{ false };          ///< 도구 등급이 모자라면 부서져도 얻지 못한다
        bool    _bUsesDurability{ false }; ///< 맞는 도구를 써서 내구도가 준다
    };

    /**
     * @class VoxelSurvivalState
     * @brief 가방 36 칸(앞 9 칸이 핫바)과 고른 칸, 제작 대기열, 고른 레시피, 체력 · 허기를 가집니다. 카탈로그는 빌리며 이 객체보다 오래 살아야 합니다.
     */
    class SW_KIT_API VoxelSurvivalState
    {
    public:
        static constexpr int32           kHotbarSlotCount = 9;
        static constexpr int32           kSlotCount       = 36;
        static constexpr StateFormatDesc kStateFormat{ "VXSV" };
        static constexpr utf8            kHealthNeed[] = "health"; ///< 수치 표(`NeedCatalog`)에 있어야 하는 욕구 id(아래도). 플레이어가 시작할 때 본다
        static constexpr utf8            kHungerNeed[] = "hunger";

        VoxelSurvivalState();

        /** @brief 가방 · 대기열을 비우고 몸 상태를 처음으로 두고 카탈로그를 겁니다. 수치 표에는 `kHealthNeed` · `kHungerNeed` 가 있어야 합니다. */
        void initialize( const ItemCatalog& items, const RecipeCatalog& recipes, const NeedCatalog& needs );
        bool isInitialized() const { return _bag.has_value(); }

        /** @brief 넣고 넣은 개수를 반환합니다(가득 차면 덜 들어간다). */
        int32 give( const hashed_string& itemID, int32 count );
        /** @brief 고른 칸에서 하나를 씁니다. 비었으면 false 입니다. */
        [[nodiscard]] bool consumeSelected();

        void select( int32 slotIndex );
        void selectRelative( int32 offset );
        /** @brief 핫바 밖(9 칸 이후)에서 다음 찬 칸을 고른 칸과 맞바꿉니다(같은 아이템이면 합친다). 바꿀 것이 없으면 false 입니다. */
        bool swapSelectedWithBag();

        int32                getSelectedIndex() const { return _selectedIndex; }
        const InventorySlot& getSelectedSlot() const;
        const Inventory*     findBag() const { return _bag.has_value() ? &*_bag : nullptr; }
        const ItemDef*       findHeldDef() const;
        int32                countItem( const hashed_string& itemID ) const;

        /** @brief 지금 든 것으로 몹을 때리는 피해입니다. 아이템의 `attack` 값이고 최소 1(맨손)입니다. */
        int32 getAttackDamage() const;
        /** @brief 지금 든 것으로 @p block 을 캐는 값입니다. */
        VoxelMining evaluateMining( const VoxelBlockDef& block ) const;
        /** @brief 캔 블록의 얻을 것을 넣고, 맞는 도구면 내구도를 1 깎습니다(창작 모드에서는 부르지 않는다). */
        void applyMining( const VoxelMining& mining, const hashed_string& dropID );

        /** @brief @p station(빈 이름이면 맨손)에서 만들 수 있는 다음 레시피를 고릅니다. 그 자리의 레시피가 없으면 빈 이름입니다. */
        hashed_string        cycleRecipe( const hashed_string& station );
        const hashed_string& getRecipeID() const { return _recipeID; }
        /** @brief 고른 레시피를 만듭니다. 걸리는 시간이 있으면 대기열(화로 · 양조)에 넣습니다. 고른 것이 @p station 의 것이 아니면 먼저 고릅니다. */
        CraftResult craft( const hashed_string& station );
        /** @brief 대기열을 @p deltaTime 만큼 진행해 끝난 것을 가방에 넣습니다. */
        void  update( float32 deltaTime );
        int32 getQueueSize() const;
        /** @brief 가방의 첫 강화할 수 있는 장비를 한 단계 강화합니다(재료가 있어야 한다). 대상이 없으면 `NotUsable` 입니다. */
        InventoryCommandResult enchant();

        // ---- 몸 상태(허기 · 체력). 수치 표의 시간 단위는 1 초다 ----
        /** @brief 시간을 흘립니다. 허기가 줄고, 다 떨어지면 체력이 깎입니다(창작 모드에서는 부르지 않는다). */
        void advanceNeeds( float32 deltaTime );
        /** @brief 고른 칸이 먹을 것(수치 표에 그 아이템 이름의 행동)이고 체력이나 허기가 덜 찼으면 하나를 먹습니다. */
        [[nodiscard]] bool eatSelected();
        void               damage( float32 amount );
        /** @brief 쓰러진 뒤 몸 상태만 처음으로 되돌립니다(가방은 그대로 — 마인크래프트의 keepInventory). */
        void    revive();
        float32 getHealth() const;
        float32 getHunger() const;

        SW_DECLARE_STATE_IO();

    private:
        const RecipeDef* findRecipe( const hashed_string& recipeID ) const;

    private:
        optional<Inventory>   _bag;
        optional<Crafter>     _crafter;
        const ItemCatalog*    _pItems;
        const RecipeCatalog*  _pRecipes;
        const NeedCatalog*    _pNeeds;
        NeedSet               _needs;
        DeterministicRandom32 _random;
        hashed_string         _recipeID;
        int32                 _selectedIndex;
        int32                 _bagCursor; ///< `swapSelectedWithBag` 이 마지막으로 바꾼 칸
    };
} // namespace sw
