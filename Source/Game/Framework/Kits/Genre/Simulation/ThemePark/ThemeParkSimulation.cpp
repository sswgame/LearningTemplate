#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrain.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ISchedulePathing.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>
#include <limits>

namespace sw
{
    namespace
    {
        struct ThemeParkSimulationInternal
        {
            static constexpr float32 kMinDivisor         = 1.0e-3f; ///< 걷는 시간 · 줄 방향 길이를 나눌 때 0 나누기를 막는 하한
            static constexpr int32   kWanderSearchRadius = 8;       ///< 둘러볼 자리가 막혔으면 이 칸 수 안의 걸을 칸을 찾는다
            static constexpr float32 kStartHappiness     = 0.7f;    ///< 들어온 손님의 기분(0..1)

            /**
             * @brief 줄 또는 탑승자 목록 하나가 손님과 맞는지 봅니다. 모든 id 는 그 놀이기구를 고른 손님이고, 그 상태이며, 다른 목록에 또 있지 않아야 합니다.
             * @details 손님은 id 오름차순이다(`findGuest` 가 이분 탐색을 쓴다). @p inoutListListed 는 손님마다 목록에 있는지를 쌓는다.
             */
            /** @brief id 가 @p guestID 이상인 첫 손님입니다. 손님은 id 오름차순이다. */
            template <typename TList>
            [[nodiscard]] static auto lowerBoundGuest( TList& listGuest, uint32 guestID )
            {
                return VectorUtil::lowerBoundBy<&ParkGuest::_id>( listGuest, guestID );
            }

            [[nodiscard]] static bool isGuestListValid( const vector<uint32>& listGuestID, const vector<ParkGuest>& listGuest, int32 rideIndex, ParkGuestState state, vector<uint8>& inoutListListed )
            {
                for ( const uint32 guestID : listGuestID )
                {
                    const auto guestIter    = lowerBoundGuest( listGuest, guestID );
                    const bool bGuestFound  = guestIter != listGuest.end() && guestIter->_id == guestID;
                    const bool bListedRight = bGuestFound && guestIter->_state == state && guestIter->_targetRideIndex == rideIndex;
                    if ( bListedRight == false )
                        return false;
                    uint8& bListed = inoutListListed[static_cast<size_t>( guestIter - listGuest.begin() )];
                    if ( bListed != SW_FALSE )
                        return false;
                    bListed = SW_TRUE;
                }
                return true;
            }

            /**
             * @brief 읽은 놀이기구와 손님이 서로 맞는지 봅니다. 줄 선 손님은 놀이기구를 직접 찌른다(`updateGuests`) — 목표 없이 줄 선 손님은 범위 밖을 읽는다.
             */
            [[nodiscard]] static bool isEveryLinkValid( const vector<ParkRide>& listRide, const vector<ParkGuest>& listGuest, uint32 nextGuestID )
            {
                uint32 previousID = 0;
                for ( const ParkGuest& guest : listGuest )
                {
                    if ( guest._id <= previousID || nextGuestID <= guest._id )
                        return false;
                    previousID = guest._id;
                }
                vector<uint8> listListed( listGuest.size(), SW_FALSE );
                for ( size_t rideIndex = 0; rideIndex < listRide.size(); ++rideIndex )
                {
                    const ParkRide& ride        = listRide[rideIndex];
                    const bool      bListsValid = isGuestListValid( ride._listQueue, listGuest, static_cast<int32>( rideIndex ), ParkGuestState::Queuing, listListed ) &&
                                                  isGuestListValid( ride._listRider, listGuest, static_cast<int32>( rideIndex ), ParkGuestState::Riding, listListed );
                    if ( bListsValid == false )
                        return false;
                }
                for ( size_t guestIndex = 0; guestIndex < listGuest.size(); ++guestIndex )
                {
                    const bool bNeedsList = listGuest[guestIndex]._state == ParkGuestState::Queuing || listGuest[guestIndex]._state == ParkGuestState::Riding;
                    if ( bNeedsList && listListed[guestIndex] == SW_FALSE )
                        return false;
                }
                return true;
            }

            /** @brief 손님 수치 표입니다. 기분은 저절로 바뀌지 않고, 멀미는 0 에서 시작해 가라앉으며, 기력은 가득 차서 시작해 줄어듭니다. */
            [[nodiscard]] static bool tryMakeNeedCatalog( const ThemeParkRules& rules, NeedCatalog& outCatalog )
            {
                NeedDef happiness{};
                happiness._id         = ParkGuest::getHappinessName();
                happiness._max        = 1.0f;
                happiness._startRatio = kStartHappiness;
                NeedDef nausea{};
                nausea._id         = ParkGuest::getNauseaName();
                nausea._max        = 1.0f;
                nausea._startRatio = 0.0f;
                nausea._rate       = -rules._nauseaRecoveryPerSecond;
                NeedDef energy{};
                energy._id   = ParkGuest::getEnergyName();
                energy._max  = 1.0f;
                energy._rate = -rules._energyDrainPerSecond;
                return outCatalog.addNeed( happiness ) && outCatalog.addNeed( nausea ) && outCatalog.addNeed( energy );
            }
        };
    } // namespace

