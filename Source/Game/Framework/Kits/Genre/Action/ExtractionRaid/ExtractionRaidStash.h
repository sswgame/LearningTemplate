/**
 * @file ExtractionRaidStash.h
 * @brief 보관함과 출격 가방 · 낀 장비의 경계입니다 — 기지에서만 보관함과 가방 사이로 옮기고, 출격 중에는 주운 것이 가방에만 들어가며, 출격이 끝날 때 한 번 정산합니다.
 * @details 보관함은 공용 창고(`StorageVault`, 탭 하나), 가방은 공용 가방(`Inventory`), 낀 장비는 공용 장비(`Equipment`, 방어구 칸과 총 칸), 거점 창구는 공용 지갑 · 가게 · 제작 · 퀘스트 일지다.
 *          창구의 거래(팔기 · 사기 · 만들기 · 의뢰)는 보관함을 쓰므로 기지에서만 된다. 새로 더한 것은 그 사이의 잠금과 정산뿐이다:
 *          `deploy` 뒤에는 `take` · `store` 가 거절되고(출격 중에 주운 것을 탈출 없이 보관함에 넣지 못한다), `settle` 이 가방과 낀 장비를 통째로 보관함으로 옮기거나(탈출) 비운다(쓰러짐 · 시간 초과).
 *          끼고 벗기(`equip` · `unequip`)는 가방과 장비 칸 사이라 보관함을 거치지 않고, 그래서 출격 중에도 된다.
 *          계정(`ExtractionRaidAccount` — 보관함 · 돈 · 의뢰)만 진행 파일로 남는다. 가방과 낀 장비는 파일에 없어서 출격 중에 꺼진 판의 것은 잃은 것이다(타르코프류의 출격 장비).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameModeComponent;
    class ItemCatalog;
    class RecipeCatalog;
    class ShopCatalog;
    class ShopManager;
    struct ExtractionRaidRules;

    /**
     * @brief 거점 창구의 데이터입니다(디렉터의 씬 참조). 빌려 씁니다. 없는 칸의 거래는 열리지 않고, 셋 다 없으면 창구 없는 판입니다.
     * @details 가게는 `<Rules shop>` 하나를 쓴다. 의뢰의 보상은 그 가게의 통화라 의뢰에는 가게가 있어야 한다. 의뢰 목표는 처치(`kKillObjective`, 대상은 `<Bot id>`)와
     *          납품(`kDeliverObjective`, 창구에서 보관함의 `item` 을 낸다) 둘이다.
     */
    struct ExtractionRaidCounter
    {
        static constexpr const utf8* kKillObjective    = "Kill";
        static constexpr const utf8* kDeliverObjective = "Deliver";

        const ShopCatalog*   _pShops{ nullptr };
        const RecipeCatalog* _pRecipes{ nullptr };
        const QuestCatalog*  _pQuests{ nullptr };
    };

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

    /** @brief 판을 넘어 남는 것 — 진행 파일 하나입니다. 셋을 한 파일에 써서 물건만 팔리거나 돈만 느는 틈이 없다. */
    struct SW_KIT_API ExtractionRaidAccount
    {
        static constexpr StateFormatDesc kStateFormat{ "XRAC" };

        StorageVault _vault;
        Wallet       _wallet{};
        QuestLog     _quests; ///< 의뢰

        SW_DECLARE_STATE_IO();
    };

    /**
     * @class ExtractionRaidStash
     * @brief 계정 하나(보관함 · 돈 · 의뢰)와 출격 가방 하나, 장비 칸입니다. 아이템 · 의뢰 카탈로그는 빌리므로 이 객체보다 오래 살아야 합니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API ExtractionRaidStash
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief @p quests 는 창구의 의뢰입니다. 의뢰가 없는 판은 빈 카탈로그다. */
        ExtractionRaidStash( const ItemCatalog& items, const ExtractionRaidRules& rules, const QuestCatalog& quests = QuestCatalog::getEmpty() );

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

        // ---- 거점 창구(기지에서만) ----
        /** @brief 보관함 칸 @p stashSlot 의 겹침을 통째로 가게에 팝니다. 잠겼거나 비었거나 가게가 사지 않으면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool sell( ShopManager& shops, const hashed_string& shopID, int32 stashSlot );
        /** @brief @p itemID 하나를 사서 보관함에 넣습니다. 돈 · 자리가 모자라면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool buy( ShopManager& shops, const hashed_string& shopID, const hashed_string& itemID );
        /** @brief 보관함의 재료로 @p recipeID 를 한 번 만듭니다. 재료 · 자리가 모자라면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool craft( const RecipeCatalog& recipes, const hashed_string& recipeID );
        /**
         * @brief 의뢰 @p questID 를 받거나, 받은 의뢰면 지금 단계의 납품 목표에 보관함의 아이템을 모자란 만큼 냅니다. 끝낸 단계의 보상은 지갑에 넣습니다.
         * @return 받았거나 하나라도 냈으면 true 입니다.
         */
        [[nodiscard]] bool useQuest( const hashed_string& questID );
        /** @brief 봇 @p botID 를 쓰러뜨렸음을 의뢰에 알립니다(출격 중에도 센다). 끝낸 단계의 보상은 지갑에 넣습니다. */
        void notifyKill( const hashed_string& botID );

        /**
         * @brief 출격을 끝내고 정산합니다. @p bExtracted 면 가방의 칸을 차례로, 이어 낀 장비를 보관함에 옮기고(자리가 없는 것은 잃는다), 아니면 다 잃습니다. 가방과 장비 칸은 비고 보관함의 잠금이 풀립니다.
         * @details 출격 중이 아니면(이미 정산했거나 나서지 않았다) 아무것도 바꾸지 않고 빈 정산입니다.
         */
        [[nodiscard]] ExtractionRaidSettlement settle( bool bExtracted );

        /** @brief 진행 파일에 남기는 계정입니다(디렉터가 `PlayerStatsSubsystem::saveProgress` · `resetProgress` 에 넘긴다). */
        const ExtractionRaidAccount& getAccount() const { return _account; }
        const Wallet&                getWallet() const { return _account._wallet; }
        const QuestLog&              getQuests() const { return _account._quests; }
        const Inventory&             getVaultTab() const { return _account._vault.getTab( 0 ); }
        const Inventory&             getBag() const { return _bag; }
        const Equipment&             getEquipment() const { return _equipment; }
        int32                        getVaultItemCount( const hashed_string& itemID ) const { return _account._vault.getItemCount( itemID ); }
        /** @brief 보관함에 든 모든 아이템 개수의 합입니다. */
        int32 countVaultItems() const { return computeTotalCount( getVaultTab() ); }
        /** @brief 가방에 든 모든 아이템 개수의 합입니다. 낀 장비는 세지 않습니다. */
        int32 countBagItems() const { return computeTotalCount( _bag ); }
        /** @brief 가방에 든 것과 낀 장비를 합친 개수입니다(출격에 건 것 전부). 끼고 벗어도 그대로이고 주워야 늡니다. */
        int32 countCarriedItems() const;

        /** @brief 판 @p gameMode 의 진행 파일을 계정으로 읽습니다(`PlayerStatsSubsystem::openProgress` — 거절한 파일이면 계정은 그대로다). 파일 이름이 틀렸으면 false 입니다. */
        [[nodiscard]] bool openAccount( const GameModeComponent& gameMode );

        /** @brief 계정 · 가방 · 낀 장비 · 잠금을 씁니다. 아이템 카탈로그와 장비 칸 구성은 생성자가 받은 것이라 싣지 않습니다. 읽은 장비 가운데 지금 칸에 낄 수 없는 것은 가방으로 갑니다. */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief @p inventory 의 칸마다 든 개수의 합입니다. */
        static int32 computeTotalCount( const Inventory& inventory );
        /** @brief 의뢰 일지가 낸 단계 보상(가게 통화의 돈)을 지갑에 넣습니다. */
        void payRewards();
        FUNCTION( TestCallable )
        bool isLocked() const { return _bLocked == SW_TRUE; }

    private:
        ExtractionRaidAccount _account;
        Inventory             _bag;
        Equipment             _equipment; ///< 칸은 `ExtractionRaidRules::makeGearLayout` 이다
        uint8                 _bLocked : 1;
    };
} // namespace sw
