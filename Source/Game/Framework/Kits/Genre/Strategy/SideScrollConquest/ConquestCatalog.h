/**
 * @file ConquestCatalog.h
 * @brief 횡스크롤 정복의 데이터를 담습니다. 건물(비용, 생산, 일꾼 슬롯, 주거, 훈련 병종), 병종(체력, 공격, 사거리, 속도, 인구, 공성 역할),
 *        거점(x 위치, 종류, 주인, 성문, 성벽, 수입, 일꾼, 주둔군), 규칙 수치를 정의합니다.
 * @details 자원 이름(나무, 철, 금 등)은 코드가 정하지 않는다. 비용과 수입은 `StatBlock`(`<Cost wood="20" gold="5"/>`)으로 읽는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    // 진영은 판의 int32 팀 번호다(`TeamAttitude.h`, 언리얼 Lyra 의 int32 TeamId 자리). 중립 거점은 `kNoTeam` 이다. 플레이어는 왼쪽(작은 x)에서 오른쪽으로 쳐들어간다.
    static constexpr int32 kConquestPlayerTeam = 0;
    static constexpr int32 kConquestEnemyTeam  = 1;
    static constexpr int32 kConquestTeamCount  = 2;

    /** @brief 거점 종류입니다. */
    ENUM()
    enum class ConquestSiteKind : uint8
    {
        Village = 0, ///< 일꾼과 건물 슬롯을 준다
        Outpost,     ///< 작은 수입을 주는 전진 기지이다
        Fortress     ///< 성문, 성벽, 주둔군이 있다
    };

    /** @brief 병종의 공성 역할입니다. */
    ENUM()
    enum class ConquestSiegeRole : uint8
    {
        None = 0,
        Ram,   ///< 성문을 크게 때리고, 성문이 부서지면 성벽을 때린다
        Ladder ///< 성벽에 걸치면 성문을 부수지 않고 넘어간다. 싸우지 않는다
    };

    /** @brief 건물 하나입니다. */
    REFLECT()
    struct ConquestBuildingDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        StatBlock     _cost{};
        PROPERTY()
        hashed_string _produces{}; ///< 만드는 자원이다(비어 있으면 생산하지 않는다)
        PROPERTY( Name = "trains" )
        vector<hashed_string> _listTrainable{}; ///< 훈련할 수 있는 병종
        PROPERTY( Min = 0.1, Units = s )
        Duration _cycleTimeSeconds{ Duration::fromSeconds( 10 ) }; ///< 생산 한 주기의 길이
        PROPERTY( Name = "amount", Min = 0 )
        int32 _amountPerWorker{ 1 }; ///< 주기마다 일꾼 한 명이 만드는 양
        PROPERTY( Min = 0 )
        int32 _workerSlots{ 0 };
        PROPERTY( Min = 0 )
        int32 _housing{ 0 }; ///< 늘려 주는 인구 한도
    };
} // namespace sw

namespace sw
{
    /** @brief 병종 하나입니다. */
    REFLECT()
    struct ConquestUnitDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        StatBlock     _cost{};
        PROPERTY( Name = "hp", Min = 1.0 )
        float32 _health{ 30.0f };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 5.0f };
        PROPERTY( Min = 0.5 )
        float32 _range{ 1.0f }; ///< 1.5 이하이면 근접, 더 길면 원거리이다. 성문 앞 0.5 에서 멈추므로 그보다 짧으면 성문을 영원히 때리지 못한다
        PROPERTY( Min = 0.05, Units = s )
        Duration _attackIntervalSeconds{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.0 )
        float32 _speed{ 2.0f }; ///< 초당 이동하는 x 거리
        PROPERTY( Min = 0.0, Units = s )
        Duration _trainSeconds{ Duration::fromSeconds( 5 ) };
        PROPERTY( Min = 0.0 )
        float32 _structureScale{ 0.2f }; ///< 성문과 성벽에 주는 피해 배율이다(충차는 크다)
        PROPERTY( Name = "pop", Min = 0 )
        int32 _population{ 1 };
        PROPERTY( Name = "siege" )
        ConquestSiegeRole _siegeRole{ ConquestSiegeRole::None };
    };
} // namespace sw

namespace sw
{
    /** @brief 거점에 처음 배치하는 주둔군 한 줄입니다. */
    struct ConquestGarrisonDef
    {
        hashed_string _unitID{};
        int32         _count{ 1 };
    };
} // namespace sw

namespace sw
{
    /** @brief 거점 하나입니다. */
    REFLECT()
    struct ConquestSiteDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string               _id{};
        StatBlock                   _income{}; ///< 수입 주기마다 주인에게 준다(경제가 있는 쪽은 플레이어뿐이다)
        vector<ConquestGarrisonDef> _listGarrison{};
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY( Min = 0.5 )
        float32 _captureRadius{ 4.0f };
        PROPERTY( Name = "gate", Min = 0.0 )
        float32 _gateHealth{ 0.0f }; ///< 0 이면 성문이 없다
        PROPERTY( Name = "wall", Min = 0.0 )
        float32 _wallHealth{ 0.0f }; ///< 0 이면 성벽이 없다
        PROPERTY( Min = 0 )
        int32 _workers{ 0 }; ///< 점령하면 쓸 수 있는 일꾼 수
        PROPERTY( Min = 0 )
        int32 _housing{ 0 }; ///< 점령하면 늘어나는 인구 한도
        PROPERTY( Name = "slots", Min = 0 )
        int32 _buildSlots{ 0 };
        PROPERTY()
        ConquestSiteKind _kind{ ConquestSiteKind::Village };
        PROPERTY( Min = -1, Max = 1 )
        int32 _owner{ kNoTeam }; ///< 팀 번호(-1 중립, 0 플레이어, 1 적)
    };
} // namespace sw