    ThemeParkSimulation::ThemeParkSimulation()
        : _settings{}
        , _needCatalog{}
        , _arrival{}
        , _pWallet{ nullptr }
        , _pLand{ nullptr }
        , _pWalkGrid{ nullptr }
        , _pathfinder{}
        , _landOwner{ LandRegistry::kNoOwner }
    {
    }

    bool ThemeParkSimulation::initialize( const ThemeParkRules& settings, Wallet& wallet, const NavGrid& walkGrid )
    {
        if ( ConfigRangeUtil::validateRanges( settings, "ThemeParkSimulation" ) == false )
            return false;
        const bool bPairsOk = settings._guestCashMin <= settings._guestCashMax && settings._guestMaxIntensityMin <= settings._guestMaxIntensityMax &&
                              settings._guestNauseaToleranceMin <= settings._guestNauseaToleranceMax;
        if ( bPairsOk == false )
        {
            SW_LOG_ERROR_ID( "ThemePark.RefusedSettings", "ThemeParkSimulation: refused settings - a minimum is above its maximum (guest cash, intensity or nausea tolerance)" );
            return false;
        }
        NeedCatalog needCatalog;
        if ( ThemeParkSimulationInternal::tryMakeNeedCatalog( settings, needCatalog ) == false )
            return false;
        _needCatalog = std::move( needCatalog );
        _settings    = settings;
        _pWallet     = &wallet;
        _pWalkGrid   = &walkGrid;
        _listRide.clear();
        _listGuest.clear();
        _listStaff.clear();
        _listLitter.clear();
        _listExhibit.clear();
        _accidentPenalty     = 0.0f;
        _litterCleaned       = 0;
        _accidentCount       = 0;
        _escapeCount         = 0;
        _birthCount          = 0;
        _mechanicRepairCount = 0;
        _arrival.reset();
        _runningCost.reset();
        _stepCount = ParkStepCount{};
        _stepTimer = FixedStepTimer( settings._fixedStep, settings._maxFrameTime );
        _guestIDAllocator.restore( 1 );
        _totalVisitorCount = 0;
        _random.setSeed( settings._randomSeed );
        updateParkRating();
        return true;
    }

    void ThemeParkSimulation::update( GameSeconds frameTime )
    {
        for ( const StepSeconds stepTime : _stepTimer.consume( frameTime ) )
        {
            stepFixed( stepTime );
        }
    }

    void ThemeParkSimulation::claimLand( LandRegistry& land )
    {
        _pLand     = &land;
        _landOwner = land.registerOwner( hashed_string( "ThemePark" ) );
    }

    int32 ThemeParkSimulation::buildRide( const ParkRide& ride, int32 buildCost )
    {
        const bool bClaimLand = _pLand != nullptr && _landOwner != LandRegistry::kNoOwner && ride._footprintSize._x > 0.0f && ride._footprintSize._z > 0.0f;
        if ( bClaimLand && _pLand->claimWorldRect( _landOwner, AbsolutePosition{ ride._footprintCenter }, ride._footprintSize, LandTraversal::Blocking ) == false )
            return constant::invalid_index::kInt32;
        if ( _pWallet->trySpend( _settings._currency, MathUtil::max( 0, buildCost ) ) == false )
        {
            if ( bClaimLand )
                _pLand->releaseWorldRect( _landOwner, AbsolutePosition{ ride._footprintCenter }, ride._footprintSize );
            return constant::invalid_index::kInt32;
        }
        ParkRide built = ride;
        built._listQueue.clear();
        built._listQueuePoint.clear();
        built._queueLength = 0.0f;
        built._listRider.clear();
        built._cycleTimer.clear();
        built._totalRiders = 0;
        built._totalIncome = 0;
        built._repairTimer.clear();
        built._breakdownCount   = 0;
        built._sinceInspection  = 0.0f;
        built._bMechanicArrived = SW_FALSE;
        built._bExhibit         = SW_FALSE; // 우리는 `buildExhibit` 만 켠다
        built._bAnimalLoose     = SW_FALSE;
        built._capacity         = MathUtil::max( 1, built._capacity );
        built._cycleTime        = MathUtil::max( Duration::fromSeconds( 1 ), built._cycleTime );
        _listRide.push_back( built );
        updateParkRating();
        return static_cast<int32>( _listRide.size() ) - 1;
    }

    void ThemeParkSimulation::setRideOpen( int32 rideIndex, bool bOpen )
    {
        ParkRide* const pRide = VectorUtil::findAt( _listRide, rideIndex );
        if ( pRide == nullptr )
            return;
        ParkRide& ride = *pRide;
        ride._bOpen    = bOpen ? SW_TRUE : SW_FALSE;
        // 닫으면 줄이 흩어진다(타고 있는 손님은 이번 바퀴를 마저 돈다).
        if ( bOpen == false )
            scatterQueue( ride );
    }

