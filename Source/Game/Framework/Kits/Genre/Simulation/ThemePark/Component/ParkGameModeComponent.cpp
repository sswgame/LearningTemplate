#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Component/ParkGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGridObstacle.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    namespace
    {
        struct ParkGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "PARK" };

            static constexpr float32 kWalkGridMargin        = 24.0f; ///< 걷는 격자가 정문 · 놀이기구 자리 밖으로 더 덮는 거리(m) — 코스터 줄 입구와 둘러보는 자리가 든다
            static constexpr float32 kStationCenterDistance = 6.0f;  ///< 줄 입구를 잡는 스테이션 가운데의 트랙 거리(m)
            static constexpr float32 kEntranceSideDistance  = 5.0f;  ///< 스테이션에서 줄 입구까지 바깥쪽 거리(m)
        };
    } // namespace

    ParkGameModeComponent::ParkGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _walkGrid{}
        , _simulation{}
        , _startingCash{ 0 }
        , _pLayoutCatalog{}
        , _settings{}
        , _listPlacement{}
        , _listCoaster{}
        , _parkYaw{ 0.0f }
        , _parkRevision{ 0 }
    {
    }

    ParkGameModeComponent::~ParkGameModeComponent() = default;

    void ParkGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "ParkGameMode.ParkOpen", "[Park] park is open" );
        logStatus();
    }

    void ParkGameModeComponent::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        MinigameResultValue::addMoney( outListValue, _wallet.getBalance( _settings._currency ) - _startingCash );
    }

    void ParkGameModeComponent::updateGame( GameSeconds frameTime )
    {
        _simulation.update( frameTime );
        if ( isAutoPlayOn() && _autoBuildTimer.updateRepeat( frameTime, _autoBuildInterval, true ) )
            (void)buildCheapestRemaining(); // 돈이 모자라면 다음 차례에 다시 본다
        // 열차만 나아간다. 차 · 평지 놀이기구의 모습은 클라이언트 뷰가 이 상태를 읽어 맞춘다.
        for ( unique_ptr<CoasterState>& pCoaster : _listCoaster )
        {
            // 고장 · 사고가 난 코스터의 열차는 선다.
            const RidePlacement&  placement = _listPlacement[static_cast<size_t>( pCoaster->_placementIndex )];
            const ParkRide* const pRide     = VectorUtil::findAt( _simulation.getRides(), placement._rideIndex );
            if ( pRide == nullptr || pRide->isBroken() == false )
                pCoaster->_train.step( frameTime );
        }
    }

    uint32 ParkGameModeComponent::getBreakdownCount() const
    {
        uint32 count = 0;
        for ( const ParkRide& ride : _simulation.getRides() )
        {
            count += ride._breakdownCount;
        }
        return count;
    }

    const CoasterTrain* ParkGameModeComponent::findCoasterTrain( int32 coasterIndex ) const
    {
        if ( VectorUtil::isValidIndex( _listCoaster, coasterIndex ) == false )
            return nullptr;
        // 뷰가 워커에서 부른다. 컨테이너 인덱스 대신 포인터로 읽는다.
        const CoasterState* pCoaster = _listCoaster.data()[coasterIndex].get();
        return pCoaster != nullptr ? &pCoaster->_train : nullptr;
    }

    optional<int32> ParkGameModeComponent::findCoasterIndex( int32 placementIndex ) const
    {
        return VectorUtil::findIndexBy<&CoasterState::_placementIndex, int32>( _listCoaster, placementIndex );
    }

    // ------------------------------------------------------------------------------
    // 명령(클라이언트 모듈)
    // ------------------------------------------------------------------------------
    bool ParkGameModeComponent::submitBuild( int32 placementIndex )
    {
        return isStarted() && buildPlacement( placementIndex );
    }

    bool ParkGameModeComponent::submitBuildCheapest()
    {
        return isStarted() && buildCheapestRemaining();
    }

    bool ParkGameModeComponent::submitToggleRideOpen( int32 rideIndex )
    {
        if ( hasRide( rideIndex ) == false )
            return false;
        const ParkRide& ride = _simulation.getRides()[static_cast<size_t>( rideIndex )];
        _simulation.setRideOpen( rideIndex, ride._bOpen == SW_FALSE );
        SW_LOG_INFO_ID( "ParkGameMode.Now", "[Park] %# is now %#", ride._name.c_str(), ride._bOpen != SW_FALSE ? "open" : "closed" );
        return true;
    }

    bool ParkGameModeComponent::submitRidePriceChange( int32 rideIndex, int32 delta )
    {
        if ( hasRide( rideIndex ) == false )
            return false;
        const ParkRide& ride = _simulation.getRides()[static_cast<size_t>( rideIndex )];
        _simulation.setRidePrice( rideIndex, ride._price + delta );
        SW_LOG_INFO_ID( "ParkGameMode.TicketWorthAbout", "[Park] %# ticket $%# (worth about $%#)", ride._name.c_str(), ride._price, static_cast<int32>( ThemeParkSimulation::computeRideValue( ride ) ) );
        return true;
    }

    bool ParkGameModeComponent::submitEntryFeeChange( int32 delta )
    {
        if ( isStarted() == false )
            return false;
        _simulation.setEntryFee( _simulation.getSettings()._entryFee + delta );
        SW_LOG_INFO_ID( "ParkGameMode.EntryFee", "[Park] entry fee $%#", _simulation.getSettings()._entryFee );
        return true;
    }

    bool ParkGameModeComponent::submitHireStaff( ParkStaffRole role )
    {
        if ( isStarted() == false || _simulation.hireStaff( role ) == false )
            return false;
        SW_LOG_INFO_ID( "ParkGameMode.StaffHired", "[Park] 직원을 고용했다(역할 %#, 모두 %# 명)", static_cast<uint32>( role ), getStaffCount() );
        return true;
    }

    bool ParkGameModeComponent::submitBuildExhibit()
    {
        if ( isStarted() == false )
            return false;
        const optional<int32> cheapest = findCheapestPending( []( const RidePlacement& placement )
        { return placement._ride._bExhibit != SW_FALSE; } );
        return cheapest.has_value() && buildPlacement( *cheapest );
    }

    bool ParkGameModeComponent::submitImproveExhibit()
    {
        if ( isStarted() == false )
            return false;
        const ParkExhibit* pWorst = nullptr;
        for ( const ParkExhibit& exhibit : _simulation.getExhibits() )
        {
            if ( pWorst == nullptr || exhibit.computeWelfare() < pWorst->computeWelfare() )
                pWorst = &exhibit;
        }
        return pWorst != nullptr && _simulation.improveHabitat( pWorst->_rideIndex );
    }

    uint32 ParkGameModeComponent::getAnimalCount() const
    {
        int32 count = 0;
        for ( const ParkExhibit& exhibit : _simulation.getExhibits() )
        {
            count += exhibit._animalCount;
        }
        return static_cast<uint32>( count );
    }

    optional<int32> ParkGameModeComponent::findTicketPrice( const hashed_string& rideID ) const
    {
        const ParkRide* const pRide = VectorUtil::findBy<&ParkRide::_id>( _simulation.getRides(), rideID );
        return pRide != nullptr ? optional<int32>{ pRide->_price } : nullopt;
    }

    optional<int32> ParkGameModeComponent::findQueueLength( const hashed_string& rideID ) const
    {
        const ParkRide* const pRide = VectorUtil::findBy<&ParkRide::_id>( _simulation.getRides(), rideID );
        return pRide != nullptr ? optional<int32>{ static_cast<int32>( pRide->_listQueue.size() ) } : nullopt;
    }

    bool ParkGameModeComponent::hasRide( int32 rideIndex ) const
    {
        return isStarted() && VectorUtil::isValidIndex( _simulation.getRides(), rideIndex );
    }

    // ------------------------------------------------------------------------------
    // 데이터와 건설
    // ------------------------------------------------------------------------------
    template <typename TPredicate>
    optional<int32> ParkGameModeComponent::findCheapestPending( TPredicate predicate ) const
    {
        optional<int32> cheapest;
        for ( int32 placementIndex = 0; placementIndex < static_cast<int32>( _listPlacement.size() ); ++placementIndex )
        {
            const RidePlacement& placement = _listPlacement[static_cast<size_t>( placementIndex )];
            if ( placement._rideIndex >= 0 || predicate( placement ) == false )
                continue;
            if ( cheapest.has_value() == false || placement._buildCost < _listPlacement[static_cast<size_t>( *cheapest )]._buildCost )
                cheapest = placementIndex;
        }
        return cheapest;
    }

    bool ParkGameModeComponent::placeLayout( const ParkLayout& layout )
    {
        const GameObject&           owner   = getOwner();
        const SceneComponent* const pOrigin = findOwnerScene();
        if ( pOrigin == nullptr )
        {
            SW_LOG_ERROR_ID( "ParkGameMode.OriginMissing", "[Park] '%#' has no scene component - the park has no origin and cannot open", getOwnerName().c_str() );
            return false;
        }
        // 놀이공원 시뮬레이션(손님 · 트랙)은 절대 자리에서 돈다 — 월드 원점이 옮겨져도 시뮬레이션 자리는 그대로이고 모습만 로컬로 옮긴다.
        const WorldOrigin& worldOrigin = owner.getManager()->getWorldOrigin();
        const float4x4     world       = worldOrigin.toAbsolute( pOrigin->getWorldMatrix() );
        _parkYaw                       = OrientationUtil::computeYawFromWorld( world );
        _settings._gatePosition        = float3::transform( layout.getGatePosition(), world );
        // 씬에 놓인 정문이 있으면 그 위치가 정문이다. 에디터에서 옮기면 손님 경로가 따라온다.
        const GameObject* const     pGate      = findGameObject( _gate );
        const SceneComponent* const pGateScene = pGate != nullptr ? pGate->getPrimarySceneComponent() : nullptr;
        if ( pGateScene != nullptr )
            _settings._gatePosition = worldOrigin.toAbsolute( pGateScene->getWorldPosition() );
        _listPlacement.clear();
        _listPlacement.reserve( layout.getPlacements().size() );
        for ( const ParkRidePlacement& placement : layout.getPlacements() )
        {
            RidePlacement ride{};
            static_cast<ParkRidePlacement&>( ride ) = placement;
            ride._position                          = float3::transform( placement._position, world );
            ride._ride._entrance                    = float3::transform( placement._ride._entrance, world );
            // shortcut: 영역은 축 정렬 사각형이라 공원 요가 90 도 배수가 아니면 크기를 돌리지 않는다, 공원을 돌려 놓는 허브가 땅을 빌려 줄 때 회전 사각형으로 올린다.
            ride._ride._footprintCenter = float3::transform( placement._ride._footprintCenter, world );
            ride._heading += MathUtil::toDegree( _parkYaw );
            _listPlacement.push_back( ride );
        }
        if ( _listPlacement.empty() == false )
            return true;
        SW_LOG_ERROR_ID( "ParkGameMode.PlacesNoRidesPark", "[Park] %# places no rides - the park cannot open", _parkDataPath.c_str() );
        return false;
    }

    bool ParkGameModeComponent::rebuildWalkGrid()
    {
        using Internal = ParkGameModeComponentInternal;
        float3 minimum = _settings._gatePosition;
        float3 maximum = _settings._gatePosition;
        for ( const RidePlacement& placement : _listPlacement )
        {
            minimum = float3::min( minimum, float3::min( placement._position, placement._ride._entrance ) );
            maximum = float3::max( maximum, float3::max( placement._position, placement._ride._entrance ) );
        }
        const float32 margin = Internal::kWalkGridMargin + _settings._wanderRadius;
        const float3  origin{ minimum._x - margin, _settings._gatePosition._y, minimum._z - margin };
        const int32   width  = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( ( maximum._x + margin - origin._x ) / _walkCellSize ) );
        const int32   height = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( ( maximum._z + margin - origin._z ) / _walkCellSize ) );
        if ( _walkGrid.initialize( width, height, _walkCellSize, origin ) == false )
            return false; // 까닭은 격자가 남겼다
        for ( const RidePlacement& placement : _listPlacement )
        {
            if ( placement._layoutID.empty() == false )
                continue; // 코스터 레일은 머리 위를 지난다 — 막는 것은 평지 놀이기구의 땅이다(아직 짓지 않은 땅도)
            const float32 half  = MathUtil::max( placement._size._x, placement._size._z ) * 0.5f + _walkClearance;
            const int2    first = _walkGrid.computeCell( placement._position - float3{ half, 0.0f, half } );
            const int2    last  = _walkGrid.computeCell( placement._position + float3{ half, 0.0f, half } );
            _walkGrid.setAreaCost( first._x, first._y, last._x, last._y, kNavBlockedCost );
        }
        const GameObjectManager* const pManager = findManager();
        for ( const GameObjectHandle blocker : _listWalkBlocker )
        {
            const GameObject* const         pObject     = findGameObject( blocker );
            const RigidBodyComponent* const pBody       = pObject != nullptr ? pObject->getComponent<RigidBodyComponent>() : nullptr;
            const bool                      bStaticBody = pBody != nullptr && pBody->getBodyType() == PhysicsBodyType::Static;
            if ( pManager == nullptr || bStaticBody == false )
            {
                SW_LOG_ERROR_ID( "ParkGameMode.WalkBlockerNoBody", "[Park] walk blocker '%#' has no static rigid body - its size is the body's shape, the park cannot open", pObject != nullptr ? pObject->getName().c_str() : "?" );
                return false;
            }
            (void)NavGridObstacle::blockBody( _walkGrid, pManager->getWorldOrigin(), *pBody, _walkClearance ); // 막은 칸 수는 쓰지 않는다
        }
        return true;
    }

    void ParkGameModeComponent::findGuestRoute( const float3& from, const float3& to, vector<float3>& outListPoint ) const
    {
        GridPathfinder pathfinder; // 놀이기구를 세울 때 한 번 부른다
        ThemeParkSimulation::findWalkRoute( _walkGrid, pathfinder, from, to, outListPoint );
    }

    void ParkGameModeComponent::bindSharedLand( ThemeParkSimulation& simulation ) const
    {
        // 월드 상태는 씬에 하나라 하위 레벨로 얹히는 공원 씬은 자기 상태를 두지 않는다 — 바탕 씬이 연 상태의 땅을 빌린다(땅이 없으면 단독으로 돈다).
        GameStateComponent* const pState = GameStateComponent::findOpen( findManager() );
        if ( pState != nullptr && pState->getLand().isInitialized() )
            simulation.claimLand( pState->getLand() );
    }

    bool ParkGameModeComponent::startGame()
    {
        // 배치는 공유 캐시의 한 벌이다. 코스터 레이아웃은 배치가 같은 팩에서 받아 쥔 그 한 벌을 쓴다 — 게임 모드가 코스터 경로를 따로 적지 않는다(기준 하나).
        // 배치 · 규칙은 열 때 값으로 옮겨 쥔다 — 연 공원은 다시 읽힌 배치를 따라가지 않는다(다음 판이 쓴다).
        shared_ptr<const ParkLayout> pLayout;
        if ( acquireRequiredSnapshot( _parkDataPath.isSet() ? string_view{ _parkDataPath.get() } : string_view{}, pLayout ) == false )
            return false;
        const ParkLayout& layout = *pLayout;
        _pLayoutCatalog          = layout.getCoasterLayouts().snapshot();
        _settings                = layout.getRules(); // 공원 규칙은 배치 데이터의 <Rules> 다(감사 K-4)
        _settings._entryFee      = layout.getEntryFee();
        if ( placeLayout( layout ) == false || rebuildWalkGrid() == false )
            return false;
        _wallet.clear();
        _startingCash = layout.getStartingCash();
        _wallet.add( _settings._currency, _startingCash );
        if ( _simulation.initialize( _settings, _wallet, _walkGrid ) == false )
            return false;              // 까닭은 시뮬레이션이 남겼다 — 틀린 규칙으로 공원을 열지 않는다
        bindSharedLand( _simulation ); // 놀이기구를 짓기 전에 빌린다 — 지은 뒤에 빌리면 이미 선 놀이기구는 땅을 얻지 않는다
        _listCoaster.clear();

        // 처음 공원에는 가장 싼 평지 놀이기구 하나와 가장 싼 코스터 하나를 둔다.
        const optional<int32> cheapestFlat    = findCheapestPending( []( const RidePlacement& placement )
        { return placement._layoutID.empty() && placement._ride._bExhibit == SW_FALSE; } );
        const optional<int32> cheapestCoaster = findCheapestPending( []( const RidePlacement& placement )
        { return placement._layoutID.empty() == false; } );
        if ( cheapestFlat.has_value() )
            (void)buildPlacement( *cheapestFlat );
        if ( cheapestCoaster.has_value() )
            (void)buildPlacement( *cheapestCoaster );
        _autoBuildTimer.start( _autoBuildInterval ); // 첫 자동 건설도 한 간격 뒤다
        ++_parkRevision;
        startStatusLog( _statusLogInterval );
        return true;
    }

    bool ParkGameModeComponent::buildPlacement( int32 placementIndex )
    {
        RidePlacement* const pPlacement = VectorUtil::findAt( _listPlacement, placementIndex );
        if ( pPlacement == nullptr )
            return false;
        RidePlacement& placement = *pPlacement;
        if ( placement._rideIndex >= 0 )
            return false;
        if ( _wallet.canAfford( _settings._currency, placement._buildCost ) == false )
        {
            SW_LOG_INFO_ID( "ParkGameMode.NotEnoughCashNeeded", "[Park] not enough cash for %# ($%# needed, $%# in the bank)", placement._ride._name.c_str(), placement._buildCost, _wallet.getBalance( _settings._currency ) );
            getSoundQueue().queueEvent( _blockedSound );
            return false;
        }

        ParkRide                 ride = placement._ride;
        unique_ptr<CoasterState> pCoaster;
        if ( placement._layoutID.empty() == false )
        {
            // 코스터는 건설하고 테스트 운행으로 평가를 받는다. 못 돌면(언덕을 못 넘는다) 건설하지 않는다.
            const CoasterLayoutDef* pLayout = _pLayoutCatalog->find( placement._layoutID );
            pCoaster                        = createCoaster( placementIndex );
            if ( pLayout == nullptr || pCoaster == nullptr )
                return false;
            const CoasterRideStats stats = CoasterRideStats::analyze( *pCoaster->_pTrack, _pLayoutCatalog->getPhysics() );
            if ( stats._bCompleted == SW_FALSE )
            {
                SW_LOG_WARNING_ID( "ParkGameMode.FailedTestRunStalled", "[Park] %# failed its test run (stalled) - not built", pLayout->_name.c_str() );
                return false;
            }
            ride = ThemeParkSimulation::makeRideFromCoaster( placement._layoutID, pLayout->_name, stats, placement._ride._capacity, placement._loadTime );
            // 줄 입구는 스테이션 중앙 옆(바깥쪽)이다.
            const CoasterTrackFrame stationFrame = pCoaster->_pTrack->sample( ParkGameModeComponentInternal::kStationCenterDistance );
            ride._entrance                       = stationFrame._position - stationFrame._right * ParkGameModeComponentInternal::kEntranceSideDistance;
            ride._entrance._y                    = placement._position._y;
            ride._runningCostPerMinute           = _settings._coasterBaseRunningCost + static_cast<int32>( stats._length / _settings._coasterTrackPerRunningCost );
            SW_LOG_INFO_ID( "ParkGameMode.TestRunMLap", "[Park] test run of %#: %# m, %# s lap, top speed %# m/s, %# inversions, airtime %# s -> excitement %# · intensity %# · nausea %#",
                            pLayout->_name.c_str(), static_cast<int32>( stats._length ), static_cast<int32>( stats._lapTime ), static_cast<int32>( stats._maxSpeed ),
                            stats._inversionCount, stats._airtime, stats._excitement, stats._intensity, stats._nausea );
        }

        const int32 rideIndex = placement._ride._bExhibit != SW_FALSE ? _simulation.buildExhibit( ride, placement._exhibit, placement._buildCost )
                                                                      : _simulation.buildRide( ride, placement._buildCost );
        if ( rideIndex < 0 )
            return false;
        placement._rideIndex = rideIndex;
        placement._ride      = ride;
        if ( pCoaster != nullptr )
            _listCoaster.push_back( std::move( pCoaster ) );
        SW_LOG_INFO_ID( "ParkGameMode.BuiltTicketLeft", "[Park] built %# for $%# - ticket $%#, $%# left", ride._name.c_str(), placement._buildCost, ride._price, _wallet.getBalance( _settings._currency ) );
        getSoundQueue().queueEvent( _builtSound );
        return true;
    }

    unique_ptr<ParkGameModeComponent::CoasterState> ParkGameModeComponent::createCoaster( int32 placementIndex ) const
    {
        const RidePlacement* const pPlacement = VectorUtil::findAt( _listPlacement, placementIndex );
        if ( pPlacement == nullptr )
            return nullptr;
        const RidePlacement&    placement = *pPlacement;
        const CoasterLayoutDef* pLayout   = _pLayoutCatalog->find( placement._layoutID );
        if ( pLayout == nullptr )
            return nullptr;
        unique_ptr<CoasterState> pCoaster = make_unique<CoasterState>();
        pCoaster->_pTrack                 = make_unique<CoasterTrack>( pLayout->makeTrack( placement._position, placement._heading ) );
        pCoaster->_placementIndex         = placementIndex;
        // 물리는 규칙 자산(`*.coasters.xml` 의 `<Physics>` · `<Rating>`)
        if ( pCoaster->_train.initialize( pCoaster->_pTrack.get(), _pLayoutCatalog->getPhysics(), 0.0f ) == false )
            return nullptr;
        return pCoaster;
    }

    // ------------------------------------------------------------------------------
    // 상태 쓰기 · 복원하기(핫 리로드 · 세이브)
    // ------------------------------------------------------------------------------
    void ParkGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( ParkGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        if ( io.valueInitialized( _simulation, [this]( ThemeParkSimulation& simulation )
        {
            if ( simulation.initialize( _settings, _wallet, _walkGrid ) == false )
                return false;
            bindSharedLand( simulation ); // 읽은 놀이기구의 영역은 땅 쪽 상태가 이미 칠해 두었다
            return true;
        } ) == false )
            return;
        uint32 placementCount = static_cast<uint32>( _listPlacement.size() );
        io.count( sizeof( int32 ), placementCount );
        // 배치 데이터가 바뀌었으면 건설한 것을 맞출 수 없다.
        if ( io.validate( placementCount == _listPlacement.size() ) == false )
            return;
        const int32 rideCount = static_cast<int32>( _simulation.getRides().size() );
        for ( RidePlacement& placement : _listPlacement )
        {
            io.value( placement._rideIndex );
            if ( io.validate( constant::invalid_index::kInt32 <= placement._rideIndex && placement._rideIndex < rideCount ) == false )
                return;
            if ( io.isReading() && placement._rideIndex >= 0 )
                placement._ride = _simulation.getRides()[static_cast<size_t>( placement._rideIndex )];
        }
        uint32 coasterCount = static_cast<uint32>( _listCoaster.size() );
        io.count( sizeof( int32 ) + sizeof( float32 ) * 2, coasterCount );
        if ( io.isOk() == false )
            return;
        vector<unique_ptr<CoasterState>> listCoaster;
        for ( uint32 coasterIndex = 0; coasterIndex < coasterCount; ++coasterIndex )
        {
            int32   placementIndex = io.isWriting() ? _listCoaster[coasterIndex]->_placementIndex : int32{ constant::invalid_index::kInt32 };
            float32 distance       = io.isWriting() ? _listCoaster[coasterIndex]->_train.getDistance() : 0.0f;
            float32 speed          = io.isWriting() ? _listCoaster[coasterIndex]->_train.getSpeed() : 0.0f;
            io.value( placementIndex );
            io.value( distance );
            io.value( speed );
            if ( io.isWriting() )
                continue;
            unique_ptr<CoasterState> pCoaster = io.isOk() ? createCoaster( placementIndex ) : nullptr;
            if ( io.validate( pCoaster != nullptr ) == false )
                return;
            // NaN · 큰 값은 감기 · 바퀴 수 계산을 망친다. 감아서 받아 주지 않고 거절한다.
            const float32 length   = pCoaster->_train.getTrack()->getLength();
            const bool    bOnTrack = 0.0f <= distance && distance <= length;
            if ( io.validate( bOnTrack && MathUtil::abs( speed ) <= CoasterTrain::kMaxSavedSpeed ) == false )
                return;
            pCoaster->_train.setDistance( distance );
            pCoaster->_train.setSpeed( speed );
            listCoaster.push_back( std::move( pCoaster ) );
        }
        io.end(); // 금고 · 자동 건설 시계는 상태 칸이다(`GameModeComponent::serializeState`)
        if ( io.isWriting() || io.isOk() == false )
            return;
        _listCoaster = std::move( listCoaster );
        ++_parkRevision;
    }

    bool ParkGameModeComponent::buildCheapestRemaining()
    {
        const optional<int32> cheapest = findCheapestPending( []( const RidePlacement& )
        { return true; } );
        if ( cheapest.has_value() == false )
            return false;
        if ( _wallet.canAfford( _settings._currency, _listPlacement[static_cast<size_t>( *cheapest )]._buildCost ) == false )
            return false;
        return buildPlacement( *cheapest );
    }

    void ParkGameModeComponent::logStatus() const
    {
        SW_LOG_INFO_ID( "ParkGameMode.MinCashGuestsVisited", "[Park] %# min · cash $%# · guests %# (visited %#) · happiness %#%% · rating %# · rides %# · entry $%#",
                        static_cast<int32>( _simulation.getElapsed().count() / static_cast<float32>( constant::time::kSecondsPerMinute ) ), _wallet.getBalance( _settings._currency ), _simulation.getGuestCount(),
                        _simulation.getTotalVisitorCount(), static_cast<int32>( _simulation.getAverageHappiness() * constant::ratio::kPercent<float32> ), _simulation.getParkRating(),
                        static_cast<uint32>( _simulation.getRides().size() ), _simulation.getSettings()._entryFee );
        for ( [[maybe_unused]] const ParkRide& ride : _simulation.getRides() )
        {
            SW_LOG_INFO_ID( "ParkGameMode.QueueRidersTotalIncome", "[Park]   %# - %# · queue %# · riders %# · total %# · income $%# · ticket $%#", ride._name.c_str(), ride._bOpen != SW_FALSE ? "open" : "closed",
                            static_cast<uint32>( ride._listQueue.size() ), static_cast<uint32>( ride._listRider.size() ), ride._totalRiders, ride._totalIncome, ride._price );
        }
    }
} // namespace sw