namespace sw
{
    /** @brief 규칙 수치입니다. 시간 단위는 초, 거리 단위는 x 입니다. */
    REFLECT()
    struct ConquestRules
    {
        REFLECT_BODY();

        StatBlock _startResources{};
        PROPERTY()
        hashed_string _waveUnit{}; ///< 반격 웨이브를 이루는 병종
        PROPERTY( Min = 0.01, Max = 1.0 )
        float32 _fixedStep{ 0.1f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _incomeIntervalSeconds{ Duration::fromSeconds( 10 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _captureTimeSeconds{ Duration::fromSeconds( 3 ) }; ///< 지키는 편 없이 이만큼 머물면 점령한다
        PROPERTY( Min = 0.0 )
        float32 _moraleRadius{ 6.0f }; ///< 지휘관에게서 이 거리 안의 부대원이 사기 버프를 받는다
        PROPERTY( Min = 0.0 )
        float32 _moraleDamageBonus{ 0.25f }; ///< 사기 버프가 주는 피해 증가량
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _wallProtection{ 0.5f }; ///< 성벽이 서 있는 거점의 수비대가 덜 받는 피해 비율
        PROPERTY( Min = 1.0 )
        float32 _commanderHealth{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _commanderDamage{ 8.0f };
        PROPERTY( Min = 0.0 )
        float32 _commanderStructureRate{ 0.25f }; ///< 지휘관이 성문과 성벽에 주는 피해 배율
        PROPERTY( Min = 0.5 )
        float32 _commanderRange{ 1.5f }; ///< 병종 사거리와 같은 하한이다(성문 앞 0.5)
        PROPERTY( Min = 0.0 )
        float32 _commanderSpeed{ 4.0f };
        PROPERTY( Min = 0.05, Units = s )
        Duration _commanderAttackIntervalSeconds{ Duration::fromMilliseconds( 800 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _commanderRespawnSeconds{ Duration::fromSeconds( 10 ) };
        PROPERTY( Min = 0.1 )
        float32 _formationSpacing{ 1.0f }; ///< 부대원 사이의 간격
        PROPERTY( Min = 0.0 )
        float32 _followLeash{ 8.0f }; ///< 따라오기 상태에서 지휘관에게서 이 거리까지만 적을 쫓는다
        PROPERTY( Min = 0.0 )
        float32 _aggroRange{ 8.0f }; ///< 이 거리 안의 적을 알아챈다
        PROPERTY( Min = 0.0, Units = s )
        Duration _waveIntervalSeconds{ Duration::fromSeconds( 60 ) };
        PROPERTY( Min = 0.0 )
        float32 _waveCountPerMinute{ 1.0f }; ///< 지난 분마다 웨이브에 더하는 수
        PROPERTY( Min = 0 )
        int32 _waveBaseCount{ 2 };
        PROPERTY( Min = 0 )
        int32 _waveCountPerSite{ 1 }; ///< 플레이어 거점(첫 마을 제외)마다 더하는 수
        PROPERTY( Min = 0 )
        int32 _basePopulation{ 5 };
    };
} // namespace sw

namespace sw
{
    /**
     * @class ConquestCatalog
     * @brief `<ConquestCatalog><Rules waveUnit="raider" waveIntervalSeconds="60" .../><Start wood="50" gold="20"/>
     *        <Building id="lumberMill" produces="wood" workerSlots="3" cycleTimeSeconds="10" amount="2"><Cost gold="10"/></Building>
     *        <Unit id="spearman" hp="40" damage="6" range="1" speed="2" pop="1" trainSeconds="5"><Cost gold="10" iron="2"/></Unit>
     *        <Site id="home" x="0" kind="Village" owner="0" workers="4" slots="3" housing="5"><Income gold="2"/></Site>
     *        <Site id="keep" x="60" kind="Fortress" owner="1" gate="200" wall="300" garrison="spearman:3"/></ConquestCatalog>` 를 읽습니다.
     */
    class SW_KIT_API ConquestCatalog : public XMLCatalog<ConquestCatalog>
    {
        friend class XMLCatalog<ConquestCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `data/conquest.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "ConquestCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<ConquestCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".conquest.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `ConquestCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `data/conquest.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        ConquestCatalog();

        const ConquestBuildingDef*         findBuilding( const hashed_string& id ) const { return _buildingCatalog.find( id ); }
        const ConquestUnitDef*             findUnit( const hashed_string& id ) const { return _unitCatalog.find( id ); }
        const ConquestSiteDef*             findSite( const hashed_string& id ) const { return _siteCatalog.find( id ); }
        const vector<ConquestSiteDef>&     getSites() const { return _siteCatalog.getAll(); }
        const vector<ConquestBuildingDef>& getBuildings() const { return _buildingCatalog.getAll(); }
        const vector<ConquestUnitDef>&     getUnits() const { return _unitCatalog.getAll(); }
        const ConquestRules&               getRules() const { return _rules; }
        void                               setRules( const ConquestRules& rules ) { _rules = rules; }

    private:
        static constexpr const utf8* kXMLRootName = "ConquestCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadRules( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadStart( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadUnit( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadBuilding( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSite( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<ConquestBuildingDef> _buildingCatalog;
        GameCatalog<ConquestUnitDef>     _unitCatalog;
        GameCatalog<ConquestSiteDef>     _siteCatalog;
        ConquestRules                    _rules;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<ConquestCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, ConquestCatalog );
} // namespace sw
