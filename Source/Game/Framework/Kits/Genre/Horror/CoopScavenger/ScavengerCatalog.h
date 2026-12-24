/**
 * @file ScavengerCatalog.h
 * @brief 협동 수집 공포(리썰 컴퍼니 장르)의 데이터를 담습니다. 할당량 주기, 매입률, 하루 시각, 운반, 벌금, 시설 생성, 고철, 위성(달)을 정의합니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 할당량 주기의 규칙입니다. */
    REFLECT()
    struct ScavengerQuotaDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _increase{ 100.0f }; ///< 다음 할당량에 더하는 기본 양
        PROPERTY( Min = 0.01 )
        float32 _steepness{ 16.0f }; ///< 늘어나는 양은 기본 x (1 + 주기^2 / 이 값)이다. 주기가 갈수록 가파르게 오른다
        PROPERTY( Min = 0.0, Max = 2.0 )
        float32 _randomness{ 0.5f }; ///< 늘어나는 양에 곱하는 (1 + 이 값 x (r - 0.5))이다. r 은 [0, 1) 범위의 난수
        PROPERTY( Name = "overtime", Min = 0.0 )
        float32 _overtimeDivisor{ 5.0f }; ///< 넘긴 양 / 이 값이 마감 보너스이다(0 이면 보너스 없음)
        PROPERTY( Name = "start", Min = 1 )
        int32 _startQuota{ 130 };
        PROPERTY( Name = "days", Min = 0 )
        int32 _daysPerCycle{ 3 }; ///< 마감 전 남은 날이다(이 값이 0 인 날이 마감 날)
        PROPERTY( Name = "credits", Min = 0 )
        int32 _startCredits{ 60 };
    };
} // namespace sw

namespace sw
{
    /** @brief 남은 날에 대한 매입률 점 하나입니다. 점 사이는 선형으로 보간합니다. */
    REFLECT()
    struct ScavengerBuyRatePoint
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0 )
        int32 _daysLeft{ 0 };
        PROPERTY( Required, Min = 0.0 )
        float32 _rate{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 하루 시각입니다(0..24시). */
    REFLECT()
    struct ScavengerDayDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1.0, Units = s )
        Duration _dayLength{ Duration::fromSeconds( 720 ) }; ///< 실제 초로 측정한 하루 24시간의 길이
        PROPERTY( Name = "arrival", Min = 0.0, Max = 23.0 )
        float32 _arrivalHour{ 7.0f }; ///< 위성에 내리는 시각
        PROPERTY( Name = "dusk", Min = "_arrivalHour", Max = 24.0 )
        float32 _duskHour{ 18.0f }; ///< 해 질 녘 알림 시각
        PROPERTY( Name = "depart", Min = "_duskHour", Max = 48.0 )
        float32 _departHour{ 24.0f }; ///< 이 시각(자정)에 우주선이 저절로 떠난다. 밖에 남은 사람은 죽는다
    };
} // namespace sw

namespace sw
{
    /** @brief 들고 다니기 규칙입니다. */
    REFLECT()
    struct ScavengerCarryDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _speedPerWeight{ 0.004f }; ///< 무게 1 마다 줄어드는 이동 속도 비율
        PROPERTY( Name = "minSpeed", Min = 0.0, Max = 1.0 )
        float32 _minSpeedScale{ 0.4f };
        PROPERTY( Min = 0.0 )
        float32 _bodyWeight{ 60.0f }; ///< 동료 시신의 무게이다(양손)
        PROPERTY( Name = "slots", Min = 1, Max = 16 )
        int32 _slotCount{ 4 };
    };
} // namespace sw

namespace sw
{
    /** @brief 죽음과 전멸 규칙입니다. */
    REFLECT()
    struct ScavengerPenaltyDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _deathFine{ 0.2f }; ///< 시신을 못 가져온 사람마다 크레딧에서 이 비율을 벌금으로 낸다
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _recoveredFine{ 0.05f }; ///< 시신을 가져온 사람마다 내는 벌금 비율
        PROPERTY( Name = "allDeadLoss", Min = 0.0, Max = 1.0 )
        float32 _allDeadLossRatio{ 1.0f }; ///< 모두 죽으면 우주선 고철의 이 비율을 잃는다
        PROPERTY( Name = "allDeadKeep", Min = 0 )
        int32 _allDeadMaxKept{ 0 }; ///< 그래도 최소한 이만큼은 남긴다(0 이면 비율 그대로 잃는다)
    };
} // namespace sw

