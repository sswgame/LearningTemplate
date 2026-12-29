/**
 * @file BattleRoyaleCatalog.h
 * @brief 배틀로얄의 데이터입니다. 자기장 단계, 비행기, 낙하, 체력과 부활, 방어구 등급, 가방 등급, 지점별 전리품 테이블, 보급 상자를 담습니다.
 * @details 정의 구조체는 리플렉션 스키마다 — 기본값은 초기값, 범위는 `PROPERTY( Min · Max )`, 필수는 `Required` 이고 `XMLFields::readProperties` 가 읽는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Movement/SkydiveBody.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct LootTableDef;

    /** @brief 자기장 한 단계입니다. 단계가 시작되면 다음 원이 드러나고, 기다린 뒤 줄어듭니다. 시간 단위는 초입니다. */
    REFLECT()
    struct BattleRoyaleZonePhaseDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "wait", Min = 0.0, Units = s )
        Duration _waitTime{ Duration::fromSeconds( 60 ) }; ///< 다음 원이 드러난 뒤 줄기 시작할 때까지의 시간
        PROPERTY( Name = "shrink", Min = 0.0, Units = s )
        Duration _shrinkTime{ Duration::fromSeconds( 30 ) }; ///< 지금 원에서 다음 원으로 보간하는 시간
        PROPERTY( Name = "ratio", Min = 0.0, Max = 1.0 )
        float32 _radiusRatio{ 0.5f }; ///< 다음 원 반지름은 지금 원 반지름에 이 비율을 곱한 값이다
        PROPERTY( Name = "damage", Min = 0.0 )
        float32 _damagePerSecond{ 1.0f }; ///< 이 단계 동안 원 밖에서 받는 초당 피해(방어구를 무시한다)
    };

    /** @brief 자기장 설정입니다. */
    REFLECT()
    struct BattleRoyaleZoneDef
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Phase" )
        vector<BattleRoyaleZonePhaseDef> _listPhase{};
        PROPERTY( Min = 0.0 )
        float32 _startRadius{ 0.0f }; ///< 첫 원 반지름(0이면 맵을 덮는 반 대각선)
        PROPERTY( Min = 1 )
        int32 _centerAttempts{ 32 }; ///< 다음 원 중심을 고르는 시도 횟수(모두 실패하면 지금 중심을 쓴다)
    };

    /** @brief 비행기 설정입니다. 거리는 m, 속도는 m/s 입니다. */
    REFLECT()
    struct BattleRoyaleFlightDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1.0 )
        float32 _speed{ 100.0f };
        PROPERTY( Min = 1.0 )
        float32 _altitude{ 600.0f };
        PROPERTY( Name = "jumpStart", Min = 0.0, Max = 1.0 )
        float32 _jumpStartRatio{ 0.05f }; ///< 경로 길이의 이 비율부터 뛰어내릴 수 있다
        PROPERTY( Name = "jumpEnd", Min = "_jumpStartRatio", Max = 1.0 )
        float32 _jumpEndRatio{ 0.95f }; ///< 이 비율에서 모두 강제로 내린다
        PROPERTY( Name = "offset", Min = 0.0, Max = 0.95 )
        float32 _offsetRatio{ 0.6f }; ///< 경로가 맵 중심에서 비켜나는 최대 비율(반 변 기준)
    };

    /** @brief 체력, 기절, 부활 설정입니다. */
    REFLECT()
    struct BattleRoyalePlayerDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "health", Min = 1.0 )
        float32 _maxHealth{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _downedHealth{ 100.0f };
        PROPERTY( Name = "bleedout", Min = 0.0 )
        float32 _bleedoutRate{ 10.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _reviveTime{ Duration::fromSeconds( 10 ) };
        PROPERTY( Min = 0.01, Max = 1.0 )
        float32 _reviveHealthRatio{ 0.1f };
        PROPERTY( Name = "carryWeight", Min = 0.0 )
        float32 _baseCarryWeight{ 20.0f }; ///< 가방 없이 들 수 있는 무게
        PROPERTY( Name = "slots", Min = 1 )
        int32 _slotCount{ 40 }; ///< 인벤토리 슬롯 수
        PROPERTY( Name = "revivers", Min = 1 )
        int32 _maxRevivers{ 2 }; ///< 한 사람을 함께 살릴 수 있는 인원 수
    };

    /** @brief 방어구를 입는 자리입니다. 열거라서 슬롯 오타는 읽기 오류가 되고 말없이 조끼로 입히지 않습니다. */
    ENUM()
    enum class BattleRoyaleArmorType : uint8
    {
        Helmet = 0, ///< 머리
        Vest,       ///< 몸
    };

    /** @brief 방어구(헬멧, 조끼)의 아이템 조각입니다(`<Item id="helmet_knight"><BattleRoyaleArmor slot="Helmet" tier="1" reduction="0.3" durability="60"/></Item>`, 공통 `ItemCatalog`). */
    REFLECT()
    struct BattleRoyaleArmorFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "BattleRoyaleArmor";

        PROPERTY( Name = "slot", Required )
        BattleRoyaleArmorType _type{ BattleRoyaleArmorType::Helmet };
        PROPERTY( Min = 0.0, Max = 0.95 )
        float32 _reduction{ 0.3f };
        PROPERTY( Min = 1.0 )
        float32 _durability{ 100.0f };
        PROPERTY( Min = 1, Max = 9 )
        int32 _tier{ 1 };
    };

    /** @brief 가방의 아이템 조각입니다(`<Item id="cape_rogue"><BattleRoyaleBackpack tier="1" capacity="50"/></Item>`, 공통 `ItemCatalog`). */
    REFLECT()
    struct BattleRoyaleBackpackFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "BattleRoyaleBackpack";

        PROPERTY( Min = 0.0 )
        float32 _capacity{ 100.0f }; ///< 기본 무게 한도에 더하는 양
        PROPERTY( Min = 1, Max = 9 )
        int32 _tier{ 1 };
    };

    /** @brief 지점 종류(건물, 창고, 군 기지)마다의 전리품 규칙입니다. */
    REFLECT()
    struct BattleRoyaleLootSpawnPointDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "table", Required )
        CatalogKey<LootTableDef> _tableID{}; ///< `LootCatalog` 의 테이블
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _chance{ 1.0f };
        PROPERTY( Name = "rolls", Min = 0 )
        int32 _minRolls{ 1 };
        PROPERTY( Name = "rollsMax", Min = "_minRolls" )
        int32 _maxRolls{ 1 }; ///< `rolls` 보다 크게 굴리려면 함께 적는다(빠지면 1 이라 `rolls` 가 1 보다 크면 범위 오류다)
    };

    /** @brief 보급 상자 설정입니다. */
    REFLECT()
    struct BattleRoyaleSupplyDropDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "times", Min = 0 )
        vector<float32> _listTime{}; ///< 판이 시작된 뒤 상자가 떨어지는 시각(초, 오름차순, 속성 `times`)
        PROPERTY( Name = "table", Required )
        CatalogKey<LootTableDef> _tableID{};
    };

    /** @brief 루트 `<BattleRoyaleCatalog>` 의 속성입니다. */
    REFLECT()
    struct BattleRoyaleCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1.0 )
        float32 _mapSize{ 1000.0f };
    };

    /** @brief 자세(엎드리기 · 기울여 보기)와 1인칭 조종 설정입니다. */
    REFLECT()
    struct BattleRoyaleStanceDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = "m/s" )
        float32 _proneSpeed{ 1.5f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _proneHitScale{ 0.5f }; ///< 엎드린 사람이 맞을 확률 배율의 상한(조준이 정확해도 이만큼만 맞는다)
        PROPERTY( Min = 0.0, Units = m )
        float32 _proneSightRange{ 20.0f }; ///< 이 거리 밖의 엎드린 사람은 보이지 않는다
        PROPERTY( Min = 0.0, Units = m )
        float32 _leanOffset{ 0.8f }; ///< 다 기울였을 때 눈이 옆으로 나가는 거리
        PROPERTY( Min = 0.0 )
        float32 _turnRate{ 2.5f }; ///< 1인칭에서 좌우 축이 도는 속도(라디안/초)
    };

    /** @brief 발소리 · 총성 감지 설정입니다. */
    REFLECT()
    struct BattleRoyaleSenseDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = m )
        float32 _footstepRadius{ 12.0f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _proneNoiseScale{ 0.3f }; ///< 엎드려 기는 발소리 반지름의 배율
        PROPERTY( Min = 0.0, Units = m )
        float32 _farShot{ 20.0f }; ///< 이보다 먼 총성은 먼 소리 이벤트로 낸다
    };

    /** @brief 위험 지대 종류입니다. `Bombing` 은 카탈로그 `<Bombing>` 의 것이고 투척물 정의는 쓰지 않습니다. */
    ENUM()
    enum class BattleRoyaleHazardType : uint8
    {
        Frag = 0, ///< 파편(신관 뒤 한 번 터진다)
        Smoke,    ///< 연막(시야를 가린다)
        Flash,    ///< 섬광(눈이 멀어 쏘지 못한다)
        Fire,     ///< 화염(남아 있는 동안 초당 피해)
        Bombing,  ///< 폭격 구역
    };

    /** @brief 투척물 하나입니다. id 는 인벤토리 아이템 id 입니다(`<Throwable id="br_frag" type="Frag" .../>`). */
    REFLECT()
    struct BattleRoyaleThrowableDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        BattleRoyaleHazardType _type{ BattleRoyaleHazardType::Frag };
        PROPERTY( Min = 0.0, Units = s )
        Duration _fuse{ Duration::fromSeconds( 2 ) }; ///< 던진 뒤 터지기까지(날아가는 시간 포함)
        PROPERTY( Min = 0.1, Units = m )
        float32 _radius{ 4.0f };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 0.0f }; ///< 파편은 한 번의 피해, 화염은 초당 피해
        PROPERTY( Min = 0.0, Units = s )
        Duration _duration{}; ///< 연막 · 화염이 남는 시간, 섬광의 가장 긴 실명 시간
        PROPERTY( Min = 1.0, Units = m )
        float32 _range{ 15.0f }; ///< 던지는 거리
    };

    /** @brief 폭격 구역(PUBG 레드 존)입니다. */
    REFLECT()
    struct BattleRoyaleBombingDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "times", Min = 0 )
        vector<float32> _listTime{}; ///< 전투 시작 뒤 구역이 잡히는 시각(초, 오름차순)
        PROPERTY( Min = 0.0, Units = s )
        Duration _warning{ Duration::fromSeconds( 4 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _duration{ Duration::fromSeconds( 6 ) };
        PROPERTY( Min = 0.05, Units = s )
        Duration _interval{ Duration::fromMilliseconds( 500 ) }; ///< 포탄 사이
        PROPERTY( Min = 0.1, Units = m )
        float32 _radius{ 12.0f };
        PROPERTY( Min = 0.1, Units = m )
        float32 _blastRadius{ 4.0f };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 40.0f };
    };

    /** @brief 차량 설정입니다. */
    REFLECT()
    struct BattleRoyaleVehicleDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1, Units = "m/s" )
        float32 _speed{ 10.0f };
        PROPERTY( Min = 0.0 )
        float32 _fuel{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _fuelPerMeter{ 1.0f };
        PROPERTY( Min = 1.0 )
        float32 _partHealth{ 100.0f }; ///< 엔진과 타이어 하나마다의 내구
        PROPERTY( Min = 0.0 )
        float32 _zoneDamage{ 20.0f }; ///< 안전 구역 밖에서 초당 엔진 · 타이어 피해
        PROPERTY( Min = 0.0 )
        float32 _zoneFuelLeak{ 5.0f }; ///< 안전 구역 밖에서 초당 새는 연료
        PROPERTY( Min = 0.1, Units = m )
        float32 _enterRange{ 3.0f };
        PROPERTY( Min = 1 )
        int32 _seats{ 4 };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _seatHitScale{ 0.5f }; ///< 차 안에서 쏠 때의 명중 배율(탑승 사격)
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _coverChance{ 0.5f }; ///< 탄 사람을 맞힌 탄이 차체에 박힐 확률
    };

    /** @brief 소모품 종류입니다. */
    ENUM()
    enum class BattleRoyaleConsumableType : uint8
    {
        Flare = 0, ///< 조명탄 — 그 자리에 보급 상자를 부른다(PUBG 플레어 건)
        Boost,     ///< 에너지 음료 — `_amount` 초 동안 빨라진다(PUBG 부스트)
        Fuel,      ///< 연료통 — 곁의 차에 `_amount` 를 넣는다
    };

    /** @brief 소모품 하나입니다. id 는 아이템 id 입니다. */
    REFLECT()
    struct BattleRoyaleConsumableDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        BattleRoyaleConsumableType _type{ BattleRoyaleConsumableType::Boost };
        PROPERTY( Min = 0.0 )
        float32 _amount{ 0.0f }; ///< 음료는 지속 초, 연료통은 연료량
        PROPERTY( Min = 1.0 )
        float32 _speedScale{ 1.25f }; ///< 음료가 도는 동안의 속도 배율
        PROPERTY( Min = 0.0 )
        float32 _healPerSecond{ 2.0f }; ///< 음료가 도는 동안 초당 차는 체력
    };

    /** @brief 시즌 단계 `_firstTier`..`_lastTier` 에 오를 때마다 받는 보상 한 줄(`<Reward firstTier lastTier value amount/>`)입니다. 값 이름의 뜻(지갑 · 평판 · 퀘스트)은 결과를 받는 쪽의 보상 표가 정한다(`MinigameResultValue`). */
    REFLECT()
    struct BattleRoyaleSeasonRewardDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        int32 _firstTier{ 1 };
        PROPERTY( Required, Min = "_firstTier" )
        int32 _lastTier{ 1 };
        PROPERTY( Required )
        hashed_string _value{};
        PROPERTY( Min = 1 )
        int32 _amount{ 1 };

        /** @brief 단계 @p tier 까지 오르며 이 줄이 준 수의 합입니다(오른 단계 가운데 이 줄의 범위에 든 수 × `_amount`). */
        int64 computeTotalAmount( int32 tier ) const
        {
            const int32 last = _lastTier < tier ? _lastTier : tier;
            return last >= _firstTier ? static_cast<int64>( last - _firstTier + 1 ) * _amount : 0;
        }
    };

    /** @brief 배틀 패스(시즌) 경험치와 단계 보상 설정입니다. */
    REFLECT()
    struct BattleRoyaleSeasonDef
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Reward" )
        vector<BattleRoyaleSeasonRewardDef> _listReward{};
        PROPERTY( Required )
        hashed_string _matchesStat{}; ///< 마친 판을 세는 통계 id(`StatCatalog`)
        PROPERTY( Required )
        hashed_string _winsStat{};
        PROPERTY( Required )
        hashed_string _killsStat{};
        PROPERTY( Required )
        hashed_string _xpStat{}; ///< 시즌 경험치 통계. 이 경험치에서 나온 보상의 받기 이름이기도 하다
        PROPERTY( Required )
        hashed_string _tierStat{}; ///< 가장 높이 오른 단계를 적는 통계
        PROPERTY( Min = 0 )
        int32 _xpPerMatch{ 100 };
        PROPERTY( Min = 0 )
        int32 _xpPerKill{ 50 };
        PROPERTY( Min = 0 )
        int32 _xpPerWin{ 300 };
        PROPERTY( Min = 1 )
        int32 _xpPerTier{ 200 };
        PROPERTY( Min = 1 )
        int32 _maxTier{ 50 };

        /** @brief 카탈로그가 `<Season>` 을 적었으면 true 입니다. 적지 않은 판은 시즌 통계를 남기지 않는다. */
        bool isDeclared() const { return _xpStat.empty() == false; }
        /** @brief 누적 경험치 @p xp 의 시즌 단계(0.._maxTier)입니다. */
        int32 computeTier( int64 xp ) const
        {
            const int64 tier = xp / static_cast<int64>( _xpPerTier );
            return static_cast<int32>( tier < _maxTier ? tier : _maxTier );
        }
        /** @brief 처치 @p kills 로 끝난 한 판의 경험치입니다. */
        int64 computeMatchXP( int32 kills, bool bWon ) const
        {
            return static_cast<int64>( _xpPerMatch ) + static_cast<int64>( _xpPerKill ) * kills + ( bWon ? _xpPerWin : 0 );
        }
    };

    /**
     * @class BattleRoyaleCatalog
     * @brief 다음 형식의 XML 을 읽는 카탈로그입니다. `<BattleRoyaleCatalog mapSize="1000"><Player health="100" .../><Flight .../><Fall .../><Zone startRadius="0"><Phase wait="60" shrink="30" ratio="0.5" damage="1"/></Zone>
     *        <LootSpot id="house" table="house" chance="0.8" rolls="1" rollsMax="3"/><SupplyDrop table="airdrop" times="90,180"/></BattleRoyaleCatalog>`
     * @details 루트의 맵 크기가 깨졌으면 읽기 실패다. 스키마를 어긴 원소는 넣지 않고 오류로 남긴다. 설정 원소(Player · Flight · Fall · Zone · SupplyDrop)는 오류가 없을 때만 바꾼다.
     *          방어구 · 가방은 공통 `ItemCatalog` 의 조각(`BattleRoyaleArmorFragment` · `BattleRoyaleBackpackFragment`)이다.
     */
    class SW_KIT_API BattleRoyaleCatalog : public XMLCatalog<BattleRoyaleCatalog>
    {
        friend class XMLCatalog<BattleRoyaleCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.battleroyale.xml` 을 게임 범위에 건다(`ScopedGameFeature::registerCatalog`). */
        SW_PACK_CATALOG_TYPE( battleroyale );

        BattleRoyaleCatalog();

        const BattleRoyaleLootSpawnPointDef* findLootSpot( const hashed_string& id ) const { return _lootSpotCatalog.find( id ); }
        const BattleRoyaleZoneDef&           getZoneSettings() const { return _zone; }
        const BattleRoyaleFlightDef&         getFlightSettings() const { return _flight; }
        const SkydiveDef&                    getFallSettings() const { return _fall; }
        const BattleRoyalePlayerDef&         getPlayerSettings() const { return _player; }
        const BattleRoyaleSupplyDropDef&     getSupplyDropSettings() const { return _supplyDrop; }
        float32                              getMapSize() const { return _mapSize; }
        const BattleRoyaleStanceDef&         getStanceSettings() const { return _stance; }
        const BattleRoyaleSenseDef&          getSenseSettings() const { return _sense; }
        const BattleRoyaleBombingDef&        getBombingSettings() const { return _bombing; }
        const BattleRoyaleVehicleDef&        getVehicleSettings() const { return _vehicle; }
        const BattleRoyaleSeasonDef&         getSeasonSettings() const { return _season; }
        const BattleRoyaleThrowableDef*      findThrowable( const hashed_string& id ) const { return _throwableCatalog.find( id ); }
        const BattleRoyaleConsumableDef*     findConsumable( const hashed_string& id ) const { return _consumableCatalog.find( id ); }
        /** @brief 투척물 · 소모품의 적은 차례입니다(가진 것 가운데 앞의 것부터 쓴다). */
        const vector<BattleRoyaleThrowableDef>&  getThrowables() const { return _throwableCatalog.getAll(); }
        const vector<BattleRoyaleConsumableDef>& getConsumables() const { return _consumableCatalog.getAll(); }

    private:
        static constexpr const utf8* kXMLRootName = "BattleRoyaleCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadZone( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSupplyDrop( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadBombing( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSeason( const XMLNode& node, ValidationContext& context );

    private:
        XMLCatalogFieldList<BattleRoyaleCatalog>   _elementRows{};
        GameCatalog<BattleRoyaleThrowableDef>      _throwableCatalog{ _elementRows.add<&BattleRoyaleCatalog::_throwableCatalog>( "Throwable" ) };
        GameCatalog<BattleRoyaleConsumableDef>     _consumableCatalog{ _elementRows.add<&BattleRoyaleCatalog::_consumableCatalog>( "Consumable" ) };
        BattleRoyaleStanceDef                      _stance{ _elementRows.add<&BattleRoyaleCatalog::_stance>( "Stance" ) };
        BattleRoyaleSenseDef                       _sense{ _elementRows.add<&BattleRoyaleCatalog::_sense>( "Sense" ) };
        BattleRoyaleBombingDef                     _bombing;
        BattleRoyaleVehicleDef                     _vehicle{ _elementRows.add<&BattleRoyaleCatalog::_vehicle>( "Vehicle" ) };
        BattleRoyaleSeasonDef                      _season;
        GameCatalog<BattleRoyaleLootSpawnPointDef> _lootSpotCatalog{ _elementRows.add<&BattleRoyaleCatalog::_lootSpotCatalog>( "LootSpot" ) };
        BattleRoyaleZoneDef                        _zone;
        BattleRoyaleFlightDef                      _flight{ _elementRows.add<&BattleRoyaleCatalog::_flight>( "Flight" ) };
        SkydiveDef                                 _fall{ _elementRows.add<&BattleRoyaleCatalog::_fall>( "Fall" ) };
        BattleRoyalePlayerDef                      _player{ _elementRows.add<&BattleRoyaleCatalog::_player>( "Player" ) };
        BattleRoyaleSupplyDropDef                  _supplyDrop;
        float32                                    _mapSize;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<BattleRoyaleCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, BattleRoyaleCatalog );
} // namespace sw