    void ThemeParkSimulation::setRidePrice( int32 rideIndex, int32 price )
    {
        ParkRide* const pRide = VectorUtil::findAt( _listRide, rideIndex );
        if ( pRide != nullptr )
            pRide->_price = MathUtil::max( 0, price );
    }

    bool ThemeParkSimulation::admitGuest( int32 cash, float32 minIntensity, float32 maxIntensity, float32 nauseaTolerance )
    {
        if ( static_cast<int32>( getGuestCount() ) >= _settings._maxGuests || cash < _settings._entryFee )
            return false;

        ParkGuest guest;
        guest._id              = _guestIDAllocator.allocate();
        guest._position        = _settings._gatePosition;
        guest._walkFrom        = guest._position;
        guest._walkTo          = guest._position;
        guest._cash            = cash - _settings._entryFee;
        guest._minIntensity    = minIntensity;
        guest._maxIntensity    = MathUtil::max( minIntensity, maxIntensity );
        guest._nauseaTolerance = nauseaTolerance;
        guest._state           = ParkGuestState::Walking;
        guest._walkTimer.clear(); // 다음 갱신에 바로 고른다
        guest._needs.reset( _needCatalog );
        _pWallet->add( _settings._currency, _settings._entryFee );
        ++_totalVisitorCount;
        _listGuest.push_back( guest );
        return true;
    }

    ParkRide ThemeParkSimulation::makeRideFromCoaster( const hashed_string& id, const string& name, const CoasterRideStats& stats, int32 capacity, Duration loadTimeSeconds )
    {
        ParkRide ride;
        ride._id         = id;
        ride._name       = name;
        ride._excitement = stats._excitement;
        ride._intensity  = stats._intensity;
        ride._nausea     = stats._nausea;
        ride._cycleTime  = MathUtil::max( Duration::fromSeconds( 1 ), Duration::fromSeconds( stats._lapTime ) + loadTimeSeconds );
        ride._capacity   = MathUtil::max( 1, capacity );
        // 시작 값은 가치만큼 받는다(게임이 바꾼다).
        ride._price = MathUtil::roundToInt<int32>( computeRideValue( ride ) );
        return ride;
    }

    float32 ThemeParkSimulation::computeRideValue( const ParkRide& ride )
    {
        return ride._excitement * 2.0f;
    }

    uint32 ThemeParkSimulation::getGuestCount() const
    {
        const int32 leftCount = VectorUtil::countBy<&ParkGuest::_state>( _listGuest, ParkGuestState::Left );
        return static_cast<uint32>( _listGuest.size() ) - static_cast<uint32>( leftCount );
    }

    float32 ThemeParkSimulation::getAverageHappiness() const
    {
        float32 total      = 0.0f;
        uint32  guestCount = 0;
        for ( const ParkGuest& guest : _listGuest )
        {
            if ( guest._state == ParkGuestState::Left )
                continue;
            total += guest.getHappiness();
            ++guestCount;
        }
        return guestCount > 0 ? total / static_cast<float32>( guestCount ) : 0.0f;
    }

    uint32 ThemeParkSimulation::countGuestsThinking( ParkGuestThought thought ) const
    {
        uint32 thinkingCount = 0;
        for ( const ParkGuest& guest : _listGuest )
        {
            if ( guest._state != ParkGuestState::Left && guest._thought == thought )
                ++thinkingCount;
        }
        return thinkingCount;
    }

    // ------------------------------------------------------------------------------
    // 한 간격
    // ------------------------------------------------------------------------------
    void ThemeParkSimulation::stepFixed( StepSeconds step )
    {
        const float32 deltaTime = step.count();
        _stepCount.advance();
        spawnGuests( deltaTime );
        runRides( step );
        updateGuests( deltaTime );
        updateStaff( deltaTime );
        updateExhibits( deltaTime );
        _accidentPenalty = MathUtil::max( 0.0f, _accidentPenalty - _settings._accidentPenaltyRecovery * deltaTime );

        // 운영비는 열린 놀이기구와 직원마다 분당 나간다.
        float32 costPerSecond = static_cast<float32>( _listStaff.size() ) * static_cast<float32>( _settings._staffWagePerMinute ) / static_cast<float32>( constant::time::kSecondsPerMinute );
        for ( const ParkRide& ride : _listRide )
        {
            if ( ride._bOpen == SW_TRUE )
                costPerSecond += static_cast<float32>( ride._runningCostPerMinute ) / static_cast<float32>( constant::time::kSecondsPerMinute );
        }
        _runningCost.add( costPerSecond * deltaTime );
        const int32 runningCost = _runningCost.takeWhole();
        _pWallet->charge( _settings._currency, runningCost );

        // 떠난 손님을 지운다(놀이기구의 줄과 탑승자에는 남아 있지 않다. 떠나기 전에 뺐다). 한 번에 당겨 담아 순서(id 오름차순)를 지킨다.
        // 손님마다 `erase` 하면 뒤를 매번 옮기게 된다.
        VectorUtil::removeIf( _listGuest, []( const ParkGuest& guest )
        { return guest._state == ParkGuestState::Left; } );
        updateParkRating();
    }

