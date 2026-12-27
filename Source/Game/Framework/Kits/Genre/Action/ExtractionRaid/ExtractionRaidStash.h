/**
 * @file ExtractionRaidStash.h
 * @brief 보관함과 출격 가방 · 낀 장비의 경계입니다 — 기지에서만 보관함과 가방 사이로 옮기고, 출격 중에는 주운 것이 가방에만 들어가며, 출격이 끝날 때 한 번 정산합니다.
 * @details 보관함은 공용 창고(`StorageVault`, 탭 하나), 가방은 공용 가방(`Inventory`), 낀 장비는 공용 장비(`Equipment`, 방어구 칸 하나)다. 새로 더한 것은 그 사이의 잠금과 정산뿐이다:
 *          `deploy` 뒤에는 `take` · `store` 가 거절되고(출격 중에 주운 것을 탈출 없이 보관함에 넣지 못한다), `settle` 이 가방과 낀 장비를 통째로 보관함으로 옮기거나(탈출) 비운다(쓰러짐 · 시간 초과).
 *          끼고 벗기(`equip` · `unequip`)는 가방과 장비 칸 사이라 보관함을 거치지 않고, 그래서 출격 중에도 된다.
 *          보관함만 진행 파일로 남는다(`save` · `load`). 가방과 낀 장비는 파일에 없어서 출격 중에 꺼진 판의 것은 잃은 것이다(타르코프류의 출격 장비).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameModeComponent;
    class ItemCatalog;
    struct ExtractionRaidRules;

    /** @brief 보관함과 가방 사이로 옮긴 결과입니다. */
    ENUM()
    enum class ExtractionRaidTransfer : uint8
    {
        Done = 0,
        Locked,  ///< 출격 중이라 보관함이 잠겨 있다
        Missing, ///< 그 칸에 그만큼 없다
        NoRoom   ///< 받는 쪽에 자리가 없다
    };

    /** @brief 출격 한 번의 정산입니다. */
    REFLECT()
    struct ExtractionRaidSettlement
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState, Min = 0 )
        int32 _keptCount{ 0 }; ///< 보관함으로 간 개수
        PROPERTY( RuntimeState, Min = 0 )
        int32 _lostCount{ 0 }; ///< 잃은 개수(쓰러짐 · 시간 초과의 가방 전부, 탈출했어도 보관함에 자리가 없던 것)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _keptValue{ 0 }; ///< 보관함으로 간 것의 값(`ItemDef::_value` 의 합)

        /** @brief @p itemID @p count 개를 적습니다 — 보관함에 들어갔으면(@p bKept) 개수와 값을, 아니면 잃은 개수를 더합니다. 가방 칸과 낀 장비가 같은 셈을 씁니다. */
        void record( const ItemCatalog& items, const hashed_string& itemID, int32 count, bool bKept );
    };

    /**
     * @class ExtractionRaidStash
     * @brief 보관함 하나와 출격 가방 하나, 방어구 장비 칸 하나입니다. 아이템 카탈로그는 빌리므로 이 객체보다 오래 살아야 합니다.
     */
    class SW_KIT_API ExtractionRaidStash
    {
    public:
        ExtractionRaidStash( const ItemCatalog& items, const ExtractionRaidRules& rules );

        /** @brief 보관함 칸 @p stashSlot 에서 @p count 개를 가방으로 꺼냅니다. 실패하면 아무것도 바뀌지 않습니다. */
        ExtractionRaidTransfer take( int32 stashSlot, int32 count );
        /** @brief 가방 칸 @p bagSlot 에서 @p count 개를 보관함에 넣습니다. 실패하면 아무것도 바뀌지 않습니다. */
        ExtractionRaidTransfer store( int32 bagSlot, int32 count );
        /** @brief 보관함의 @p itemID 가 @p count 개보다 적으면 모자란 만큼 채우고 채운 수를 반환합니다(기지의 보급). 출격 중이거나 자리가 없으면 덜 채웁니다. */
        int32 supply( const hashed_string& itemID, int32 count );
        /** @brief 출격합니다. 정산까지 보관함이 잠깁니다. */
        void deploy() { _bLocked = SW_TRUE; }
        /** @brief 출격 중에 주운 @p itemID 를 가방에 넣고 넣은 수를 반환합니다(자리가 모자라면 일부만). 기지에서는 줍지 못해 0 입니다. */
        int32 loot( const hashed_string& itemID, int32 count );
        /** @brief 가방의 @p itemID 를 @p count 개 씁니다(탄 · 치료). 모자라면 쓰지 않고 false 입니다. */
        [[nodiscard]] bool consume( const hashed_string& itemID, int32 count );
        /** @brief 가방 칸 @p bagSlot 의 장비 하나를 낍니다. 끼던 것은 가방으로 옵니다. 그 칸이 비었거나 받는 장비 칸이 없거나 벗은 것을 둘 자리가 없으면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool equip( int32 bagSlot );
        /** @brief 낀 장비 하나를 벗어 가방에 넣습니다. 낀 것이 없거나 가방에 자리가 없으면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool unequip();
        /**
         * @brief 출격을 끝내고 정산합니다. @p bExtracted 면 가방의 칸을 차례로, 이어 낀 장비를 보관함에 옮기고(자리가 없는 것은 잃는다), 아니면 다 잃습니다. 가방과 장비 칸은 비고 보관함의 잠금이 풀립니다.
         * @details 출격 중이 아니면(이미 정산했거나 나서지 않았다) 아무것도 바꾸지 않고 빈 정산입니다.
         */
        [[nodiscard]] ExtractionRaidSettlement settle( bool bExtracted );

        bool             isLocked() const { return _bLocked == SW_TRUE; }
        const Inventory& getVaultTab() const { return _vault.getTab( 0 ); }
        const Inventory& getBag() const { return _bag; }
        const Equipment& getEquipment() const { return _equipment; }
        int32            getVaultItemCount( const hashed_string& itemID ) const { return _vault.getItemCount( itemID ); }
        /** @brief 보관함에 든 모든 아이템 개수의 합입니다. */
        int32 countVaultItems() const { return computeTotalCount( _vault.getTab( 0 ) ); }
        /** @brief 가방에 든 모든 아이템 개수의 합입니다. 낀 장비는 세지 않습니다. */
        int32 countBagItems() const { return computeTotalCount( _bag ); }
        /** @brief 가방에 든 것과 낀 장비를 합친 개수입니다(출격에 건 것 전부). 끼고 벗어도 그대로이고 주워야 늡니다. */
        int32 countCarriedItems() const;

        /** @brief 보관함을 판 @p gameMode 의 진행 파일(씬 칸 `_progressFile`)에서 읽습니다. 플랫폼이 서지 않았거나 파일이 없으면 그대로 둡니다. 읽지 못했거나 틀렸으면 오류를 남기고 그대로 두며, 그 파일은 이 실행의 `save` 가 덮지 않습니다(`PlayerStatsSubsystem` 이 기억한다). */
        void load( const GameModeComponent& gameMode );
        /** @brief 보관함을 판 @p gameMode 의 진행 파일에 씁니다. 쓰지 못하면(이 실행이 거절한 파일 포함) 경고를 남깁니다. */
        void save( const GameModeComponent& gameMode ) const;

        /** @brief 보관함 · 가방 · 낀 장비 · 잠금을 씁니다. 아이템 카탈로그와 장비 칸 구성은 생성자가 받은 것이라 싣지 않습니다. 읽은 장비 가운데 지금 칸에 낄 수 없는 것은 가방으로 갑니다. */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief @p inventory 의 칸마다 든 개수의 합입니다. */
        static int32 computeTotalCount( const Inventory& inventory );

    private:
        StorageVault _vault;
        Inventory    _bag;
        Equipment    _equipment; ///< 칸은 `ExtractionRaidRules::_armorSlot` 하나다
        uint8        _bLocked : 1;
    };
} // namespace sw