namespace sw
{
    /** @brief 시설(실내) 생성 규칙입니다. */
    REFLECT()
    struct ScavengerFacilityDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "unlockFlags" )
        vector<FlagName> _listUnlockFlag{}; ///< 방 1 번부터 차례로 그 방으로 들어가는 잠긴 문을 여는 플래그다(0 번 방은 정문이라 잠기지 않는다)
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _lockedChance{ 0.0f }; ///< 방으로 들어가는 문이 잠겨 있을 확률. 0 보다 크면 `_listUnlockFlag` 가 모든 방을 덮어야 한다
        PROPERTY()
        bool _bLockOne{ false }; ///< 확률로 하나도 안 잠기면 마지막 방의 문을 잠근다(원격 문 조작의 대상). `_lockedChance` 가 0 보다 클 때만
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _loopChance{ 0.15f }; ///< 나무 구조에 더하는 고리 통로의 확률이다(방마다 적용)
        PROPERTY( Name = "rooms", Min = 1, Max = 256 )
        int32 _minRooms{ 8 };
        PROPERTY( Name = "roomsMax", Min = "_minRooms", Max = 256 )
        int32 _maxRooms{ 14 };
        PROPERTY( Min = 0 )
        int32 _fireExits{ 1 }; ///< 바깥으로 이어진 화재 출구 수

        /** @brief 문이 잠길 수 있는 방(1 번부터) 수만큼 잠금 해제 플래그가 있으면 true 입니다. 잠기지 않는 시설(`_lockedChance` 0)은 플래그가 없어도 된다. */
        bool hasUnlockFlagForEveryRoom() const { return _lockedChance <= 0.0f || static_cast<int32>( _listUnlockFlag.size() ) >= _maxRooms - 1; }
    };
} // namespace sw

namespace sw
{
    /** @brief 고철 한 종류입니다. */
    REFLECT()
    struct ScavengerScrapDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0 )
        float32 _weight{ 10.0f };
        PROPERTY( Min = 0.0 )
        float32 _spawnWeight{ 1.0f };
        PROPERTY( Name = "min", Min = 0 )
        int32 _minValue{ 20 };
        PROPERTY( Name = "max", Required, Min = "_minValue" )
        int32 _maxValue{ 60 };
        PROPERTY()
        bool _bTwoHanded{ false }; ///< 양손 아이템이다. 드는 동안 다른 것을 줍지 못한다
    };
} // namespace sw

namespace sw
{
    /** @brief 위성(달) 하나입니다. */
    REFLECT()
    struct ScavengerMoonDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "scraps" )
        vector<hashed_string> _listScrap{}; ///< 나오는 고철이다(비어 있으면 모두)
        PROPERTY( Min = 0.0 )
        float32 _risk{ 1.0f }; ///< 위협 예산이 쌓이는 배율
        PROPERTY( Name = "valueMin", Min = 0.0 )
        float32 _minValueScale{ 1.0f }; ///< 고철 가치 배율 범위이다
        PROPERTY( Name = "valueMax", Min = "_minValueScale" )
        float32 _maxValueScale{ 1.0f };
        PROPERTY( Name = "cost", Min = 0 )
        int32 _routeCost{ 0 }; ///< 가는 데 드는 크레딧
        PROPERTY( Name = "scrap", Min = 0 )
        int32 _minScrap{ 8 };
        PROPERTY( Name = "scrapMax", Min = "_minScrap" )
        int32 _maxScrap{ 12 };
        PROPERTY()
        bool _bCompany{ false }; ///< 회사 위성이다. 시설과 위협이 없고 고철을 판다
    };
} // namespace sw

namespace sw
{
    /** @brief 괴물이 승무원을 찾는 방법입니다. */
    ENUM()
    enum class ScavengerHunt : uint8
    {
        Nearest, ///< 가장 가까운 산 승무원에게 간다
        Sight,   ///< 손전등을 켰거나 움직이는 승무원만 본다. 불을 끄고 서 있으면 지나친다(메카 카멜레온의 숨기)
        Noise,   ///< 눈이 없다. 들은 소리 쪽으로만 간다(리썰 컴퍼니의 Eyeless Dog)
    };

    /** @brief 괴물 한 종류(`<Threat>`)입니다. id 는 위협 표(`SpawnTable`)의 항목 id 와 같다. */
    REFLECT()
    struct ScavengerThreatDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        ScavengerHunt _hunt{ ScavengerHunt::Nearest };
        PROPERTY( Name = "step", Min = 0.05, Units = s )
        Duration _step{ Duration::fromSeconds( 2 ) }; ///< 한 칸 가는 시간
        PROPERTY( Min = 0.0 )
        float32 _damage{ 25.0f };
        PROPERTY( Min = 0 )
        int32 _health{ 0 }; ///< 삽으로 이만큼 치면 죽는다(0 이면 죽지 않는다). 맞으면 걸음이 처음으로 돌아간다(옥토패스의 브레이크)
        PROPERTY( Name = "freezeWatched" )
        bool _bFreezeWatched{ false }; ///< 누가 보고 있으면 움직이지 않는다(Coil-Head)
    };

    /** @brief 소리 · 시야가 닿는 칸 수와 시간(`<Senses>`)입니다. 칸 수는 지도에서 이어진 길의 걸음 수다. */
    REFLECT()
    struct ScavengerSensesDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "voiceRange", Min = 0 )
        int32 _voiceRange{ 1 }; ///< 무전기 없이 말이 들리는 거리
        PROPERTY( Name = "sightRange", Min = 0 )
        int32 _sightRange{ 2 }; ///< 켠 손전등이 보이는 거리
        PROPERTY( Name = "stepNoise", Min = 0 )
        int32 _stepNoise{ 1 }; ///< 걸음 소리가 닿는 칸 수
        PROPERTY( Name = "talkNoise", Min = 0 )
        int32 _talkNoise{ 2 };
        PROPERTY( Name = "hitNoise", Min = 0 )
        int32 _hitNoise{ 2 };
        PROPERTY( Name = "noiseTime", Min = 0.05, Units = s )
        Duration _noiseTime{ Duration::fromSeconds( 4 ) }; ///< 소리가 남는 시간
        PROPERTY( Name = "warnTime", Min = 0.05, Units = s )
        Duration _warnTime{ Duration::fromSeconds( 8 ) }; ///< 들은 경고를 기억하는 시간
    };
} // namespace sw