    void ThemeParkSimulation::spawnGuests( float32 deltaTime )
    {
        const float32 feeFactor    = MathUtil::max( 0.0f, 1.0f - static_cast<float32>( _settings._entryFee ) / _settings._noArrivalEntryFee );
        const float32 ratingFactor = _settings._arrivalBaseFactor + static_cast<float32>( _parkRating ) / _settings._arrivalRatingScale;
        const float32 rideFactor   = _listRide.empty() ? _settings._noRideArrivalFactor : 1.0f;
        _arrival.add( _settings._guestArrivalPerMinute / static_cast<float32>( constant::time::kSecondsPerMinute ) * ratingFactor * feeFactor * rideFactor * deltaTime );
        while ( _arrival.takeOne() )
        {
            const int32   cash            = _settings._guestCashMin + static_cast<int32>( nextRandom() * static_cast<float32>( _settings._guestCashMax - _settings._guestCashMin ) );
            const float32 minIntensity    = nextRandom() * _settings._guestMinIntensityMax;
            const float32 maxIntensity    = _random.nextRange( _settings._guestMaxIntensityMin, _settings._guestMaxIntensityMax );
            const float32 nauseaTolerance = _random.nextRange( _settings._guestNauseaToleranceMin, _settings._guestNauseaToleranceMax );
            if ( admitGuest( cash, minIntensity, maxIntensity, nauseaTolerance ) == false )
                break; // 꽉 찼거나 입장료를 못 낸다. 이번에는 그만 들인다
        }
    }

    void ThemeParkSimulation::runRides( StepSeconds step )
    {
        for ( size_t rideIndex = 0; rideIndex < _listRide.size(); ++rideIndex )
        {
            ParkRide& ride = _listRide[rideIndex];
            ride._sinceInspection += step.count();
            if ( ride._repairTimer.update( step ) )
                ride._sinceInspection = 0.0f; // 정비공이 오지 않은 수리도 점검이다 — 고친 직후 사고 판정에 걸리지 않는다
            if ( ride.isBroken() == false )
                ride._bMechanicArrived = SW_FALSE;

            // 1) 도는 중이면 시간을 흘리고, 다 돌면 내린다.
            if ( ride._listRider.empty() == false )
            {
                ride._cycleTimer.update( step );
                if ( ride._cycleTimer.isActive() )
                    continue;

                const vector<uint32> listRider = ride._listRider;
                ride._listRider.clear();
                for ( const uint32 guestID : listRider )
                {
                    ParkGuest* pGuest = findGuest( guestID );
                    if ( pGuest == nullptr )
                        continue;
                    float32 fun      = _settings._rideFunBase + ride._excitement * _settings._rideFunPerExcitement;
                    pGuest->_thought = ride._excitement >= _settings._greatRideExcitement ? ParkGuestThought::GreatRide : ParkGuestThought::None;
                    if ( ride._bExhibit == SW_FALSE && ride._intensity < pGuest->_minIntensity )
                    {
                        fun *= _settings._tameRideFunScale;
                        pGuest->_thought = ParkGuestThought::TooTame;
                    }
                    (void)pGuest->_needs.addValue( _needCatalog, ParkGuest::getNauseaName(), ride._nausea * _settings._nauseaPerRating );
                    if ( pGuest->getNausea() > pGuest->_nauseaTolerance )
                    {
                        fun -= _settings._sickFunPenalty;
                        pGuest->_thought = ParkGuestThought::Sick;
                    }
                    (void)pGuest->_needs.addValue( _needCatalog, ParkGuest::getHappinessName(), fun );
                    (void)pGuest->_needs.addValue( _needCatalog, ParkGuest::getEnergyName(), -_settings._rideEnergyCost );
                    ++pGuest->_rideCount;
                    pGuest->_position = ride._entrance;
                    pGuest->_state    = ParkGuestState::Walking;
                    // 확률이 0 인 공원은 난수를 뽑지 않아 손님 흐름이 그대로다.
                    if ( _settings._litterChance > 0.0f )
                    {
                        const bool bDropLitter = pGuest->_thought == ParkGuestThought::Sick || nextRandom() < _settings._litterChance;
                        if ( bDropLitter )
                            dropLitter( ride._entrance );
                    }
                    chooseNextRide( *pGuest );
                }
                ride._totalRiders += static_cast<uint32>( listRider.size() );
                const bool bCanBreakDown = ride._bExhibit == SW_FALSE && _settings._rideBreakdownChance > 0.0f;
                if ( bCanBreakDown && nextRandom() < _settings._rideBreakdownChance )
                {
                    ride._repairTimer.start( _settings._rideRepairTime );
                    ++ride._breakdownCount;
                    _pWallet->charge( _settings._currency, _settings._rideRepairCost );
                }
            }

            // 2) 쉬고 있으면 줄 앞에서 정원만큼 태운다. 정비 중이면 줄은 기다린다(참을성이 다하면 스스로 떠난다).
            if ( ride.isStopped() || ride._listQueue.empty() )
                continue;
            const size_t         boardCount = MathUtil::min( ride._listQueue.size(), static_cast<size_t>( ride._capacity ) );
            const vector<uint32> listBoarding( ride._listQueue.begin(), ride._listQueue.begin() + static_cast<ptrdiff_t>( boardCount ) );
            ride._listQueue.erase( ride._listQueue.begin(), ride._listQueue.begin() + static_cast<ptrdiff_t>( boardCount ) );
            for ( const uint32 guestID : listBoarding )
            {
                ParkGuest* pGuest = findGuest( guestID );
                if ( pGuest == nullptr )
                    continue;
                if ( pGuest->_cash < ride._price )
                {
                    pGuest->_targetRideIndex = constant::invalid_index::kInt32; // 이미 줄에서 뺐다
                    sendHome( *pGuest, ParkGuestThought::OutOfCash );
                    continue;
                }
                pGuest->_cash -= ride._price;
                _pWallet->add( _settings._currency, ride._price );
                ride._totalIncome += ride._price;
                pGuest->_state    = ParkGuestState::Riding;
                pGuest->_position = ride._entrance;
                ride._listRider.push_back( guestID );
            }
            if ( ride._listRider.empty() )
                continue;
            const float32 inspectionInterval = _settings._inspectionInterval.toSecondsFloat32();
            const bool    bInspected         = ride._bExhibit == SW_FALSE && inspectionInterval > 0.0f;
            const bool    bOverdue           = bInspected && ride._sinceInspection > inspectionInterval;
            const bool    bAccidentRoll      = bOverdue && _settings._accidentChance > 0.0f;
            if ( bAccidentRoll && nextRandom() < _settings._accidentChance )
                crashRide( ride );
            else
                ride._cycleTimer.start( ride._cycleTime );
        }
    }

