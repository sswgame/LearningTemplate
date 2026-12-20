#include "pch.h"

#include "Game/Samples/Hub/NileCity/NileGameModeComponent.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct NileGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "NILE" };
            static constexpr float32    kPercent = 100.0f; ///< 비율 → 백분율(로그)
        };
    } // namespace
} // namespace sw

namespace sw
{
    NileGameModeComponent::NileGameModeComponent()
        : _clock{}
        , _planner{}
        , _listClockEvent{}
        , _autoPlanPort{ *this }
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
                markLayoutChanged();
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

    bool NileGameModeComponent::AutoPlanPort::submitAutoPlanToggle()
    {
        if ( _owner.isStarted() == false )
            return false;
        _owner._bAutoPlanToggle = _owner._bAutoPlanToggle == SW_TRUE ? SW_FALSE : SW_TRUE;
        SW_LOG_INFO_ID( "NileGameMode.AutoPlanStep", "[Nile] auto plan %# (step %# of %#)", _owner._bAutoPlanToggle == SW_TRUE ? "on" : "off", _owner._planner.getNextStep(),
                        _owner._planner.getStepCount() );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 데이터
    // ------------------------------------------------------------------------------
    bool NileGameModeComponent::startGame()
    {
        if ( acquireCatalog() == false )
            return false;
        if ( _clock.initialize( makeClockSettings() ) == false )
            return false; // 범위 밖(달 길이 `_monthLength` 등)은 시계가 오류를 남겼다
        _wallet.clear();
        _wallet.add( findCatalog()->getRules()._currency, getStartingMoney() );
        TileMapXMLData tileMap;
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
        for ( const utf8* pMonth : { "Akhet1", "Akhet2", "Akhet3", "Akhet4", "Peret1", "Peret2", "Peret3", "Peret4", "Shemu1", "Shemu2", "Shemu3", "Shemu4" } )
        {
            settings._listSeason.push_back( hashed_string( pMonth ) );
        }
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
        if ( io.check( hasCity() ) == false )
            return;
        if ( io.isWriting() )
        {
            io.value( getMutableCity() );
        }
        else
        {
            optional<CitySimulation> restored = CitySimulation::make( *findCatalog(), getCity().getWidth(), getCity().getHeight(), _wallet );
            if ( io.check( restored.has_value() ) == false )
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
            markLayoutChanged();
    }

    // ------------------------------------------------------------------------------
    // 알림 · 현황
    // ------------------------------------------------------------------------------
    void NileGameModeComponent::logCityEvents()
    {
        for ( const CityEvent& event : getStepEvents() )
        {
            switch ( event._kind )
            {
                case CityEvent::Kind::MonthEnded:
                {
                    ++_monthCount;
                    SW_LOG_INFO_ID( "NileGameMode.MonthPopMoneyNet", "[Nile] month %# pop %# money %# (net %#, workers %#/%#, houses up %#, avg level %#, culture %#%%)", _monthCount, getCity().getPopulation(),
                                    _wallet.getBalance( getCity().getCurrency() ), event._value, getCity().getEmployed(), getCity().getWorkforce(), _evolvedCount, getCity().computeAverageHouseLevel(),
                                    static_cast<int32>( getCity().computeCultureCoverage() * NileGameModeComponentInternal::kPercent ) );
                    _evolvedCount = 0;
                    break;
                }
                case CityEvent::Kind::HouseEvolved:
                {
                    ++_evolvedCount;
                    break;
                }
                case CityEvent::Kind::Flood:
                {
                    SW_LOG_INFO_ID( "NileGameMode.YearNileFloodedFarm", "[Nile] year %# - the Nile flooded, farm fertility %#%%", _clock.getYear(), event._value );
                    break;
                }
                case CityEvent::Kind::HouseDevolved:
                case CityEvent::Kind::GoodsDelivered:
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
        return isAutoPlayOn() || _bAutoPlanToggle == SW_TRUE;
    }
} // namespace sw