namespace sw
{
    /** @brief `<ScavengerCatalog>` 루트 속성의 스키마입니다. */
    REFLECT()
    struct ScavengerRootDef
    {
        REFLECT_BODY();

        PROPERTY( DefaultName, Name = "terminalShop" )
        hashed_string _terminalShopID{ "terminal" }; ///< 터미널 상점 id
        PROPERTY( DefaultName )
        hashed_string _currency{ "Credits" };
        PROPERTY( Min = 1.0 )
        float32 _crewHealth{ 100.0f };
    };
} // namespace sw

namespace sw
{
    /**
     * @class ScavengerCatalog
     * @brief `<ScavengerCatalog terminalShop="terminal" currency="Credits" crewHealth="100"><Quota start="130" days="3" increase="100" steepness="16" randomness="0.5" overtime="5" credits="60"/>
     *        <BuyRate daysLeft="3" rate="0.3"/><Day dayLength="720" arrival="7" dusk="18" depart="24"/><Carry slots="4" speedPerWeight="0.004" minSpeed="0.4" bodyWeight="60"/>
     *        <Penalty deathFine="0.2" recoveredFine="0.05" allDeadLoss="1" allDeadKeep="0"/><Facility rooms="8" roomsMax="14" lockedChance="0.2" loopChance="0.15" fireExits="1"/>
     *        <Scrap id="bolt" min="20" max="40" weight="5" spawnWeight="5" twoHanded="false"/>
     *        <Moon id="experimentation" name="Experimentation" risk="1" cost="0" scrap="8" scrapMax="12" valueMin="0.9" valueMax="1.1" scraps="bolt,bell" company="false"/></ScavengerCatalog>` 를 읽습니다.
     */
    class SW_KIT_API ScavengerCatalog : public XMLCatalog<ScavengerCatalog>
    {
        friend class XMLCatalog<ScavengerCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.scavenger.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "ScavengerCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<ScavengerCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".scavenger.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `ScavengerCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `*.scavenger.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        ScavengerCatalog();

        const ScavengerMoonDef*          findMoon( const hashed_string& id ) const { return _moonCatalog.find( id ); }
        const vector<ScavengerMoonDef>&  getMoons() const { return _moonCatalog.getAll(); }
        const ScavengerScrapDef*         findScrap( const hashed_string& id ) const { return _scrapCatalog.find( id ); }
        const vector<ScavengerScrapDef>& getScraps() const { return _scrapCatalog.getAll(); }
        const ScavengerThreatDef*        findThreat( const hashed_string& id ) const { return _threatCatalog.find( id ); }
        const ScavengerSensesDef&        getSensesSettings() const { return _senses; }
        /** @brief 마감까지 @p daysLeft 일 남았을 때의 매입률을 계산합니다. 점 사이는 선형으로 보간하고, 끝 밖은 끝 값을 쓰며, 점이 없으면 1 입니다. */
        float32                     computeBuyRate( int32 daysLeft ) const;
        const ScavengerQuotaDef&    getQuotaSettings() const { return _quota; }
        const ScavengerDayDef&      getDaySettings() const { return _day; }
        const ScavengerCarryDef&    getCarrySettings() const { return _carry; }
        const ScavengerPenaltyDef&  getPenaltySettings() const { return _penalty; }
        const ScavengerFacilityDef& getFacilitySettings() const { return _facility; }
        const hashed_string&        getTerminalShopID() const { return _terminalShopID; }
        const hashed_string&        getCurrency() const { return _currency; }
        float32                     getCrewHealth() const { return _crewHealth; }

    private:
        static constexpr const utf8* kXMLRootName = "ScavengerCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        GameCatalog<ScavengerMoonDef>   _moonCatalog;
        GameCatalog<ScavengerScrapDef>  _scrapCatalog;
        GameCatalog<ScavengerThreatDef> _threatCatalog;
        vector<ScavengerBuyRatePoint>   _listBuyRate; ///< 남은 날 오름차순이다
        ScavengerQuotaDef               _quota;
        ScavengerDayDef                 _day;
        ScavengerCarryDef               _carry;
        ScavengerPenaltyDef             _penalty;
        ScavengerFacilityDef            _facility;
        ScavengerSensesDef              _senses;
        hashed_string                   _terminalShopID;
        hashed_string                   _currency;
        float32                         _crewHealth; ///< 사람 하나의 체력
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<ScavengerCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, ScavengerCatalog );
} // namespace sw