    void ThemeParkSimulation::updateGuests( float32 deltaTime )
    {
        const NeedEnvironment environment{};
        for ( ParkGuest& guest : _listGuest )
        {
            if ( guest._state == ParkGuestState::Left )
                continue;
            guest._needs.advance( _needCatalog, deltaTime, environment ); // 멀미가 가라앉고 기력이 준다

            switch ( guest._state )
            {
                case ParkGuestState::Walking:
                case ParkGuestState::Leaving:
                {
                    (void)guest._walkTimer.update( GameSeconds{ deltaTime } ); // 도착은 아래 isActive 로 본다
                    const float32 progress = 1.0f - guest._walkTimer.getRemaining() / MathUtil::max( ThemeParkSimulationInternal::kMinDivisor, guest._walkDuration.toSecondsFloat32() );
                    guest._position        = float3::lerpDelta( guest._walkFrom, guest._walkTo, MathUtil::saturate( progress ) );
                    if ( guest._walkTimer.isActive() )
                        break;
                    guest._position = guest._walkTo;
                    if ( guest._listWalkPoint.empty() == false )
                    {
                        const float3 next = guest._listWalkPoint.front();
                        guest._listWalkPoint.erase( guest._listWalkPoint.begin() );
                        startWalkLeg( guest, next, Duration::fromSeconds( ThemeParkSimulationInternal::kMinDivisor ) );
                        break;
                    }
                    if ( guest._state == ParkGuestState::Leaving )
                    {
                        guest._state = ParkGuestState::Left;
                        break;
                    }
                    const bool bTargetOpen = 0 <= guest._targetRideIndex && guest._targetRideIndex < static_cast<int32>( _listRide.size() ) &&
                                             _listRide[static_cast<size_t>( guest._targetRideIndex )]._bOpen == SW_TRUE;
                    if ( bTargetOpen )
                    {
                        guest._state = ParkGuestState::Queuing;
                        guest._queueWait.start();
                        _listRide[static_cast<size_t>( guest._targetRideIndex )]._listQueue.push_back( guest._id );
                    }
                    else
                    {
                        chooseNextRide( guest );
                    }
                    break;
                }
                case ParkGuestState::Queuing:
                {
                    (void)guest._needs.addValue( _needCatalog, ParkGuest::getHappinessName(), -_settings._queueUnhappinessPerSecond * deltaTime );
                    if ( guest._queueWait.advance( deltaTime, _settings._queuePatience ) )
                    {
                        leaveQueue( guest );
                        guest._thought = ParkGuestThought::QueueTooLong;
                        (void)guest._needs.addValue( _needCatalog, ParkGuest::getHappinessName(), -_settings._queueGiveUpUnhappiness );
                        chooseNextRide( guest );
                        break;
                    }
                    break; // 줄 위치는 아래에서 놀이기구마다 줄을 한 번 훑어 정한다
                }
                case ParkGuestState::Riding:
                case ParkGuestState::Left:
                {
                    break;
                }
            }
        }
        // 손님마다 줄에서 자기 번호를 찾으면 줄 길이의 제곱이 든다. 줄을 앞에서부터 한 번 훑고 손님은 번호(정렬됨)로 찾는다.
        for ( ParkRide& ride : _listRide )
        {
            if ( ride._listQueue.empty() )
                continue;
            ensureQueueRoute( ride );
            for ( size_t lineIndex = 0; lineIndex < ride._listQueue.size(); ++lineIndex )
            {
                ParkGuest* const pGuest = findGuest( ride._listQueue[lineIndex] );
                if ( pGuest != nullptr )
                    pGuest->_position = computeQueuePosition( ride, lineIndex );
            }
        }
    }

