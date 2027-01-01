/**
 * @file CharacterCatalog.h
 * @brief 캐릭터 카탈로그(`*.characters.xml`)입니다. 캐릭터 하나의 몸 · 모습 · 능력 세트 · 태그 · 크기 범위 · 장비 · 역할(길들이기 · 영입)을 한 항목에 적습니다.
 * @details XML 형식:
 * @code
 *     <CharacterCatalog loot="guid:…">
 *       <Character id="town_guard" body="guid:…" appearance="guard" abilitySet="HubResident" tags="Role.Guard">
 *         <Scale min="0.9" max="1.2"/>                     <!-- 고정이면 min = max. 적지 않으면 1 -->
 *         <Equipment slot="Weapon" item="sword_knight"/>   <!-- 고정 -->
 *         <Equipment slot="Head" loot="guard_helmets"/>    <!-- 루트의 전리품 카탈로그에서 가중치로 하나(없음이 나오면 비운다) -->
 *       </Character>
 *       <Character id="wolf" body="guid:…">
 *         <Tame controllerPrefab="guid:…" food="taming_meat" tool="taming_rope" maxHealthRatio="0.5" baseChance="0.2">   <!-- 길들일 수 있다(`CharacterTameDef`) -->
 *           <Evolve to="dire_wolf" friendship="60" material="taming_meat" materialCount="2" revertible="true"/>
 *         </Tame>
 *         <Recruit type="Pet" aiPrefab="guid:…" recruitWhen="reputation(wolf) &gt;= 1"/>                                <!-- 편성에 들일 수 있다(`CharacterRecruitDef`) -->
 *       </Character>
 *     </CharacterCatalog>
 * @endcode
 *          캐릭터를 더할 때 고치는 곳은 항목 하나다. 세우기는 `CharacterSpawner`, 개체마다 굴린 값은 `CharacterIdentityComponent` 가 든다.
 *          캐릭터에만 있는 규칙(길들이기 · 영입)은 항목 안의 역할 칸이고, 여러 캐릭터를 놓는 데이터(씬 · 일정)는 `CatalogKey<CharacterDef>` 로 가리킨다.
 *          역할마다 카탈로그를 따로 두면 캐릭터 하나를 더할 때 몸 · 크기 · 장비가 적힌 항목과 역할의 항목을 둘 다 고쳐야 한다.
 *          `<Evolve>` 는 공용 진화 분기(`EvolutionDef`)이고 `to` 는 같은 파일의 캐릭터여야 한다. `level` 은 같은 오브젝트의 `CharacterGrowthComponent`, `friendship` 은 충성도다.
 *          길든 생물은 아이템 · 레벨 · 충성도 · 재료 조건만 쓴다. 아이템 · 재료가 드는 분기는 저절로 진화하지 않고 보관함(`TamingRosterComponent::evolve`)에서 주인의 가방으로 치른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/EvolutionDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbilityEffectDef;
    struct AbilitySetDef;
    struct CharacterAppearanceDef;
    struct ItemDef;
    struct QuestDef;

    /** @brief 테이밍 · 먹이 주기 시도의 결과입니다. */
    ENUM()
    enum class TamingResult : uint8
    {
        None = 0,      ///< 아직 시도한 적이 없다
        Tamed,         ///< 길들였다
        Fed,           ///< 길든 상대에게 먹이를 주어 충성도가 올랐다
        RollFailed,    ///< 조건은 맞았지만 확률에 졌다(먹이는 썼고 호감이 오른다)
        NotTameable,   ///< 캐릭터의 `<Tame>` · 체력 · 시도하는 쪽의 가방이 없어 길들일 수 없다
        AlreadyTamed,  ///< 이미 길들였다
        NotTamed,      ///< 길들이지 않은 상대에게 길든 쪽 명령을 했다
        Dead,          ///< 쓰러졌다
        TooHealthy,    ///< 아직 충분히 약해지지 않았다
        NoTool,        ///< 도구가 없다
        NoFood,        ///< 먹이가 없다
        TooFar,        ///< 캐릭터의 `reach` 밖이다
        NotAuthorized, ///< 상태를 정하는 월드가 아니다(접속한 클라이언트는 의도만 보낸다)
    };

    /** @brief 편성 대상의 종류입니다. */
    ENUM()
    enum class PartyMemberType : uint8
    {
        Companion = 0, ///< 함께 싸우는 동료
        Pet,           ///< 따라다니며 줍고 주인에게 효과를 거는 펫(싸우지 않는다)
        Count,
    };

    /** @brief 길들일 수 있는 캐릭터의 규칙입니다(`<Tame>`). 몸에는 `TameableComponent` 가 있어야 합니다. */
    REFLECT()
    struct SW_GAME_API CharacterTameDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Controller prefab that takes over the pawn once tamed" )
        AssetRef<PrefabAsset> _controllerPrefab{};
        PROPERTY( Name = "food", Required, Tooltip = "Item consumed by every attempt and feeding" )
        CatalogKey<ItemDef> _food{};
        PROPERTY( Name = "tool", Tooltip = "Item the tamer must carry (not consumed); empty = none" )
        CatalogKey<ItemDef> _tool{};
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Taming, feeding and orders work only within this horizontal distance" )
        float32 _reach{ 4.0f };
        PROPERTY( Min = 0, Max = 100, Tooltip = "Loyalty lost each time the tamed creature is downed" )
        int32 _loyaltyLossOnDown{ 10 };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Attempts are possible at or below this health ratio" )
        float32 _maxHealthRatio{ 0.5f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _baseChance{ 0.25f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Chance added per affinity point" )
        float32 _chancePerAffinity{ 0.005f };
        PROPERTY( Min = 0, Max = 100, Tooltip = "Affinity gained by a failed attempt" )
        int32 _affinityPerAttempt{ 20 };
        PROPERTY( Min = 0, Max = 100 )
        int32 _startLoyalty{ 50 };
        PROPERTY( Min = 0, Max = 100 )
        int32 _loyaltyPerFeed{ 10 };
        PROPERTY( Min = 0, Max = 100, Tooltip = "A tamed creature fights only at or above this loyalty" )
        int32 _fightLoyalty{ 30 };
        PROPERTY( Min = 0, Tooltip = "Experience the tamed creature gains from each feeding (needs a Character Growth component)" )
        int32 _experiencePerFeed{ 0 };
        PROPERTY( Min = 0, Tooltip = "Experience the tamed creature gains when its own damage kills something (needs a Character Growth component)" )
        int32 _experiencePerKill{ 0 };
        PROPERTY( XMLForm = Repeated, Name = "Evolve" )
        vector<EvolutionDef> _listEvolution{}; ///< `<Evolve>` 자식. 앞에 적은 분기가 먼저다

        /** @brief 호감 @p affinity 일 때의 성공 확률(0..1)입니다. */
        float32 computeChance( int32 affinity ) const;
        /** @brief 레벨 @p level · 충성도 @p loyalty 만으로 저절로 진화하는 첫 분기입니다(아이템 · 재료가 드는 분기는 아니다). 없으면 nullptr 입니다. */
        const EvolutionDef* findEvolution( int32 level, int32 loyalty ) const;
        /** @brief 난수를 쓰기 전의 조건 판정입니다. 모두 맞으면 비어 있습니다 — 거절은 난수와 먹이를 쓰지 않는다. */
        [[nodiscard]] optional<TamingResult> findRejection( float32 healthRatio, float32 distance, bool bHasTool, bool bHasFood ) const;
    };

    /** @brief 편성에 영입할 수 있는 캐릭터의 규칙입니다(`<Recruit>`). `PartyComponent` 는 자기 카탈로그에서 이 칸을 적은 캐릭터를 모두 영입 대상으로 봅니다. */
    REFLECT()
    struct SW_GAME_API CharacterRecruitDef
    {
        REFLECT_BODY();

        PROPERTY()
        PartyMemberType _type{ PartyMemberType::Companion };
        PROPERTY( Tooltip = "Condition to recruit (flag names, reputation(x), questDone(x)); empty is always", Meta = "NotLocalizable" )
        string _recruitWhen{};
        PROPERTY( Tooltip = "While true the member leaves the party; empty is never", Meta = "NotLocalizable" )
        string _leaveWhen{};
        PROPERTY( Tooltip = "Quest to complete before this member can be recruited; failing it follows the quest retry policy" )
        CatalogKey<QuestDef> _recruitQuest{};
        PROPERTY( Tooltip = "AI controller that possesses the body" )
        AssetRef<PrefabAsset> _aiPrefab{};
        PROPERTY( Tooltip = "Effect the member keeps on its owner (give it a short duration: it is applied again while the member is out)" )
        CatalogKey<AbilityEffectDef> _buffEffect{};
        PROPERTY( Tooltip = "Condition for the co-op skill (reputationTier(x) >= n); empty is always", Meta = "NotLocalizable" )
        string _coopWhen{};
        PROPERTY( Tooltip = "Co-op skill effect kept on the owner while the member is out and the co-op condition holds (short duration, grants abilities)" )
        CatalogKey<AbilityEffectDef> _coopEffect{};
    };

    /** @brief 개체의 몸 배율을 고르는 범위입니다(`<Scale min max/>`). 둘이 같으면 고정 크기입니다. */
    REFLECT()
    struct SW_GAME_API CharacterScaleRange
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1, Max = 10.0 )
        float32 _min{ 1.0f };
        PROPERTY( Required, Min = 0.1, Max = 10.0 )
        float32 _max{ 1.0f };
    };

    /** @brief 장비 칸 하나에 입힐 것입니다(`<Equipment slot item/>` · `<Equipment slot loot/>`). `item` 과 `loot` 중 정확히 하나를 적습니다. */
    REFLECT()
    struct SW_GAME_API CharacterEquipmentDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _slot{};
        PROPERTY( Tooltip = "Item every individual wears in this slot" )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Tooltip = "Loot table of the catalog's loot file that picks this individual's item; rolling nothing leaves the slot empty" )
        CatalogKey<LootTableDef> _loot{};
    };

    /** @brief 캐릭터 하나의 정의입니다(`<Character>`). */
    REFLECT()
    struct SW_GAME_API CharacterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Tooltip = "Prefab spawned as this character's body" )
        AssetRef<PrefabAsset> _body{};
        PROPERTY( Tooltip = "Appearance preset the body wears; empty = what the prefab says" )
        CatalogKey<CharacterAppearanceDef> _appearance{};
        PROPERTY( Tooltip = "Ability set granted on begin play; empty = what the prefab says" )
        CatalogKey<AbilitySetDef> _abilitySet{};
        PROPERTY( Name = "tags", Tooltip = "Tags added to the spawned object (faction, role, group)" )
        TagContainer _tags{};
        PROPERTY( Name = "Scale" )
        CharacterScaleRange _scale{};
        PROPERTY( XMLForm = Repeated, Name = "Equipment" )
        vector<CharacterEquipmentDef> _listEquipment{};
        PROPERTY( Name = "Tame" )
        optional<CharacterTameDef> _tame{}; ///< 비면 길들일 수 없다
        PROPERTY( Name = "Recruit" )
        optional<CharacterRecruitDef> _recruit{}; ///< 비면 영입할 수 없다
    };

    /** @brief `<CharacterCatalog>` 루트의 칸입니다. */
    REFLECT()
    struct SW_GAME_API CharacterCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Loot catalog holding the tables the equipment rows roll" )
        AssetRef<LootCatalog> _loot{};
    };

    /**
     * @class CharacterCatalog
     * @brief `<CharacterCatalog>` 의 캐릭터 목록입니다.
     * @details 몸 프리팹이 정의를 받을 수 있는지(필요한 컴포넌트, 배율을 곱한 내비 반지름)를 읽을 때 본다 — 스폰하고서야 벽에 끼거나 장비가 조용히 빠지지 않게.
     */
    class SW_GAME_API CharacterCatalog : public GameCatalog<CharacterDef, XMLCatalog<CharacterCatalog>>
    {
        friend class XMLCatalog<CharacterCatalog>;

    public:
        /** @brief 이 데이터 종류입니다(등록은 `CharacterCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "characters", AssetTypeDesc::PathRule{ {}, {}, ".characters.xml" }, {} );
        // 원소 이름이다(`loadRoot` 가 읽고 편집 모델이 찾아 더한다).
        static constexpr const utf8* kCharacterElement = "Character";

        /** @brief `loot` 를 적은 장비가 굴리는 전리품 카탈로그입니다. 루트가 적지 않았으면 nullptr 입니다. */
        const LootCatalog* findLoot() const { return _pLoot.get(); }
        /** @brief 캐릭터마다 몸과 역할의 조종자 프리팹 경로를 더합니다 — 미리 읽기가 카탈로그와 함께 읽는다(`AssetLoadOperation::collectReferencedAssetPaths`). */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const;

    private:
        static constexpr const utf8* kXMLRootName = "CharacterCatalog"; ///< 루트 원소(`XMLCatalog`)

        [[nodiscard]] bool loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool loadCharacter( const XMLNode& node, ValidationContext& context );
        /** @brief 장비 줄마다 `item` · `loot` 중 하나만 적었는지, 칸이 겹치지 않는지, 굴릴 표가 있는지 봅니다. */
        [[nodiscard]] bool validateEquipment( const CharacterDef& def, ValidationContext& context ) const;
        /** @brief 진화 분기가 길든 생물에게 있는 조건만 쓰는지 봅니다. 대상 캐릭터가 있는지는 카탈로그 공용 참조 검사(`XMLCatalog.UnknownReference`)가 본다. */
        [[nodiscard]] static bool validateTame( const CharacterDef& def, ValidationContext& context );
        /** @brief 몸 프리팹을 씬 밖에 지어, 정의가 쓰는 컴포넌트가 있는지와 가장 큰 개체가 구운 내비메시를 다닐 수 있는지 봅니다. */
        [[nodiscard]] static bool validateBody( const CharacterDef& def, ValidationContext& context );

    private:
        SharedAssetRef<LootCatalog> _pLoot{};
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, CharacterCatalog );
} // namespace sw
