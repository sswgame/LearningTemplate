/**
 * @file LootCatalog.h
 * @brief 전리품 테이블입니다. 가중치 뽑기, 횟수 범위, "아무것도 없음" 가중치, 항상 주는 항목(확률), 테이블 안의 테이블, 행운 배율을 지원합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;

    /**
     * @brief 아이템 하나와 뽑기 가중치만 적는 줄의 스키마입니다(`<Entry item="green" weight="40"/>`, `XMLFields::readProperties`).
     * @details 카트 순위 테이블(`KartItemCatalog`)과 파티 아이템 스폰(`PartyItemSpawner`)이 읽는다. 통화 · 개수 · 하위 테이블까지 적는 전리품 줄은 아래 `LootEntryParams` 다.
     */
    REFLECT()
    struct SW_GAME_API WeightedItemParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "item", Required )
        CatalogKey<ItemDef> _itemID{}; ///< 공통 `ItemCatalog` 의 아이템 id(다른 파일이라 읽는 쪽이 경기 · 무대를 열 때 본다)
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
    };

    /**
     * @brief `<Entry>` 와 `<Always>` 속성의 스키마입니다(`XMLFields::readProperties`). 속성 이름은 필드 이름에서 `_` 를 뺀 것입니다.
     * @details 적지 않은 필드는 여기 초기값이고, 범위 밖 값은 로드 오류입니다(자르지 않는다). `max` 를 적지 않으면 `min` 과 같습니다(정해진 개수).
     *          `item` · `currency` · `table` 중 정확히 하나를 적는다. 통화는 아이템이 아니라 지갑(`Wallet`)으로 가고, `min` · `max` 가 금액이다(Lyra 도 통화를 아이템 정의 밖에 둔다).
     */
    REFLECT()
    struct LootEntryParams
    {
        REFLECT_BODY();

        PROPERTY()
        CatalogKey<ItemDef> _item{}; ///< 줄 아이템 ID
        PROPERTY()
        hashed_string _currency{}; ///< 줄 통화 이름(지갑 통화, 장르가 정한다)
        PROPERTY()
        string _table{}; ///< 비어 있지 않으면 이 테이블을 굴린다
        PROPERTY( Min = 0 )
        float32 _weight{ 1.0f };
        PROPERTY( Min = 0, Max = 1 )
        float32 _chance{ 1.0f }; ///< 항상 주는 항목의 확률
        PROPERTY( Min = 0 )
        int32 _min{ 1 };
        PROPERTY( Min = 0 )
        optional<int32> _max{}; ///< 비면 `min` 과 같다. `min` 보다 작으면 오류다
        PROPERTY( Tooltip = "Condition this line needs (empty: always)" )
        string _when{}; ///< 거짓이면 이 줄을 뺀다(가중치 합에도 들지 않는다)
    };

    /**
     * @brief `<Table>` 하나의 스키마입니다.
     * @details `rollsMax` 를 적지 않으면 `rolls` 와 같습니다.
     */
    REFLECT()
    struct LootTableParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _rolls{ 1 };
        PROPERTY( Min = 0 )
        optional<int32> _rollsMax{}; ///< 비면 `rolls` 와 같다. `rolls` 보다 작으면 오류다
        PROPERTY( Min = 0 )
        float32 _none{ 0.0f }; ///< "아무것도 없음" 가중치
        PROPERTY( XMLForm = Repeated, Name = "Entry" )
        vector<LootEntryParams> _listEntry{}; ///< 가중치로 뽑는 줄
        PROPERTY( XMLForm = Repeated, Name = "Always" )
        vector<LootEntryParams> _listAlways{}; ///< 굴릴 때마다 확률로 따로 판정하는 줄
    };

    struct DeterministicRandom32;
    class GameplayContext;
    class ItemStackList;
    class Wallet;
    class XMLNode;

    /** @brief 테이블의 항목 하나입니다. 아이템 · 통화 · 다른 테이블 중 하나입니다. */
    struct LootEntry
    {
        hashed_string _itemID{};
        hashed_string _currency{}; ///< 비어 있지 않으면 이 통화를 지갑에 더한다(개수가 금액)
        hashed_string _tableID{};  ///< 비어 있지 않으면 이 테이블을 굴린다
        float32       _weight{ 1.0f };
        float32       _chance{ 1.0f }; ///< 항상 주는 항목의 확률(0..1)
        int32         _minCount{ 1 };
        int32         _maxCount{ 1 };
        ConditionExpr _when{}; ///< 비면 늘 열려 있다
    };

    /** @brief 테이블 하나입니다. */
    struct LootTableDef
    {
        hashed_string     _id{};
        vector<LootEntry> _listEntry{};  ///< 가중치로 하나씩 뽑는다
        vector<LootEntry> _listAlways{}; ///< 굴릴 때마다 확률로 따로 판정한다
        float32           _noneWeight{ 0.0f };
        int32             _minRolls{ 1 };
        int32             _maxRolls{ 1 };
    };

    /**
     * @class LootCatalog
     * @brief `<LootCatalog><Table id="wolf" rolls="1" rollsMax="2" none="10"><Entry item="pelt" weight="10" min="1" max="2"/><Entry table="gems" weight="1"/>
     *        <Always item="meat" chance="0.75"/></Table></LootCatalog>` 를 읽고 굴립니다.
     * @details 결과는 `ItemStackList` 에 추가하며 같은 아이템은 합친다. 통화 줄(`<Entry currency="Coins" min="5" max="10"/>`)은 지갑에 더한다.
     *          테이블 안의 테이블은 `kDepthLimits` 깊이까지만 따라간다. 서로를 참조하는 테이블에서 멈추기 위해서다.
     *          난수는 부르는 쪽이 넘긴다. 시드가 같으면 같은 전리품이 나오므로 리플레이와 테스트에 쓸 수 있다.
     *          줄의 조건(`when="flag(questStarted)"`)은 굴리는 쪽이 넘긴 문맥으로 보고, 거짓인 줄은 가중치 합 전에 뺀다(WoW 의 퀘스트 드롭 · 엘든 링의 조건부 드롭). 조건 없는 표는 문맥이 있어도 결과가 같다.
     */
    class SW_GAME_API LootCatalog : public GameCatalog<LootTableDef, XMLCatalog<LootCatalog>>
    {
        friend class XMLCatalog<LootCatalog>;

    public:
        // 원소 이름이다(`loadRoot` 가 읽고 편집 모델이 찾아 더한다).
        static constexpr const utf8* kTableElement = "Table";

        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<LootCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".loot.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `LootCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "LootCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        /** @brief 테이블 안의 테이블을 따라가는 깊이 상한입니다(뿌리 테이블이 깊이 0). 서로를 참조하는 테이블에서 멈춘다. */
        static constexpr ReadLimits kDepthLimits = ReadLimits::depthOnly( 8 );
        /**
         * @brief 굴리기 한 번이 판정하는 줄(항상 주는 항목 · 뽑기 한 번)의 상한입니다. 넘으면 오류를 남기고 거기서 멈춥니다.
         * @details 깊이 상한만으로는 서로를 부르는 표의 굴림 수가 깊이만큼 거듭제곱으로 불어 게임 스레드가 멈춘다(`rolls="100"` 이면 100^8). 쓰는 표는 굴림 수가 한 자리다.
         */
        static constexpr int32 kMaxRollSteps = 4096;

        /**
         * @brief 테이블을 굴려 아이템은 @p outItems 에, 통화는 @p outWallet 에 더합니다. 테이블이 없으면 false 입니다.
         * @param pContext 줄의 `when` 을 보는 문맥. nullptr 는 문맥 없는 굴리기이고, 조건 있는 줄을 가진 표(안쪽 표 포함)면 오류(`LootTable.ContextMissing`)를 남기고 아무것도 주지 않은 채 false 입니다.
         * @param luck "없음" 가중치를 나누고, 항상 주는 항목의 확률에 곱한다(1 이면 그대로)
         */
        bool roll( const hashed_string& tableID, const GameplayContext* pContext, DeterministicRandom32& random, ItemStackList& outItems, Wallet& outWallet, float32 luck = 1.0f ) const;
        /**
         * @brief 지갑이 없는 쪽(카트 · 배틀로얄 상자)의 굴리기입니다. 통화 줄이 나오면 오류 로그를 남기고 그 줄은 주지 않습니다(지갑이 필요한 표다).
         */
        bool roll( const hashed_string& tableID, const GameplayContext* pContext, DeterministicRandom32& random, ItemStackList& outItems, float32 luck = 1.0f ) const;
        /** @brief 아이템 하나가 나올 확률의 근삿값입니다. 한 번 굴릴 때를 기준으로 하고, 테이블 안의 테이블과 항상 주는 항목을 포함합니다. 도감과 툴팁에 씁니다. 문맥 규칙은 `roll` 과 같습니다(빠지면 0). */
        float32 computeDropChance( const hashed_string& tableID, const hashed_string& itemID, const GameplayContext* pContext ) const;
        /** @brief 한 번 뽑을 때의 몫이 @p share 인 줄이 @p table 을 한 번 굴리는 동안 한 번도 뽑히지 않을 확률의 근삿값입니다. 굴림 수는 최소와 최대의 가운데로 친다. */
        static float32 computeMissChance( const LootTableDef& table, float32 share );
        /** @brief 줄의 조건이 @p pContext 에서 참이면 true 입니다. 조건 없는 줄은 늘 참, 문맥이 없으면 조건 줄은 거짓입니다. */
        static bool isOpen( const LootEntry& entry, const GameplayContext* pContext );
        /** @brief 뽑기 줄의 가중치입니다. 닫힌 줄과 음수는 0 입니다(`DeterministicRandom32::sumWeights` 의 고르기 · 확률 계산이 같은 값을 본다). */
        static float32 getOpenWeight( const LootEntry& entry, const GameplayContext* pContext );

    private:
        struct RollSteps;

        static constexpr const utf8* kXMLRootName = "LootCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadTable( const XMLNode& node, ValidationContext& context );
        bool                         rollInto( const hashed_string& tableID, const GameplayContext* pContext, DeterministicRandom32& random, ItemStackList& outItems, Wallet* pOutWallet, float32 luck ) const;
        /** @brief 문맥 없이 조건 줄이 있는 표를 쓰려 하면 오류를 남기고 true 입니다. */
        bool isContextMissing( const LootTableDef& table, const GameplayContext* pContext ) const;
        /** @brief 굴리기가 따라가는 깊이까지의 표에 조건 있는 줄이 있으면 true 입니다. */
        bool hasCondition( const LootTableDef& table, uint32 depth, RollSteps& inoutSteps ) const;
        void rollTable( const LootTableDef& table, DeterministicRandom32& random, ItemStackList& outItems, Wallet* pOutWallet, float32 luck, uint32 depth, RollSteps& inoutSteps ) const;
        void giveEntry( const LootEntry& entry, DeterministicRandom32& random, ItemStackList& outItems, Wallet* pOutWallet, float32 luck, uint32 depth, RollSteps& inoutSteps ) const;
        /** @brief 안쪽 표로 들어갈 때마다 @p inoutSteps 를 하나 쓴다. 굴리기와 같은 까닭(서로 부르는 표가 깊이만큼 거듭제곱으로 분다)이다. */
        float32 computeEntryChance( const LootEntry& entry, const hashed_string& itemID, uint32 depth, RollSteps& inoutSteps ) const;
        float32 computeTableChance( const LootTableDef& table, const hashed_string& itemID, uint32 depth, RollSteps& inoutSteps ) const;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<LootCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, LootCatalog );
} // namespace sw