    void ThemeParkSimulation::chooseNextRide( ParkGuest& guest )
    {
        // 떠날 때인지 판단한다. 지쳤거나, 기분이 바닥이거나, 멀미가 심하거나, 돈이 바닥이면 떠난다.
        if ( guest.getEnergy() < _settings._leaveEnergy )
        {
            sendHome( guest, ParkGuestThought::Tired );
            return;
        }
        if ( guest.getHappiness() < _settings._leaveHappiness )
        {
            sendHome( guest, guest._thought );
            return;
        }
        if ( guest.getNausea() > _settings._leaveNausea )
        {
            sendHome( guest, ParkGuestThought::Sick );
            return;
        }

        // 길의 쓰레기를 보면 기분이 상한다.
        const float32 litterRadiusSquared = _settings._litterRadius * _settings._litterRadius;
        for ( const float3& litter : _listLitter )
        {
            if ( float3::getDistanceSquared( guest._position, litter ) > litterRadiusSquared )
                continue;
            (void)guest._needs.addValue( _needCatalog, ParkGuest::getHappinessName(), -_settings._litterUnhappiness );
            guest._thought = ParkGuestThought::DirtyPaths;
            break;
        }

        const int32      previousRide = guest._targetRideIndex;
        int32            bestRide     = constant::invalid_index::kInt32;
        float32          bestScore    = std::numeric_limits<float32>::lowest();
        ParkGuestThought lastReject   = _listRide.empty() ? ParkGuestThought::NothingToRide : ParkGuestThought::None;
        for ( size_t rideIndex = 0; rideIndex < _listRide.size(); ++rideIndex )
        {
            const ParkRide& ride = _listRide[rideIndex];
            if ( ride.isStopped() )
                continue;
            if ( ride._intensity > guest._maxIntensity )
            {
                lastReject = ParkGuestThought::TooIntense;
                continue;
            }
            if ( guest.getNausea() + ride._nausea * _settings._nauseaPerRating > guest._nauseaTolerance )
            {
                lastReject = ParkGuestThought::Sick;
                continue;
            }
            if ( static_cast<float32>( ride._price ) > computeRideValue( ride ) * _settings._fairPriceValueScale + _settings._fairPriceSlack )
            {
                lastReject = ParkGuestThought::TooExpensive;
                continue;
            }
            if ( ride._price > guest._cash )
            {
                lastReject = ParkGuestThought::OutOfCash;
                continue;
            }
            const float32 expectedWait = static_cast<float32>( ride._listQueue.size() ) / static_cast<float32>( ride._capacity ) * ride._cycleTime.toSecondsFloat32();
            if ( expectedWait > _settings._queuePatience )
            {
                lastReject = ParkGuestThought::QueueTooLong;
                continue;
            }

            float32 score = ride._excitement + nextRandom() * _settings._rideChoiceJitter;
            if ( ride._bExhibit == SW_FALSE && ride._intensity < guest._minIntensity )
                score -= _settings._tameRideChoicePenalty;
            if ( static_cast<int32>( rideIndex ) == previousRide )
                score -= _settings._repeatRideChoicePenalty;
            if ( score > bestScore )
            {
                bestScore = score;
                bestRide  = static_cast<int32>( rideIndex );
            }
        }

        if ( bestRide < 0 )
        {
            // 탈 것이 없으면 기분이 조금 상하고 둘러본다.
            (void)guest._needs.addValue( _needCatalog, ParkGuest::getHappinessName(), -_settings._nothingToRideUnhappiness );
            guest._thought         = lastReject == ParkGuestThought::None ? ParkGuestThought::NothingToRide : lastReject;
            guest._targetRideIndex = constant::invalid_index::kInt32;
            if ( lastReject == ParkGuestThought::OutOfCash )
            {
                sendHome( guest, ParkGuestThought::OutOfCash );
                return;
            }
            const float32 angle  = nextRandom() * 2.0f * MathUtil::kPi;
            const float32 radius = nextRandom() * _settings._wanderRadius;
            const float3  anchor = _listRide.empty() ? _settings._gatePosition
                                                     : _listRide[static_cast<size_t>( nextRandom() * static_cast<float32>( _listRide.size() ) ) % _listRide.size()]._entrance;
            float3        spot   = anchor + float3{ MathUtil::cos( angle ) * radius, 0.0f, MathUtil::sin( angle ) * radius };
            const int2    cell   = _pWalkGrid->computeCell( spot );
            int2          open{};
            const bool    bBlocked = _pWalkGrid->isInside( cell ) && _pWalkGrid->isWalkable( cell ) == false;
            if ( bBlocked && _pWalkGrid->tryGetNearestWalkable( cell, ThemeParkSimulationInternal::kWanderSearchRadius, open ) )
                spot = _pWalkGrid->computeCellCenter( open ); // 가판 안을 둘러볼 자리로 고르지 않는다
            startWalking( guest, spot );
            return;
        }

        guest._targetRideIndex = bestRide;
        startWalking( guest, _listRide[static_cast<size_t>( bestRide )]._entrance );
    }

