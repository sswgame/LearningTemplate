/**
 * @file PopulationCatalog.h
 * @brief 플레이어 둘레에 유지하는 보행자 · 통행 차의 밀도 표와 후보 프리팹입니다(`*.population.xml`).
 * @details 밀도는 시각 키 사이를 섞고 자정을 넘어 이어진다. 구역(`ZoneVolumeComponent` 를 가진 오브젝트의 이름)은 제 줄이 있으면 그것만, 없으면 구역 없는 공통 줄을 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Population/PopulationViewer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct DeterministicRandom32;

    /** @brief 인구의 종류입니다. 놓는 자리와 움직이는 법이 갈립니다(언리얼 Mass Crowd · Mass Traffic 의 나눔). */
    ENUM()
    enum class PopulationType : uint8
    {
        Crowd = 0, ///< 보행자. 내비메시 위를 걷는다(`NavMeshAgentComponent`)
        Traffic,   ///< 통행 차. 차로를 따라 달린다(`TrafficVehicleComponent`)
    };

    /** @brief 시각 하나 · 구역 하나의 목표 수입니다(`<Density hour="8" zone="Market" crowd="12" traffic="6"/>`). 플레이어 한 사람 둘레의 수다. */
    REFLECT()
    struct SW_GAME_API PopulationDensityKey
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Max = 23.99, Tooltip = "Hour of day of this key (midnight is 0)" )
        float32 _hour{ 0.0f };
        PROPERTY( Tooltip = "Name of the zone volume object this key belongs to; empty is used by every zone without keys of its own" )
        hashed_string _zone{};
        PROPERTY( Min = 0, Tooltip = "Pedestrians kept around each player" )
        int32 _crowd{ 0 };
        PROPERTY( Min = 0, Tooltip = "Traffic cars kept around each player" )
        int32 _traffic{ 0 };
    };

    /** @brief 세울 수 있는 프리팹 하나입니다(`<Member type="Crowd" prefab="guid:…" weight="2" zone="Market"/>`). */
    REFLECT()
    struct SW_GAME_API PopulationMember
    {
        REFLECT_BODY();

        PROPERTY( Required )
        PopulationType _type{ PopulationType::Crowd };
        PROPERTY( Min = 0.001, Tooltip = "Chance against the other members of the same type" )
        float32 _weight{ 1.0f };
        PROPERTY( Required, Tooltip = "Crowd members need a NavMesh Agent, traffic members a Traffic Vehicle" )
        AssetRef<PrefabAsset> _prefab{};
        PROPERTY( Tooltip = "Zone this member belongs to; empty is used by every zone without members of its own" )
        hashed_string _zone{};
    };

    /** @brief `<PopulationCatalog>` 루트의 칸입니다. 거리는 플레이어에게서 잰 수평 거리이고 `spawnInner < spawnOuter < recycleDistance <= maxDistance` 여야 합니다. */
    REFLECT()
    struct SW_GAME_API PopulationCatalogRootParams
    {
        REFLECT_BODY();

        static constexpr int32 kSpawnAttemptCount = 8; ///< 하나를 세우려고 한 주기에 던져 보는 자리 수. 못 찾으면 다음 주기에 다시 던진다

        PROPERTY( Min = 0.05, Units = s )
        Duration _interval{ Duration::fromSeconds( 0.5 ) }; ///< 수를 맞추는 주기. 한 번에 사람마다 종류마다 하나씩 세운다
        PROPERTY( Min = 0.0 )
        float32 _spawnInner{ 25.0f }; ///< 이보다 가까이에는 세우지 않는다(m)
        PROPERTY( Min = 0.1 )
        float32 _spawnOuter{ 60.0f }; ///< 이보다 멀리에는 세우지 않는다(m)
        PROPERTY( Min = 0.1 )
        float32 _recycleDistance{ 80.0f }; ///< 이보다 멀고 보이지 않으면 거둔다(m)
        PROPERTY( Min = 0.1 )
        float32 _maxDistance{ 160.0f }; ///< 이보다 멀면 보여도 거둔다(m) — 작은 점이라 눈에 띄지 않는 거리
        PROPERTY()
        Radians _viewHalfAngle{ Radians::fromDegrees( 60.0f ) }; ///< 플레이어 시선에서 이 안이면 보인다고 친다(화면보다 넓게)
        PROPERTY( Min = 0.0 )
        float32 _eyeHeight{ 1.6f }; ///< 시야선을 긋는 높이(m)
        PROPERTY( Min = 1.0 )
        float32 _wanderRadius{ 15.0f }; ///< 보행자가 다음 목적지를 고르는 반지름(m)
        PROPERTY( Min = 0.0 )
        float32 _trafficSpacing{ 12.0f }; ///< 다른 통행 차와 이만큼 떨어진 차로에만 세운다(m)
        PROPERTY( Tooltip = "Navigation agent type of the pedestrians (empty: the default type)" )
        hashed_string _agentType{};

        /** @brief 가장 가까운 플레이어까지 @p nearestDistance 이고 보임이 @p bSeen 인 것을 거둘 때면 true 입니다. 거리가 비었으면(플레이어가 없다) 거두지 않습니다. */
        bool shouldRecycle( const optional<float32> nearestDistance, bool bSeen ) const { return nearestDistance.has_value() && *nearestDistance > ( bSeen ? _maxDistance : _recycleDistance ); }
        /** @brief `PopulationViewer::isSeen` 에 넘기는 시야입니다. */
        PopulationSight makeSight() const { return PopulationSight{ _viewHalfAngle, _maxDistance, _eyeHeight }; }
    };

    /**
     * @class PopulationCatalog
     * @brief 인구 데이터 한 벌입니다. 형식은 다음과 같습니다.
     * @code
     *     <PopulationCatalog interval="0.5" spawnInner="25" spawnOuter="60" recycleDistance="80" maxDistance="160">
     *       <Density hour="12" crowd="10" traffic="6"/>
     *       <Density hour="2" crowd="1" traffic="2"/>
     *       <Member type="Crowd" prefab="guid:…" weight="2"/>
     *       <Member type="Traffic" prefab="guid:…"/>
     *     </PopulationCatalog>
     * @endcode
     */
    class SW_GAME_API PopulationCatalog : public XMLCatalog<PopulationCatalog>
    {
        friend class XMLCatalog<PopulationCatalog>;

    public:
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".population.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `PopulationCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "PopulationCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        const PopulationCatalogRootParams& getParams() const { return _params; }
        /** @brief 구역 @p zone 의 밀도 줄이 있으면 true 입니다. 겹친 구역 볼륨 가운데 인구가 아는 것을 고를 때 봅니다. */
        bool hasZone( const hashed_string& zone ) const;
        /** @brief 구역 @p zone · 시각 @p hour 에 한 사람 둘레에 둘 수입니다. 시각 키 사이는 섞어 반올림합니다. */
        int32 computeTargetCount( PopulationType type, const hashed_string& zone, float32 hour ) const;
        /** @brief 구역 @p zone 의 후보에서 가중치로 하나를 고릅니다. 후보가 없으면 nullptr 입니다. */
        const PopulationMember* pickMember( PopulationType type, const hashed_string& zone, DeterministicRandom32& random ) const;
        /** @brief 세울 프리팹의 경로를 더합니다 — 미리 읽기가 표와 함께 읽는다(`AssetLoadOperation::collectReferencedAssetPaths`). */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const;

    private:
        static constexpr const utf8* kXMLRootName = "PopulationCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadDensity( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadMember( const XMLNode& node, ValidationContext& context );
        /** @brief 거리 차례가 어긋났거나, 같은 구역 · 시각의 밀도가 둘이거나, 수가 0 보다 큰 구역에 세울 후보가 없으면 오류를 적고 false 입니다. */
        [[nodiscard]] bool validate( ValidationContext& context ) const;
        bool               hasMember( PopulationType type, const hashed_string& zone ) const;

    private:
        PopulationCatalogRootParams  _params{};
        vector<PopulationDensityKey> _listDensity{};
        vector<PopulationMember>     _listMember{};
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, PopulationCatalog );
} // namespace sw
