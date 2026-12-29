/**
 * @file NileGameModeComponent.cpp
 * @brief 나일 도시 미니게임(nilecity)의 규칙을 돌리는 컴포넌트입니다 — 나일 강 땅(`NileCityPlanner`), 자동 계획, 열두 달 나일 달력(해가 바뀌면 범람), 도시 금고와 월별 로그를 맡습니다.
 * @details 도시 규칙(노동, 순회 일꾼, 물자 사슬, 집 진화, 범람)은 키트의 `CitySimulation` 이, 짓기 · 시간 명령과 알림은 키트 디렉터 바탕(`CityBuilderGameModeComponent`)이 맡는다.
 *          입력 · 커서 · 모습은 키트 클라이언트(`CityBuildInputComponent` · `CityViewComponent`)가 같은 오브젝트에서 이 디렉터를 읽고 명령해 처리한다 — 이 게임 코드는 그것을 모른다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/TileMap/TileMapData.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/ICityAutoPlanner.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"
#include "Game/Samples/Hub/NileCity/NileCityPlanner.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    namespace
    {
        /**
         * @brief 주인 @p TOwner 의 공개 `submitAutoPlanToggle` 로 자동 계획 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = ICityAutoPlanner )` 를 붙인
         *        `CityAutoPlannerPort<TOwner> _port{ *this };` 멤버 하나로 계약을 내보낸다(포트 몸통을 클래스마다 다시 쓰지 않는다).
         */
        template <typename TOwner>
        struct CityAutoPlannerPort final : ICityAutoPlanner
        {
            explicit CityAutoPlannerPort( TOwner& owner ) noexcept
                : _owner{ owner }
            {
            }

            [[nodiscard]] bool submitAutoPlanToggle() override { return _owner->submitAutoPlanToggle(); }

        private:
            InterfacePortOwner<TOwner> _owner;
        };

        struct NileGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "NILE" };
        };
    } // namespace

    /**
     * @class NileGameModeComponent
     * @brief 나일 도시 한 판입니다. 플레이가 시작되면 도시 데이터를 읽고 땅을 칠한 새 도시를 엽니다.
     * @details 도시는 PROPERTY 가 아닌 런타임 상태이므로 세이브 · 핫 리로드가 본문(`serializeGameState`)으로 넘긴다. 금고 · 달력은 키트 하나만 쓰는 게임이라 디렉터가 보관한다.
     */
    REFLECT( Category = "CityBuilder", DisplayName = "Nile Game Mode", Tooltip = "Runs the Nile city: the river land, the auto plan, the Nile calendar and the city treasury" )
    class NileGameModeComponent : public CityBuilderGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit NileGameModeComponent( GameObject& owner );
        ~NileGameModeComponent() override;

        const Wallet* findCityWallet() const override { return &_wallet; }
        /** @brief 해 · 달 · 자동 계획 진행을 더한 도시 현황입니다. */
        void logStatus() const override;
        /** @brief `ICityAutoPlanner` 포트의 몸통입니다 — 자동 계획을 켜고 끕니다. 설정 PROPERTY 와 전역 변수와는 별개인 실행 상태를 뒤집는다. 판이 열리기 전이면 false 입니다. */
        [[nodiscard]] bool submitAutoPlanToggle();

    protected:
        /** @brief 도시 데이터를 읽고 땅을 칠한 새 도시를 엽니다. */
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateGame( GameSeconds frameTime ) override;
        /** @brief 도시 상태(시뮬레이션, 자동 계획 진행, 달력)를 씁니다. 금고 · 배속은 상태 칸이다. `ComponentStateCodec::captureObject` 가 부릅니다. */
        void serializeGameState( StateIO& io ) override;

    private:
        /** @brief 나일 달력입니다. 아케트, 페레트, 셰무가 각각 네 달씩(열두 달)이며, 계절 하루가 한 달입니다. */
        WorldClockRules makeClockSettings() const;
        /** @brief 이번 걸음의 도시 알림에서 달 · 진화 · 범람을 세고 달마다 로그를 남깁니다. */
        void logCityEvents();
        bool isAutoPlanOn() const;
        /** @brief @p outPlanner 를 배치(`_layout`)와 자동 계획 파일로 다시 세웁니다. 계획을 읽지 못하면 false 이고 이유는 플래너가 남깁니다. */
        [[nodiscard]] bool resetPlanner( NileCityPlanner& outPlanner ) const;

    private:
        PROPERTY( Category = "Data", DisplayName = "Auto Plan", Tooltip = "Build order the auto plan follows (roads, buildings and population thresholds); required" )
        DataPath _autoPlanPath{};
        PROPERTY( Category = "City", DisplayName = "Seconds Per Month", Tooltip = "Real seconds in one city month before the time scale", Min = 1.0, Units = s )
        Duration _monthLength{ Duration::fromSeconds( 20 ) };
        PROPERTY( Category = "City", DisplayName = "Months", Tooltip = "Months of the city calendar in order (each is one day of the world clock); required" )
        vector<hashed_string> _listMonth{};

        PROPERTY( Category = "Map", DisplayName = "Tile Map", Tooltip = "Tile map of the land: the city size and the data layer 'terrain' whose values are numbers of Terrains; required" )
        AssetRef<TileMapData> _tileMapPath;
        PROPERTY( Category = "Map", DisplayName = "Terrains", Tooltip = "Terrains (city catalog) the map's data layer 'terrain' numbers from 0; every value of the layer needs one" )
        vector<CatalogKey<CityTerrainDef>> _listTerrain{};
        PROPERTY( Category = "Auto Plan", DisplayName = "Layout", Tooltip = "Road, farm and block thresholds the auto plan builds by" )
        NileCityLayout _layout{};

        PROPERTY( RuntimeState )
        Wallet _wallet{}; ///< 도시 금고. 키트 하나만 쓰는 게임이라 디렉터가 보관하고 빌려 준다(읽기는 제자리 대입이라 빌린 주소가 그대로다).
        PROPERTY( CustomSave )
        WorldClock _clock; ///< 달력. 하루가 한 달이다(계절 이름은 `_listMonth`). 디렉터가 보관하고 시간을 흘린다.
        PROPERTY( CustomSave )
        NileCityPlanner _planner;
        PROPERTY( NoSave )
        vector<WorldClockEvent> _listClockEvent; ///< 이번 틱의 달력 알림(스크래치).
        PROPERTY( RuntimeState, Watch = "Nile.Month", Tooltip = "Months the city has run" )
        int32 _monthCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _evolvedCount{ 0 }; ///< 이번 달 올라간 집 수(월말 로그).
        PROPERTY( Interface = ICityAutoPlanner )
        CityAutoPlannerPort<NileGameModeComponent> _autoPlanPort{ *this };

        PROPERTY( RuntimeState )
        uint8                  _bAutoPlanToggle : 1; ///< T 로 켠 자동 계획(설정 PROPERTY 와 전역 변수와는 별개인 실행 상태다).
        [[maybe_unused]] uint8 _reserved        : 7;
    };

    NileGameModeComponent::NileGameModeComponent( GameObject& owner )
        : CityBuilderGameModeComponent{ owner }
        , _clock{}
        , _planner{}
        , _listClockEvent{}
        , _bAutoPlanToggle{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    NileGameModeComponent::~NileGameModeComponent() = default;

    void NileGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "NileGameMode.CityFoundedNileWASD", "[Nile] the city is founded on the Nile - WASD pan, wheel zoom, Q/E pick building, R road, left click build, right click demolish, "
                                                            "T auto plan, P pause, - = speed, F1 status" );
    }

    void NileGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime > 0.0f )
        {
            if ( isAutoPlanOn() && _planner.advance( getMutableCity(), _wallet, findCatalog()->getRoadCost() ) > 0 )
                markViewChanged();
            if ( getSpeed().isPaused() == false )
            {
                // 시계는 도시가 진행한 시간으로 민다 — 따로 곱하면 프레임 상한에 잘린 도시와 어긋난다(감사 K-6). 배속은 디렉터가 쥔다(시계 배율은 1).
                _clock.update( getMutableCity().update( frameTime, getSpeed().getTimeScale() ) );
                _listClockEvent.clear();
                _clock.pollEvents( _listClockEvent );
                settleMonths( getMutableCity(), _listClockEvent );
            }
        }
        collectStepEvents();
        logCityEvents();
    }

    bool NileGameModeComponent::submitAutoPlanToggle()
    {
        if ( isStarted() == false )
            return false;
        _bAutoPlanToggle = _bAutoPlanToggle == SW_TRUE ? SW_FALSE : SW_TRUE;
        SW_LOG_INFO_ID( "NileGameMode.AutoPlanStep", "[Nile] auto plan %# (step %# of %#)", _bAutoPlanToggle == SW_TRUE ? "on" : "off", _planner.getNextStep(), _planner.getStepCount() );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 데이터
    // ------------------------------------------------------------------------------
    bool NileGameModeComponent::startGame()
    {
        if ( loadGameCatalog() == false )
            return false;
        if ( _listMonth.empty() )
        {
            SW_LOG_ERROR_ID( "NileGameMode.MonthsMissing", "[Nile] the game mode needs the months of its calendar (_listMonth) - the city cannot start" );
            return false;
        }
        if ( _clock.initialize( makeClockSettings() ) == false )
            return false; // 범위 밖(달 길이 `_monthLength` 등)은 시계가 오류를 남겼다
        _wallet.clear();
        _wallet.add( findCatalog()->getRules()._currency, getStartingMoney() );
        TileMapData tileMap;
        if ( _tileMapPath.empty() || tileMap.load( AssetID{ _tileMapPath } ) == false )
        {
            SW_LOG_ERROR_ID( "NileGameMode.MapMissing", "[Nile] the game mode needs a readable _tileMapPath (got '%#') - the city cannot start", _tileMapPath.c_str() );
            return false;
        }
        vector<hashed_string> listTerrain;
        for ( const CatalogKey<CityTerrainDef>& terrain : _listTerrain )
        {
            listTerrain.push_back( terrain.key() );
        }
        optional<CitySimulation> city = CitySimulation::make( *findCatalog(), tileMap._width, tileMap._height, _wallet );
        if ( city.has_value() == false )
            return false; // 범위 밖 도시 설정은 도시가 오류를 남겼다
        if ( NileCityPlanner::paintTerrain( *city, tileMap, listTerrain ) == false )
            return false; // 모자란 땅 · 레이어는 플래너가 남겼다
        if ( resetPlanner( _planner ) == false )
            return false;
        return beginCity( std::move( *city ) );
    }

    WorldClockRules NileGameModeComponent::makeClockSettings() const
    {
        WorldClockRules settings;
        settings._listSeason    = _listMonth;
        settings._daysPerSeason = 1;
        settings._startHour     = 0.0f; // 첫 달도 꼭 한 달
        settings._dayLength     = _monthLength;
        return settings;
    }

    bool NileGameModeComponent::resetPlanner( NileCityPlanner& outPlanner ) const
    {
        return outPlanner.reset( _layout, AssetID{ _autoPlanPath.isSet() ? string_view{ _autoPlanPath.get() } : string_view{} } );
    }

    // ------------------------------------------------------------------------------
    // 상태 쓰기 · 복원하기(핫 리로드 · 세이브)
    // ------------------------------------------------------------------------------
    void NileGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( NileGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판(`hasCity`)만 쓰고 읽는다. 읽을 도시는 열린 도시와 같은 크기 · 카탈로그 · 지갑으로 만든다.
        if ( io.validate( hasCity() ) == false )
            return;
        if ( io.isWriting() )
        {
            io.value( getMutableCity() );
        }
        else
        {
            optional<CitySimulation> restored = CitySimulation::make( *findCatalog(), getCity().getWidth(), getCity().getHeight(), _wallet );
            if ( io.validate( restored.has_value() ) == false )
                return;
            io.value( *restored );
            if ( io.isOk() == false )
                return;
            getMutableCity() = std::move( *restored ); // 열린 도시 자리에 옮겨 받아, 알림 소비자 표를 그대로 둔다
        }
        if ( io.valueInitialized( _planner, [this]( NileCityPlanner& planner )
        { return resetPlanner( planner ); } ) == false )
            return;
        if ( io.valueInitialized( _clock, [this]( WorldClock& clock )
        { return clock.initialize( makeClockSettings() ); } ) == false )
            return;
        // 금고 · 배속 · 달 수 · 진화 수 · 자동 계획 토글은 상태 칸이다(`GameModeComponent::serializeState`). 범위 밖 배속은 `GameSpeedControl` 의 읽기 검사가 거절한다.
        io.end();
        if ( io.isReading() && io.isOk() )
            markViewChanged();
    }

    // ------------------------------------------------------------------------------
    // 알림 · 현황
    // ------------------------------------------------------------------------------
    void NileGameModeComponent::logCityEvents()
    {
        for ( const CityEvent& event : getStepEvents() )
        {
            switch ( event._type )
            {
                case CityEvent::Type::MonthEnded:
                {
                    ++_monthCount;
                    SW_LOG_INFO_ID( "NileGameMode.MonthPopMoneyNet", "[Nile] month %# pop %# money %# (net %#, workers %#/%#, houses up %#, avg level %#, culture %#%%)", _monthCount, getCity().getPopulation(),
                                    _wallet.getBalance( getCity().getCurrency() ), event._value, getCity().getEmployed(), getCity().getWorkforce(), _evolvedCount, getCity().computeAverageHouseLevel(),
                                    static_cast<int32>( getCity().computeCultureCoverage() * constant::ratio::kPercent<float32> ) );
                    _evolvedCount = 0;
                    break;
                }
                case CityEvent::Type::HouseEvolved:
                {
                    ++_evolvedCount;
                    break;
                }
                case CityEvent::Type::Flood:
                {
                    SW_LOG_INFO_ID( "NileGameMode.YearNileFloodedFarm", "[Nile] year %# - the Nile flooded, farm fertility %#%%", _clock.getYear(), event._value );
                    break;
                }
                case CityEvent::Type::Disaster:
                {
                    SW_LOG_INFO_ID( "NileGameMode.Disaster", "[Nile] disaster - %# people lost", event._value );
                    break;
                }
                default: // 로그로 남기지 않는 사건
                {
                    break;
                }
            }
        }
    }

    void NileGameModeComponent::logStatus() const
    {
        SW_LOG_INFO_ID( "NileGameMode.YearMonth", "[Nile] year %# month %# · plan %#/%#", _clock.getYear(), _clock.getSeasonIndex() + 1, _planner.getNextStep(), _planner.getStepCount() );
        CityBuilderGameModeComponent::logStatus();
    }

    bool NileGameModeComponent::isAutoPlanOn() const
    {
        return isAutoPlayOn( _bAutoPlanToggle == SW_TRUE );
    }
} // namespace sw

#include "NileGameModeComponent.cpp.gen.inl"