    void ThemeParkSimulation::findWalkRoute( const NavGrid& grid, GridPathfinder& inoutPathfinder, const float3& from, const float3& to, vector<float3>& outListPoint )
    {
        outListPoint.clear();
        const int2 fromCell = grid.computeCell( from );
        const int2 toCell   = grid.computeCell( to );
        const bool bInside  = grid.isInside( fromCell ) && grid.isInside( toCell );
        if ( bInside && grid.hasLineOfSight( fromCell, toCell ) == false )
        {
            // 일정의 격자 길과 같은 길이다 — 점 목록의 첫 점은 시작이라 뺀다.
            NavGridSchedulePathing( &grid, &inoutPathfinder, WorldPlane::XZ ).collectRoutePoints( ScheduleLocation{ from }, ScheduleLocation{ to }, outListPoint );
            outListPoint.erase( outListPoint.begin() );
        }
        if ( outListPoint.empty() )
            outListPoint.push_back( to );
    }

    void ThemeParkSimulation::startWalking( ParkGuest& guest, const float3& destination )
    {
        findWalkRoute( *_pWalkGrid, _pathfinder, guest._position, destination, guest._listWalkPoint );
        const float3 first = guest._listWalkPoint.front();
        guest._listWalkPoint.erase( guest._listWalkPoint.begin() );
        startWalkLeg( guest, first, _settings._minWalk );
        guest._state = ParkGuestState::Walking;
    }

    void ThemeParkSimulation::startWalkLeg( ParkGuest& guest, const float3& to, Duration minSeconds ) const
    {
        guest._walkFrom           = guest._position;
        guest._walkTo             = to;
        const float32 walkSeconds = MathUtil::max( minSeconds.toSecondsFloat32(), float3::getDistance( guest._position, to ) / _settings._walkSpeed ); // `_walkSpeed` 는 Min 0.01 이라 0 이 아니다
        guest._walkDuration       = Duration::fromSeconds( walkSeconds );
        guest._walkTimer.start( guest._walkDuration );
    }

    void ThemeParkSimulation::ensureQueueRoute( ParkRide& inoutRide )
    {
        if ( inoutRide._listQueuePoint.empty() == false )
            return;
        findWalkRoute( *_pWalkGrid, _pathfinder, inoutRide._entrance, _settings._gatePosition, inoutRide._listQueuePoint );
        inoutRide._listQueuePoint.insert( inoutRide._listQueuePoint.begin(), inoutRide._entrance );
        inoutRide._queueLength = ISchedulePathing::computeLength( inoutRide._listQueuePoint );
    }

    float3 ThemeParkSimulation::computeQueuePosition( const ParkRide& ride, size_t lineIndex ) const
    {
        const float32 distance = _settings._queueSpacing * static_cast<float32>( lineIndex + 1 );
        return ISchedulePathing::computePointAlong( ride._listQueuePoint, MathUtil::min( 1.0f, distance / MathUtil::max( ThemeParkSimulationInternal::kMinDivisor, ride._queueLength ) ) );
    }

    void ThemeParkSimulation::sendHome( ParkGuest& guest, ParkGuestThought thought )
    {
        if ( guest._state == ParkGuestState::Queuing )
            leaveQueue( guest );
        guest._thought         = thought;
        guest._targetRideIndex = constant::invalid_index::kInt32;
        startWalking( guest, _settings._gatePosition );
        guest._state = ParkGuestState::Leaving;
    }

    void ThemeParkSimulation::leaveQueue( ParkGuest& guest )
    {
        if ( 0 <= guest._targetRideIndex && guest._targetRideIndex < static_cast<int32>( _listRide.size() ) )
            VectorUtil::removeSingle( _listRide[static_cast<size_t>( guest._targetRideIndex )]._listQueue, guest._id );
        guest._state = ParkGuestState::Walking;
    }

