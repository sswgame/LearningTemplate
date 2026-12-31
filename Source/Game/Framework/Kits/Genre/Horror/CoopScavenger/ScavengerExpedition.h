/**
 * @file ScavengerExpedition.h
 * @brief 협동 수집 공포 한 판을 진행합니다. 위성 고르기(이동 비용), 착륙, 하루(기반 WorldClock, 도착과 해 질 녘과 자정 자동 이륙), 날씨(기반 WeatherState),
 *        시설, 고철 운반, 위협(기반 SpawnDirector 의 실내와 실외), 죽음과 시신 회수, 벌금, 전멸 손실, 회사 매입, 할당량, 터미널 상점(기반 ShopManager 와 Wallet)을 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerFacility.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerInventory.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerQuota.h"
#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ScavengerMoonDef;
    struct ScavengerSensesDef;

    class Archive;
    class GameFlags;
    class Inventory;
    class ItemCatalog;
    class ScavengerCatalog;
    class WeatherCatalog;
    class WeatherState;
    class Wallet;
    class WorldClock;

    /** @brief 판의 진행 단계입니다. 할당량을 못 채운 끝은 단계가 아니라 할당량의 결과(`ScavengerQuota::getResult`)이고, 디렉터는 그 값을 `finishMatch` 로 낸다. */
    ENUM()
    enum class ScavengerPhase : uint8
    {
        InOrbit = 0, ///< 궤도에 있다. 위성을 고르고 상점에서 산다
        Landed,      ///< 위성에 내렸다. 하루가 흐른다
    };

    /** @brief 명령의 결과입니다. */
    ENUM()
    enum class ScavengerActionResult : uint8
    {
        Ok = 0,
        WrongPhase, ///< 궤도 상태와 착륙 상태가 맞지 않다
        UnknownMoon,
        NotEnoughCredits,
        InvalidPlayer, ///< 없는 사람이거나 죽은 사람이다
        Blocked,       ///< 이어지지 않았거나 문이 잠겼다
        NotCompany,    ///< 회사 위성에서만 팔 수 있다
        InvalidItem,   ///< 그 사람이 들고 있지 않은 물건이다
        NotOnShip,     ///< 우주선 안에서만 할 수 있다
    };

    /** @brief `ScavengerEvent` 의 종류입니다(`ScavengerEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class ScavengerEventType : uint8
    {
        Routed = 0,    ///< `_id` 는 위성, `_value` 는 낸 비용이다
        Landed,        ///< `_id` 는 위성, `_value` 는 고철 가치 합이다
        Dusk,          ///< 해 질 녘이며 바깥이 위험해진다
        ThreatSpawned, ///< `_id` 는 위협 항목, `_value` 는 생성 번호이고 `_bIndoor` 를 쓴다
        PlayerDied,    ///< `_player` 가 죽었고, `_value` 가 1 이면 남겨져서 죽은 것이다
        BodyRecovered, ///< `_player` 의 시신이 우주선에 실렸다
        ShipDeparted,  ///< `_value` 가 1 이면 자정이나 전멸로 인한 자동 이륙이다
        CrewWiped,     ///< 모두 죽었다. `_value` 는 잃은 고철 수이다
        FinePaid,      ///< `_value` 는 벌금이다
        ScrapSold,     ///< `_value` 는 받은 크레딧이다
        QuotaMet,      ///< `_value` 는 새 할당량이다
        QuotaMissed,   ///< 마감에 할당량을 못 채웠다. `_value` 는 채운 양이다
        Count,
    };

    /** @brief 판에서 일어난 일을 알리는 이벤트입니다. */
    struct ScavengerEvent
    {
        using Type = ScavengerEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `ScavengerEventType` 이다
        hashed_string   _id{};
        optional<int32> _player{};
        int32           _value{ 0 };
        Type            _type{ Type::Routed };
        uint8           _bIndoor{ SW_FALSE };
    };

    /**
     * @class ScavengerExpedition
     * @brief 리썰 컴퍼니의 규칙을 구현합니다. 화면, 몸, 몬스터 행동은 게임이 맡고, 이 클래스는 어디에 누가 무엇을 들고 있는지와 언제 무엇이 나오는지만 정합니다.
     * @details - 날씨 값 `scrapValue`(고철 가치 배율)와 `threat`(위협 배율)를 읽는다. 날씨 표의 줄은 둘을 0 보다 크게 적어야 하고, 줄이 없는 표의 날씨는 1 로 본다.
     *          - 위협은 실내 감독과 실외 감독이 같은 테이블을 태그로 나눠 쓴다. 예산이 쌓이는 시간은 실제 초 x 위성 위험도 x 날씨 위협이다.
     *          - 자정(`departHour`)이 되거나 모두 죽으면 우주선이 저절로 뜬다. 우주선 밖에 남은 사람은 죽고, 우주선 안의 사람이 든 고철은 실린다.
     *          - 이륙할 때 죽은 사람마다 크레딧의 일정 비율을 벌금으로 낸다(시신을 실었으면 더 적은 비율). 모두 죽었으면 우주선 고철의 일정 비율을 잃는다.
     *          - 회사 위성에서만 팔 수 있고, 받는 값은 고철 가치 합 x 매입률(마감에 가까울수록 오른다)이다. 그 값이 할당량을 채운다.
     *          - 날마다 이륙하면 할당량의 남은 날이 줄고, 마감 날(남은 날 0)의 이륙에서 판정한다. 못 채우면 게임 오버이다.
     *          시드가 같고 같은 순서로 호출하면 같은 시설, 날씨, 위협, 손실이 나온다.
     */
    REFLECT( Abstract )
    class SW_KIT_API ScavengerExpedition
    {
    public:
        /** @brief 사람 하나입니다. */
        REFLECT( DevReflect )
        struct CrewMember
        {
            REFLECT_BODY( DevReflect );
            HealthStateMachine _healthStateMachine{};
            ScavengerInventory _carry{};
            hashed_string      _areaID{};                   ///< 있는 곳이다(`ship`, `outside`, 시설 방)
            uint8              _bBodyRecovered{ SW_FALSE }; ///< 죽었고 시신이 우주선에 실렸다
            uint8              _bLightOn{ SW_FALSE };       ///< 손전등을 켰다
            float2             _facing{ 0.0f, 1.0f };       ///< 보는 방향(x, y = 월드 x, z)
            hashed_string      _warnedAreaID{};             ///< 동료가 위협이 있다고 알린 곳이다(`_warnRemaining` 동안)
            Countdown          _warnRemaining{};

            bool isDead() const { return _healthStateMachine.isDead(); }
            /** @brief @p targetID 를 보고 있으면 true 입니다. 같은 곳이거나 열린 길로 이어진 곳을 마주 봅니다. 실내는 손전등이 있어야 보입니다. */
            bool isWatching( const ScavengerFacility& facility, const hashed_string& targetID ) const;
        };

        /**
         * @brief 빌려 쓰는 데이터 번들입니다. 모두 있어야 하며 원정보다 오래 살아야 합니다.
         * @details 날씨 · 위협 · 상점이 없는 판은 데이터가 정한다 — 날씨 줄이 없는 날씨 표, 항목이 없는 위협 표, 터미널 가게가 없는 가게 표를 준다.
         */
        struct Data
        {
            const ScavengerCatalog& _catalog;
            const WeatherCatalog&   _weatherCatalog; ///< 계절 이름이 위성 id 이다(`<Season season="march" weight="2"/>`)
            const SpawnTable&       _threatTable;    ///< 태그 `Indoor` 와 `Outdoor` 로 나눈다
            const ShopCatalog&      _shopCatalog;
            const ItemCatalog&      _itemCatalog;
        };

        REFLECT_BODY();

        // 날씨 값 이름은 틱마다 조회한다. 글 상수로 두면 부를 때마다 이름을 만들어(intern 표 찾기) 한 번 만든 이름을 돌려준다. 자리 id 는 `ScavengerFacility::getShipAreaID` · `getOutsideAreaID`.
        /** @brief 고철 가치 배율 날씨 값 이름(`scrapValue`)입니다. */
        static const hashed_string& getScrapValueWeatherName();
        /** @brief 위협 배율 날씨 값 이름(`threat`)입니다. */
        static const hashed_string& getThreatWeatherName();

        /**
         * @brief 새 원정을 엽니다. 회사 돈, 시계, 날씨, 플래그(시설 문 잠금 `<Facility unlockFlags>`)를 @p wallet · @p clock · @p weather · @p flags 로 빌립니다. 지갑은 시작 크레딧으로 맞추고, 시계와 날씨는 직접 흘리지 않습니다
         *        (공유 상태의 주인이 흘립니다). 내리면 그 위성의 날씨로 바꾸고, 떠나면 시계를 다음 날 도착 시각으로 넘깁니다.
         *        터미널에서 산 물건은 빌린 우주선 창고(@p shipStorage)에 들어가며, 창고는 원정보다 오래 살아야 합니다.
         *        @p crewCount 가 1 보다 작거나 승무원 체력 설정이 범위 밖이거나 날씨 줄에 두 배율이 없으면 오류를 남기고 nullopt 를 반환합니다(승무원 수를 1 로 올려 대신 시작하지 않는다).
         */
        [[nodiscard]] static optional<ScavengerExpedition> make( const Data& data, Wallet& wallet, WorldClock& clock, WeatherState& weather, GameFlags& flags, Inventory& shipStorage,
                                                                 uint32 seed, int32 crewCount );

        /** @brief 궤도에서 위성으로 이동합니다(비용을 냅니다). 이미 그 위성이면 공짜입니다. */
        ScavengerActionResult routeTo( const hashed_string& moonID );
        /** @brief 지금 위성에 내립니다. 하루가 시작되고 시설, 날씨, 위협이 정해집니다. */
        ScavengerActionResult land();
        /** @brief 이륙합니다(사람이 레버를 당겼을 때). */
        ScavengerActionResult takeOff();
        void                  update( GameSeconds frameTime );

        /** @brief 이어진 곳으로 옮깁니다(잠긴 문은 막힙니다). */
        ScavengerActionResult movePlayer( int32 player, const hashed_string& areaID );
        /** @brief 그 방의 바닥에서 줍습니다. */
        ScavengerPickupResult pickUp( int32 player, uint32 uid );
        /** @brief 우주선 안에서 든 것을 모두 싣고, 실은 수를 반환합니다. */
        int32 depositToShip( int32 player );
        /** @brief 잠긴 문을 엽니다(열쇠와 자물쇠 따개를 쓸지는 게임이 판단합니다). */
        bool unlockDoor( const hashed_string& roomID ) { return _facility.unlockDoor( roomID ); }
        /** @brief 보안 문을 원격으로 여닫습니다(우주선에서 조작하는지는 게임이 판단합니다). */
        bool toggleDoor( const hashed_string& roomID ) { return _facility.toggleDoor( roomID ); }
        /** @brief 피해를 주고, 체력이 실제로 받은 양을 반환합니다. */
        float32 applyDamage( int32 player, float32 amount );
        void    killPlayer( int32 player );
        /** @brief 산 승무원을 지도의 곳 @p areaID 에 바로 세웁니다(문을 보지 않는다). 내려 있지 않거나 없는 곳이면 false 입니다. */
        [[nodiscard]] bool placeCrew( int32 player, const hashed_string& areaID );
        /** @brief 내려 있는 하루를 시계의 @p hour 시로 넘깁니다. 지난 시각이거나 자동 이륙 시각 이후면 false 입니다. */
        [[nodiscard]] bool skipToHour( float32 hour );
        /** @brief 게임 쪽 위협이 사라졌음을 알립니다. */
        void notifyThreatDespawned( bool bIndoor, uint32 spawnID );
        /** @brief 산 승무원이 보는 방향을 바꿉니다. 0 벡터는 무시합니다. */
        void setFacing( int32 player, const float2& facing );
        /** @brief 산 승무원의 손전등을 켜고 끕니다(손전등이 있는지는 게임이 판단합니다). */
        void toggleLight( int32 player );
        /**
         * @brief @p speaker 가 @p listThreatArea 의 위협을 말로 알립니다. 들은 사람은 가장 가까운 위협의 자리를 `warnTime` 동안 기억합니다.
         * @details 무전기(@p bRadio)가 있으면 거리와 상관없이, 없으면 `voiceRange` 안의 산 사람만 듣습니다.
         * @return 들은 사람 수입니다.
         */
        int32 warnCrew( int32 speaker, const vector<hashed_string>& listThreatArea, bool bRadio );
        /** @brief @p player 가 기억하는 경고의 위협 자리까지 칸 수입니다(0 은 같은 칸). 내려 있지 않거나 죽었거나 경고가 없으면 없음입니다. */
        optional<int32> computeWarningSteps( int32 player ) const;
        /** @brief @p viewer 의 화면이 보이는 승무원입니다. 죽었으면 @p selected(죽었으면 다음 산 사람, 관전), 우주선에 있으면 고른 산 사람(지도 · 카메라 안내), 아니면 자신입니다. */
        int32 findViewCrew( int32 viewer, int32 selected ) const;
        /** @brief @p after 다음의 산 승무원입니다. 아무도 살아 있지 않으면 @p after 입니다. */
        int32 findNextLivingCrew( int32 after ) const;

        /** @brief 회사에서 우주선 고철을 모두 팔고 받은 크레딧을 반환합니다(회사가 아니면 0 이고 @p outResult 에 사유를 담습니다). */
        int32 sellAllShipScrap( ScavengerActionResult& outResult );
        /** @brief 터미널 상점에서 삽니다(우주선 창고로 들어갑니다). */
        ShopResult buyFromTerminal( const hashed_string& itemID, int32 count );
        void       pollEvents( vector<ScavengerEvent>& outListEvent );

        /**
         * @brief 사람(체력, 든 것, 위치, 시신), 우주선 고철, 할당량, 시설, 위협 감독 둘, 상점 시세, 난수, 위성 id, 시드, 내린 시간, 단계, 해 질 녘 알림을 씁니다.
         *        카탈로그, 빌린 지갑, 시계, 날씨, 플래그, 우주선 창고는 저장하지 않습니다(주인이 저장합니다). 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 같은 데이터와 같은 사람 수로 연 원정에 호출해야 합니다. 데이터가 깨졌거나 없는 위성이면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        ScavengerPhase          getPhase() const { return _phase; }
        const ScavengerMoonDef* getMoon() const { return _pMoon; }
        const ScavengerQuota&   getQuota() const { return _quota; }
        /** @brief 카탈로그의 `<Senses>` 입니다. */
        const ScavengerSensesDef& getSensesSettings() const;
        int64                     getCredits() const;
        const ScavengerFacility&  getFacility() const { return _facility; }
        /** @brief 터미널 상점(값 · 재고 · 살 수 있는지)입니다. 가게 id 는 카탈로그의 `getTerminalShopID` 입니다. */
        const ShopManager&            getShop() const { return _shop; }
        const vector<ScavengerScrap>& getShipScrap() const { return _listShipScrap; }
        int32                         computeShipValue() const;
        const CrewMember*             findCrewMember( int32 player ) const;
        int32                         getCrewCount() const { return static_cast<int32>( _listCrew.size() ); }
        int32                         countAlive() const;
        /** @brief 내린 뒤 흐른 게임 시간(시)을 반환합니다. */
        float32 getHoursOnMoon() const { return _hoursOnMoon; }
        /** @brief 날씨 값을 배율로 바꿉니다. 0 이하(그 값을 정하지 않은 날씨)는 1 입니다. 원정과 HUD 가 같은 규칙을 쓴다. */
        static float32 toWeatherScale( float32 value ) { return value > 0.0f ? value : 1.0f; }

    private:
        ScavengerExpedition( const Data& data, Wallet& wallet, WorldClock& clock, WeatherState& weather, GameFlags& flags, Inventory& shipStorage, uint32 seed, int32 crewCount );
        /** @brief 할당량이 판 결과를 냈으면(마감을 못 채웠다) true 입니다. 끝난 원정은 궤도에 머물고 이동 · 착륙 · 구매를 거절한다. */
        bool    isMatchEnded() const { return _quota.getResult() != MatchResult::Ongoing; }
        float32 computeWeatherValue( const hashed_string& name ) const;
        /** @brief 살아 있는 승무원입니다. 번호가 범위 밖이거나 죽었으면 nullptr 입니다. */
        CrewMember* findAliveMember( int32 player );
        /** @brief 우주선에 실립니다. 시신이면 회수로 적고, 고철이면 오늘 날짜를 붙여 창고에 넣는다. */
        void loadOntoShip( ScavengerScrap scrap );
        void handleDeath( int32 player, bool bLeftBehind );
        void departShip( bool bAuto );
        void loseScrapOnWipe();
        void resetCrew();
        void collectThreatEvents( SpawnDirector& director, bool bIndoor );
        void pushEvent( ScavengerEvent::Type type, optional<int32> player, int32 value, const hashed_string& id = hashed_string{} );
        /** @brief 빌린 시계의 날을 반환합니다. 그날의 배치, 위협, 날씨 시드로 씁니다. */
        int32 getDayIndex() const;
        /** @brief 위협 예산 배율(위성 위험도 x 날씨)을 반환합니다. */
        float32 computeThreatScale() const;
        /** @brief 든 것을 지금 방 바닥에 내려놓습니다(우주선 안이면 우주선에 싣습니다). */
        FUNCTION( TestCallable )
        ScavengerActionResult dropItem( int32 player, uint32 uid );
        /** @brief 지금 팔면 받는 값을 계산합니다. */
        FUNCTION( TestCallable )
        int32 computeSellValue() const;

    private:
        PROPERTY( CustomSave )
        vector<CrewMember> _listCrew;
        PROPERTY( RuntimeState )
        vector<ScavengerScrap> _listShipScrap{};
        PROPERTY( NoSave )
        NotificationBuffer<ScavengerEvent> _eventBuffer;
        const ScavengerCatalog*            _pCatalog;        ///< 빌린 카탈로그(생성 때 정해져 늘 있다 — 아래 빌림도 같다)
        const WeatherCatalog*              _pWeatherCatalog; ///< 빌린 날씨 표
        const SpawnTable*                  _pThreatTable;    ///< 빌린 위협 표
        PROPERTY( CustomSave )
        SpawnDirector _indoorDirector; ///< 내린 단계 · 위성으로 위협 표를 다시 걸고(`initialize`) 손 본문이 읽는다
        PROPERTY( CustomSave )
        SpawnDirector           _outdoorDirector; ///< 위와 같다
        Inventory*              _pShipStorage;    ///< 우주선 창고(빌림)
        Wallet*                 _pWallet;         ///< 빌린 지갑(회사 돈)
        WorldClock*             _pClock;          ///< 빌린 시계이다. 떠나면 다음 날 도착 시각으로 넘긴다
        WeatherState*           _pWeather;        ///< 빌린 날씨이다. 내리면 그 위성의 날씨로 바꾼다
        const ScavengerMoonDef* _pMoon;
        PROPERTY( RuntimeState )
        uint32 _seed{ 1u };
        PROPERTY( RuntimeState )
        ScavengerPhase _phase{ ScavengerPhase::InOrbit };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bDuskAnnounced{ SW_FALSE };
        PROPERTY( RuntimeState )
        ScavengerQuota _quota{};
        PROPERTY( RuntimeState )
        ScavengerFacility _facility; ///< 읽기 검사 · 지도 다시 만들기는 시설 형식의 `ReadValidate` · 읽은 뒤 처리기가 맡는다
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _hoursOnMoon{ 0.0f };
        PROPERTY( RuntimeState )
        ShopManager _shop; ///< 값 코덱(`ShopManager::serializeState`)으로 실려 제 읽기 검사를 그대로 지닌다. 맨 끝이라 앞 칸의 바이트 자리는 그대로다
    };
} // namespace sw
