/**
 * @file TamingCatalog.h
 * @brief 테이밍 규칙 데이터(`*.taming.xml`)입니다. 종마다 조건(체력 비율 · 먹이 · 도구), 성공 확률, 호감 · 충성도 수치, 길든 뒤의 프리팹을 정합니다.
 * @details XML 형식:
 * @code
 *     <Taming>
 *       <Species id="wolf" creaturePrefab="guid:…" controllerPrefab="guid:…" food="taming_meat" tool="taming_rope"
 *                maxHealthRatio="0.5" baseChance="0.2" chancePerAffinity="0.01" affinityPerAttempt="20"
 *                startLoyalty="50" loyaltyPerFeed="10" fightLoyalty="30" experiencePerFeed="100">
 *         <Evolve to="direwolf" level="2" friendship="60"/>
 *         <Evolve to="dire_wolf" friendship="60" material="taming_meat" materialCount="2" revertible="true"/>
 *       </Species>
 *     </Taming>
 * @endcode
 *          `<Evolve>` 는 공용 진화 분기(`EvolutionDef`)이고 `to` 는 같은 파일의 종이어야 한다. `level` 은 같은 오브젝트의 `CharacterGrowthComponent`, `friendship` 은 충성도다.
 *          펫은 아이템 · 레벨 · 충성도 · 재료 조건만 쓴다. 아이템 · 재료가 드는 분기는 저절로 진화하지 않고 보관함(`TamingRosterComponent::evolve`)에서 주인의 가방으로 치른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/EvolutionDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;

    /** @brief 테이밍 · 먹이 주기 시도의 결과입니다. */
    ENUM()
    enum class TamingResult : uint8
    {
        None = 0,      ///< 아직 시도한 적이 없다
        Tamed,         ///< 길들였다
        Fed,           ///< 길든 상대에게 먹이를 주어 충성도가 올랐다
        RollFailed,    ///< 조건은 맞았지만 확률에 졌다(먹이는 썼고 호감이 오른다)
        NotTameable,   ///< 종 정의 · 체력 · 시도하는 쪽의 가방이 없어 길들일 수 없다
        AlreadyTamed,  ///< 이미 길들였다
        NotTamed,      ///< 길들이지 않은 상대에게 길든 쪽 명령을 했다
        Dead,          ///< 쓰러졌다
        TooHealthy,    ///< 아직 충분히 약해지지 않았다
        NoTool,        ///< 도구가 없다
        NoFood,        ///< 먹이가 없다
        TooFar,        ///< 종의 `reach` 밖이다
        NotAuthorized, ///< 상태를 정하는 월드가 아니다(접속한 클라이언트는 의도만 보낸다)
    };

    /** @brief 종 하나의 테이밍 규칙입니다. */
    REFLECT()
    struct SW_GAME_API TamingSpeciesDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Tooltip = "Prefab spawned when a stored creature of this species is summoned" )
        AssetRef<PrefabAsset> _creaturePrefab;
        PROPERTY( Required, Tooltip = "Controller prefab that takes over the pawn once tamed" )
        AssetRef<PrefabAsset> _controllerPrefab;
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

    /**
     * @class TamingCatalog
     * @brief `<Taming>` 의 종 규칙 목록입니다. `load` 는 경로마다 한 번 읽어 공유합니다.
     */
    class SW_GAME_API TamingCatalog : public XMLCatalog<TamingCatalog>
    {
        friend class XMLCatalog<TamingCatalog>;

    public:
        /** @brief 이 데이터 종류입니다(등록은 `TamingCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "taming", AssetTypeDesc::PathRule{ {}, {}, ".taming.xml" }, {} );

        const TamingSpeciesDef* findSpecies( const hashed_string& id ) const { return _speciesCatalog.find( id ); }
        /** @brief 종마다 불러낼 몸 · 조종자의 프리팹 경로를 더합니다 — 미리 읽기가 표와 함께 읽는다(`AssetLoadOperation::collectReferencedAssetPaths`). */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const;

    private:
        static constexpr const utf8* kXMLRootName = "Taming"; ///< 루트 원소(`XMLCatalog`)

        [[nodiscard]] bool loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool loadSpecies( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<TamingSpeciesDef> _speciesCatalog{};
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, TamingCatalog );
} // namespace sw