    void ThemeParkSimulation::updateParkRating()
    {
        const uint32  openRideCount = static_cast<uint32>( VectorUtil::countBy<&ParkRide::_bOpen>( _listRide, SW_TRUE ) );
        const float32 rideBonus     = static_cast<float32>( MathUtil::min( openRideCount, _settings._ratedOpenRideCount ) ) * _settings._ratingPerOpenRide;
        // 걸음마다 오므로 손님 목록을 한 번만 훑는다(합은 getAverageHappiness · countGuestsThinking 과 같은 순서로 더한다).
        uint32  guestCount     = 0;
        uint32  complaintCount = 0;
        float32 totalNausea    = 0.0f;
        float32 totalHappiness = 0.0f;
        for ( const ParkGuest& guest : _listGuest )
        {
            if ( guest._state == ParkGuestState::Left )
                continue;
            ++guestCount;
            totalNausea += guest.getNausea();
            totalHappiness += guest.getHappiness();
            if ( guest._thought == ParkGuestThought::QueueTooLong )
                ++complaintCount;
        }
        float32 rating = 0.0f;
        if ( guestCount == 0 )
        {
            rating = _settings._emptyParkRating + rideBonus;
        }
        else
        {
            const float32 averageNausea = totalNausea / static_cast<float32>( guestCount );
            const float32 queueShare    = static_cast<float32>( complaintCount ) / static_cast<float32>( guestCount );
            rating                      = _settings._ratingBase + totalHappiness / static_cast<float32>( guestCount ) * _settings._ratingPerHappiness - averageNausea * _settings._ratingPerNausea +
                                          rideBonus - queueShare * _settings._ratingPerQueueComplaint;
        }
        rating -= static_cast<float32>( _listLitter.size() ) * _settings._ratingPerLitter + _accidentPenalty;
        _parkRating = static_cast<int32>( MathUtil::clamp( rating, 0.0f, static_cast<float32>( kMaxParkRating ) ) );
    }

    ParkGuest* ThemeParkSimulation::findGuest( uint32 guestID )
    {
        const auto guestIter = ThemeParkSimulationInternal::lowerBoundGuest( _listGuest, guestID );
        return ( guestIter != _listGuest.end() && guestIter->_id == guestID ) ? &*guestIter : nullptr;
    }

    // ------------------------------------------------------------------------------
    // 상태 쓰기와 읽기(핫 리로드, 세이브)
    // ------------------------------------------------------------------------------
    void ThemeParkSimulation::serializeState( StateIO& io )
    {
        // 놀이기구(남은 운행 시간 포함) · 손님 · 경과 · 평가 · 다음 손님 번호 · 누적 방문 · 운영비 누적 · 걸음 타이머 · 난수는 리플렉션 상태 칸이다(칸마다의 범위는 `PROPERTY( Min · Max )`).
        io.reflected( *this );
        io.value( _settings._entryFee ); // 리플렉션 밖 값 — 입장료(설정 칸)와 1 위로 쌓일 수 있는 도착 누적
        io.validate( 0 <= _settings._entryFee );
        io.value( _arrival._fraction );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 설정 · 칸 사이 검사만 손으로
        const int32 rideCount = static_cast<int32>( _listRide.size() );
        for ( const ParkRide& ride : _listRide )
        {
            io.validate( ride._id.empty() == false && static_cast<int32>( ride._listRider.size() ) <= ride._capacity );
        }
        for ( const ParkGuest& guest : _listGuest )
        {
            io.validate( guest._targetRideIndex < rideCount && guest._needs.isMatching( _needCatalog ) );
        }
        const uint32 guestCount = static_cast<uint32>( _listGuest.size() );
        // 운영비는 정수 부분을 걸음마다 빼 가 1 아래이다. 도착 누적은 공원이 차면 1 위로 쌓일 수 있다(`admitGuest` 가 정원에서 멈춘다).
        io.validate( 0.0f <= _arrival._fraction && _arrival._fraction <= RateAccumulator::kMaxFraction ); // 상한 밖은 `takeOne` 이 1 을 못 빼 도착 고리가 끝나지 않는다
        io.validate( 0.0f <= _runningCost._fraction && _runningCost._fraction < 1.0f );
        io.validate( guestCount <= _totalVisitorCount && static_cast<int64>( guestCount ) <= _settings._maxGuests );
        io.validate( static_cast<int64>( _listStaff.size() ) <= _settings._maxStaff && static_cast<int64>( _listLitter.size() ) <= kMaxLitter );
        for ( const ParkStaff& staff : _listStaff )
        {
            io.validate( staff._role < ParkStaffRole::Count );
        }
        // 우리 상태는 놀이기구 번호로 찌른다(`updateExhibits`) — 관람 줄과 하나씩 맞아야 한다.
        vector<uint8> listExhibitSeen( _listRide.size(), SW_FALSE );
        for ( const ParkExhibit& exhibit : _listExhibit )
        {
            const bool bLinked = VectorUtil::isValidIndex( _listRide, exhibit._rideIndex ) && _listRide[static_cast<size_t>( exhibit._rideIndex )]._bExhibit != SW_FALSE &&
                                 listExhibitSeen[static_cast<size_t>( exhibit._rideIndex )] == SW_FALSE && exhibit._animalCount <= exhibit._maxAnimals;
            io.validate( bLinked );
            if ( bLinked )
                listExhibitSeen[static_cast<size_t>( exhibit._rideIndex )] = SW_TRUE;
        }
        for ( size_t rideIndex = 0; rideIndex < _listRide.size(); ++rideIndex )
        {
            io.validate( ( _listRide[rideIndex]._bExhibit != SW_FALSE ) == ( listExhibitSeen[rideIndex] != SW_FALSE ) );
        }
        io.validate( ThemeParkSimulationInternal::isEveryLinkValid( _listRide, _listGuest, _guestIDAllocator.getNextValue() ) );
    }

} // namespace sw
