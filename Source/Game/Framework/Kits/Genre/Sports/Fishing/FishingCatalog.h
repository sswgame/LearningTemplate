/**
 * @file FishingCatalog.h
 * @brief 낚시 대회의 데이터를 담습니다. 대회 규칙, 낚싯대, 깊이 띠, 상대(`*.fishing.xml`)와 물고기 아이템에 붙는 싸움 조각(`<FishFight>`)을 정의합니다.
 * @details 무엇이 언제 낚이는지는 런타임의 `<Fish>` 조각(`FishFragment`)이 정한다. 여기 조각은 걸린 뒤의 크기 · 힘 · 지구력만 적는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief `<Item id="glasscarp"><Fish weight="6"/><FishFight minGram="300" maxGram="1200" strength="0.3" stamina="5"/></Item>` 조각입니다. */
    REFLECT()
    struct SW_KIT_API FishFightFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "FishFight";

        PROPERTY( Required, Min = 1 )
        int32 _minGram{ 1 }; ///< 무게(g)
        PROPERTY( Required, Min = 1 )
        int32 _maxGram{ 1 };
        PROPERTY( Required, Min = 0.0 )
        float32 _strength{ 0.0f }; ///< 감는 동안 초마다 오르는 장력(줄이 끊어지는 장력이 1)
        PROPERTY( Required, Min = 0.01, Units = s )
        Duration _stamina{ Duration::fromSeconds( 1 ) }; ///< 감기는 동안 이만큼 버티면 지친다

        /** @brief 읽고, 무게 범위가 뒤집혔으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool load( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 대회 규칙입니다. */
    REFLECT()
    struct FishingRules
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1.0, Units = s )
        Duration _timeLimit{ Duration::fromSeconds( 1 ) };
        PROPERTY( Required )
        hashed_string _season{}; ///< 대회 날의 계절 · 시각 · 비. 낚이는 물고기를 정한다(`FishFragment::canCatch`)
        PROPERTY( Required, Min = 0, Max = 23 )
        int32 _hour{ 0 };
        PROPERTY( Required, Name = "rain" )
        bool _bRain{ false };
        PROPERTY( Required, Min = 0.1, Units = s )
        Duration _chargeTime{ Duration::fromSeconds( 1 ) }; ///< 세기가 0 에서 가득 차는 시간. 넘기면 같은 빠르기로 도로 빠진다
        PROPERTY( Required, Min = 0.05, Units = s )
        Duration _biteWindow{ Duration::fromSeconds( 1 ) }; ///< 입질 동안 이 안에 눌러야 걸린다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _recastDelay{ Duration::fromSeconds( 1 ) }; ///< 줄을 거둔 뒤 다시 던질 수 있을 때까지
    };

    /** @brief 낚싯대입니다. 장력은 줄이 끊어지는 값이 1 입니다. */
    REFLECT()
    struct FishingRodDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1.0, Units = m )
        float32 _castDistance{ 1.0f }; ///< 가득 찬 세기로 던지는 거리
        PROPERTY( Required, Min = 0.1, Units = "m/s" )
        float32 _reelSpeed{ 1.0f };
        PROPERTY( Required, Min = 0.0, Units = "m/s" )
        float32 _runSpeed{ 0.0f }; ///< 놓은 동안 지치지 않은 물고기가 힘 1 마다 달아나는 빠르기
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _tiredPull{ 0.0f }; ///< 지친 물고기에게 남는 힘의 비율
        PROPERTY( Required, Min = 0.0, Max = 0.99 )
        float32 _hookTension{ 0.0f }; ///< 막 걸렸을 때의 장력
        PROPERTY( Required, Min = 0.01 )
        float32 _easeRate{ 1.0f }; ///< 놓은 동안 초마다 내리는 장력
        PROPERTY( Required, Min = 0.0, Max = 0.99 )
        float32 _slackTension{ 0.0f }; ///< 이보다 낮거나 같으면 줄이 느슨하다
        PROPERTY( Required, Min = 0.05, Units = s )
        Duration _slackTime{ Duration::fromSeconds( 1 ) }; ///< 느슨한 채 이만큼 이어지면 물고기가 바늘을 턴다
    };

    /** @brief 던진 거리가 정하는 깊이 띠입니다. 적은 차례로 멀어지고, 마지막 띠는 끝이 없습니다. */
    REFLECT()
    struct FishingZoneDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _fromDistance{ 0.0f }; ///< 이 거리부터 이 띠다. 첫 띠는 0 이다
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _depth{ 0.0f }; ///< 던진 거리에 더해 감아야 하는 길이
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _minBiteDelay{}; ///< 입질까지의 기다림
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _maxBiteDelay{};
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _minSize{ 0.0f }; ///< 물고기의 무게 범위 가운데 이 띠에서 무는 구간(0 가장 가벼움 .. 1 가장 무거움)
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _maxSize{ 1.0f };
    };

    /** @brief 컴퓨터 상대입니다. 자동 플레이면 첫 줄이 사람 자리도 맡습니다. */
    REFLECT()
    struct FishingRivalDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _castPower{ 0.0f }; ///< 노리는 세기와 그 오차(±)
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _castError{ 0.0f };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _reactionTime{}; ///< 입질 뒤 누르기까지와 그 오차(±). 규칙의 `_biteWindow` 를 넘은 판은 놓친다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _reactionError{};
        PROPERTY( Required, Min = 0.0, Max = 2.0 )
        float32 _easeTension{ 0.0f }; ///< 장력이 이만큼이면 놓는다. 1 을 넘기면 줄을 끊는다
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _reelTension{ 0.0f }; ///< 놓은 뒤 장력이 이만큼 내리면 다시 감는다
    };

    /**
     * @class FishingCatalog
     * @brief `<Fishing><Rules timeLimit="180" .../><Rod castDistance="24" .../><Zone id="shallows" fromDistance="0" .../><Rival id="mira" castPower="0.6" .../></Fishing>` 를 읽습니다.
     */
    class SW_KIT_API FishingCatalog : public XMLCatalog<FishingCatalog>
    {
        friend class XMLCatalog<FishingCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.fishing.xml` 을 게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        SW_PACK_CATALOG_TYPE( fishing );

        FishingCatalog();

        const FishingRules&            getRules() const { return _rules; }
        const FishingRodDef&           getRod() const { return _rod; }
        const vector<FishingZoneDef>&  getZones() const { return _zoneCatalog.getAll(); }
        const vector<FishingRivalDef>& getRivals() const { return _rivalCatalog.getAll(); }
        /** @brief @p distance 만큼 던진 자리의 깊이 띠 번호입니다. */
        int32 findZoneIndex( float32 distance ) const;

    private:
        static constexpr const utf8* kXMLRootName = "Fishing"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        XMLCatalogFieldList<FishingCatalog> _elementRows{};
        FishingRules                        _rules{ _elementRows.addRequired<&FishingCatalog::_rules>( "Rules" ) };
        FishingRodDef                       _rod{ _elementRows.addRequired<&FishingCatalog::_rod>( "Rod" ) };
        GameCatalog<FishingZoneDef>         _zoneCatalog{ _elementRows.add<&FishingCatalog::_zoneCatalog>( "Zone" ) };
        GameCatalog<FishingRivalDef>        _rivalCatalog{ _elementRows.add<&FishingCatalog::_rivalCatalog>( "Rival" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<FishingCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, FishingCatalog );
} // namespace sw
