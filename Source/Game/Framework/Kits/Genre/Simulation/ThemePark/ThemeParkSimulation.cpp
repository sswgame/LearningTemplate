#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrain.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ISchedulePathing.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Reflection/ReflectTypeName.h"

#include <algorithm>
#include <limits>

namespace sw
{
    namespace
    {
        struct ThemeParkSimulationInternal
        {
            static constexpr float32 kMinDivisor            = 1.0e-3f; ///< 걷는 시간 · 줄 방향 길이를 나눌 때 0 나누기를 막는 하한
            static constexpr int32   kWanderSearchRadius    = 8;       ///< 둘러볼 자리가 막혔으면 이 칸 수 안의 걸을 칸을 찾는다
            static constexpr float32 kStartHappiness        = 0.7f;    ///< 들어온 손님의 기분(0..1)
            static constexpr float32 kArriveDistanceSquared = 1.0e-4f;
            static constexpr float32 kExcitementPerAnimal   = 0.3f;
            static constexpr float32 kMaxExcitement         = 10.0f;
            static constexpr float32 kHabitatStep           = 0.1f; ///< 우리 손보기 한 번이 옮기는 구성의 양
            static constexpr uint32  kGuestPerBlock         = 64;   ///< 손님을 모으고 더할 때 한 블록의 손님 수

            /** @brief 공원에 있는 손님의 합입니다(평가가 쓴다). */
            struct GuestTotal
            {
                float32 _nausea{ 0.0f };
                float32 _happiness{ 0.0f };
                uint32  _guestCount{ 0 };
                uint32  _complaintCount{ 0 };

                static GuestTotal add( const GuestTotal& left, const GuestTotal& right )
                {
                    return GuestTotal{ left._nausea + right._nausea, left._happiness + right._happiness, left._guestCount + right._guestCount, left._complaintCount + right._complaintCount };
                }
            };

            /** @brief id 가 @p guestID 이상인 첫 손님입니다. 손님은 id 오름차순이다. */
            template <typename TList>
            [[nodiscard]] static auto lowerBoundGuest( TList& listGuest, uint32 guestID )
            {
                return VectorUtil::lowerBoundBy<&ParkGuest::_id>( listGuest, guestID );
            }

            /**
             * @brief 줄 또는 탑승자 목록 하나가 손님과 맞는지 봅니다. 모든 id 는 그 놀이기구를 고른 손님이고, 그 상태이며, 다른 목록에 또 있지 않아야 합니다.
             * @details 손님은 id 오름차순이다(`findGuest` 가 이분 탐색을 쓴다). @p inoutListListed 는 손님마다 목록에 있는지를 쌓는다.
             */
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
            return constant::InvalidIndex::kInt32;
        if ( _pWallet->trySpend( _settings._currency, MathUtil::max( 0, buildCost ) ) == false )
        {
            if ( bClaimLand )
                _pLand->releaseWorldRect( _landOwner, AbsolutePosition{ ride._footprintCenter }, ride._footprintSize );
            return constant::InvalidIndex::kInt32;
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
        for ( ParkRide& ride : _listRide )
        {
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
                    pGuest->_targetRideIndex = constant::InvalidIndex::kInt32; // 이미 줄에서 뺐다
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
        TaskSubsystem* const pTasks = GameInstanceSubsystem::findSubsystem<TaskSubsystem>();
        ParkGuest* const     pGuest = _listGuest.data();
        // 읽는 것: 설정과 수치 정의. 쓰는 것: 제 손님. 다음 일을 고르는 손님(난수 · 줄 · 길찾기)은 번호로 모아 아래에서 이 스레드가 번호 순서로 처리한다.
        const auto advance = [this, pGuest, deltaTime]( uint32 guestIndex, vector<uint32>& outListDecision )
        {
            if ( advanceGuest( pGuest[guestIndex], deltaTime ) )
                outListDecision.push_back( guestIndex );
        };
        const vector<uint32> listDecision = TaskSubsystem::parallelCollect<uint32>( pTasks, static_cast<uint32>( _listGuest.size() ), ThemeParkSimulationInternal::kGuestPerBlock, advance );
        for ( const uint32 guestIndex : listDecision )
        {
            decideGuest( _listGuest[guestIndex] );
        }

        for ( ParkRide& ride : _listRide )
        {
            if ( ride._listQueue.empty() == false )
                ensureQueueRoute( ride ); // 길찾기 하나를 나눠 쓰므로 먼저 차례로 낸다
        }
        // 손님마다 줄에서 자기 번호를 찾으면 줄 길이의 제곱이 든다. 줄을 앞에서부터 한 번 훑고 손님은 번호(정렬됨)로 찾는다.
        // 읽는 것: 놀이기구의 줄 · 길과 손님 번호. 쓰는 것: 제 줄에 선 손님의 자리(손님은 한 줄에만 선다 — `isGuestListValid`).
        TaskSubsystem::parallelFor( pTasks, span<ParkRide>( _listRide ), ParallelSchedule::byCost(), [this]( uint32, const ParkRide& ride )
        {
            for ( size_t lineIndex = 0; lineIndex < ride._listQueue.size(); ++lineIndex )
            {
                ParkGuest* const pQueued = findGuest( ride._listQueue[lineIndex] );
                if ( pQueued != nullptr )
                    pQueued->_position = computeQueuePosition( ride, lineIndex );
            }
        } );
    }

    bool ThemeParkSimulation::advanceGuest( ParkGuest& guest, float32 deltaTime ) const
    {
        if ( guest._state == ParkGuestState::Left )
            return false;
        guest._needs.advance( _needCatalog, deltaTime, NeedSet::Environment{} ); // 멀미가 가라앉고 기력이 준다

        switch ( guest._state )
        {
            case ParkGuestState::Walking:
            case ParkGuestState::Leaving:
            {
                (void)guest._walkTimer.update( GameSeconds{ deltaTime } ); // 도착은 아래 isActive 로 본다
                const float32 progress = 1.0f - guest._walkTimer.getRemaining() / MathUtil::max( ThemeParkSimulationInternal::kMinDivisor, guest._walkDuration.toSecondsFloat32() );
                guest._position        = float3::lerpDelta( guest._walkFrom, guest._walkTo, MathUtil::saturate( progress ) );
                if ( guest._walkTimer.isActive() )
                    return false;
                guest._position = guest._walkTo;
                if ( guest._listWalkPoint.empty() == false )
                {
                    const float3 next = guest._listWalkPoint.front();
                    guest._listWalkPoint.erase( guest._listWalkPoint.begin() );
                    startWalkLeg( guest, next, Duration::fromSeconds( ThemeParkSimulationInternal::kMinDivisor ) );
                    return false;
                }
                if ( guest._state == ParkGuestState::Leaving )
                {
                    guest._state = ParkGuestState::Left;
                    return false;
                }
                return true;
            }
            case ParkGuestState::Queuing:
            {
                (void)guest._needs.addValue( _needCatalog, ParkGuest::getHappinessName(), -_settings._queueUnhappinessPerSecond * deltaTime );
                return guest._queueWait.advance( deltaTime, _settings._queuePatience ); // 줄 위치는 `updateGuests` 가 놀이기구마다 줄을 한 번 훑어 정한다
            }
            case ParkGuestState::Riding:
            case ParkGuestState::Left:
            {
                return false;
            }
        }
        return false;
    }

    void ThemeParkSimulation::decideGuest( ParkGuest& guest )
    {
        if ( guest._state == ParkGuestState::Queuing )
        {
            leaveQueue( guest );
            guest._thought = ParkGuestThought::QueueTooLong;
            (void)guest._needs.addValue( _needCatalog, ParkGuest::getHappinessName(), -_settings._queueGiveUpUnhappiness );
            chooseNextRide( guest );
            return;
        }
        const bool bTargetOpen = 0 <= guest._targetRideIndex && guest._targetRideIndex < static_cast<int32>( _listRide.size() ) &&
                                 _listRide[static_cast<size_t>( guest._targetRideIndex )]._bOpen == SW_TRUE;
        if ( bTargetOpen )
        {
            guest._state = ParkGuestState::Queuing;
            guest._queueWait.start();
            _listRide[static_cast<size_t>( guest._targetRideIndex )]._listQueue.push_back( guest._id );
            return;
        }
        chooseNextRide( guest );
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
        int32            bestRide     = constant::InvalidIndex::kInt32;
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
            guest._targetRideIndex = constant::InvalidIndex::kInt32;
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
        guest._targetRideIndex = constant::InvalidIndex::kInt32;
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
        // 걸음마다 오므로 손님 목록을 한 번만 훑는다. 읽는 것: 손님. 쓰는 것: 제 블록의 합(블록 순서로 더해 워커 수와 상관없이 같은 비트).
        const auto addGuest = [this]( uint32 guestIndex, ThemeParkSimulationInternal::GuestTotal& inoutTotal )
        {
            const ParkGuest& guest = _listGuest[guestIndex];
            if ( guest._state == ParkGuestState::Left )
                return;
            ++inoutTotal._guestCount;
            inoutTotal._nausea += guest.getNausea();
            inoutTotal._happiness += guest.getHappiness();
            if ( guest._thought == ParkGuestThought::QueueTooLong )
                ++inoutTotal._complaintCount;
        };
        const ThemeParkSimulationInternal::GuestTotal total  = TaskSubsystem::parallelReduce( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), static_cast<uint32>( _listGuest.size() ), ThemeParkSimulationInternal::kGuestPerBlock,
                                                                                              ThemeParkSimulationInternal::GuestTotal{}, addGuest, &ThemeParkSimulationInternal::GuestTotal::add );
        float32                                       rating = 0.0f;
        if ( total._guestCount == 0 )
        {
            rating = _settings._emptyParkRating + rideBonus;
        }
        else
        {
            const float32 guestCount    = static_cast<float32>( total._guestCount );
            const float32 averageNausea = total._nausea / guestCount;
            const float32 queueShare    = static_cast<float32>( total._complaintCount ) / guestCount;
            rating                      = _settings._ratingBase + total._happiness / guestCount * _settings._ratingPerHappiness - averageNausea * _settings._ratingPerNausea +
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

    // 운영 — 직원 · 쓰레기 · 사고 · 동물 우리
    bool ThemeParkSimulation::hireStaff( ParkStaffRole role )
    {
        if ( role >= ParkStaffRole::Count || static_cast<int32>( _listStaff.size() ) >= _settings._maxStaff )
            return false;
        ParkStaff staff;
        staff._role     = role;
        staff._position = _settings._gatePosition;
        staff._target   = _settings._gatePosition;
        _listStaff.push_back( staff );
        return true;
    }

    int32 ThemeParkSimulation::buildExhibit( const ParkRide& ride, const ParkExhibit& exhibit, int32 buildCost )
    {
        const int32 rideIndex = buildRide( ride, buildCost );
        if ( rideIndex < 0 )
            return rideIndex;
        ParkRide&   viewing   = _listRide[static_cast<size_t>( rideIndex )];
        ParkExhibit built     = exhibit;
        built._rideIndex      = rideIndex;
        built._baseExcitement = viewing._excitement;
        built._animalCount    = MathUtil::clamp( built._animalCount, 0, MathUtil::max( 1, built._maxAnimals ) );
        built._breedProgress  = 0.0f;
        built._unhappyElapsed = 0.0f;
        built._looseElapsed   = 0.0f;
        viewing._bExhibit     = SW_TRUE;
        viewing._excitement   = computeExhibitExcitement( built );
        _listExhibit.push_back( built );
        return rideIndex;
    }

    float32 ThemeParkSimulation::computeExhibitExcitement( const ParkExhibit& exhibit )
    {
        const float32 excitement = exhibit._baseExcitement * exhibit._happiness + ThemeParkSimulationInternal::kExcitementPerAnimal * static_cast<float32>( exhibit._animalCount );
        return MathUtil::clamp( excitement, 0.0f, ThemeParkSimulationInternal::kMaxExcitement );
    }

    const ParkExhibit* ThemeParkSimulation::findExhibit( int32 rideIndex ) const
    {
        return VectorUtil::findBy<&ParkExhibit::_rideIndex>( _listExhibit, rideIndex );
    }

    const ParkGuest* ThemeParkSimulation::findGuestByID( uint32 guestID ) const
    {
        return VectorUtil::findBy<&ParkGuest::_id>( _listGuest, guestID );
    }

    bool ThemeParkSimulation::improveHabitat( int32 rideIndex )
    {
        ParkExhibit* const pExhibit = VectorUtil::findBy<&ParkExhibit::_rideIndex>( _listExhibit, rideIndex );
        if ( pExhibit == nullptr )
            return false;
        // 선호와 가장 많이 어긋난 구성 항목 하나를 고친다(같으면 앞의 것).
        static constexpr float32 ParkHabitat::* kArrFeature[ParkHabitat::kFeatureCount] = { &ParkHabitat::_grass, &ParkHabitat::_foliage, &ParkHabitat::_water };
        ParkHabitat&                            habitat                                 = pExhibit->_habitat;
        const ParkHabitat&                      preferred                               = pExhibit->_preferred;
        float32 ParkHabitat::* pWorst                                                   = kArrFeature[0];
        for ( float32 ParkHabitat::* const pFeature : kArrFeature )
        {
            if ( MathUtil::abs( habitat.*pFeature - preferred.*pFeature ) > MathUtil::abs( habitat.*pWorst - preferred.*pWorst ) )
                pWorst = pFeature;
        }
        const float32 gap = preferred.*pWorst - habitat.*pWorst;
        if ( gap == 0.0f || _pWallet->trySpend( _settings._currency, _settings._habitatImproveCost ) == false )
            return false;
        habitat.*pWorst += MathUtil::clamp( gap, -ThemeParkSimulationInternal::kHabitatStep, ThemeParkSimulationInternal::kHabitatStep );
        return true;
    }

    void ThemeParkSimulation::scatterQueue( ParkRide& inoutRide )
    {
        const vector<uint32> listQueued = inoutRide._listQueue;
        inoutRide._listQueue.clear();
        for ( const uint32 guestID : listQueued )
        {
            ParkGuest* pGuest = findGuest( guestID );
            if ( pGuest != nullptr )
            {
                pGuest->_targetRideIndex = constant::InvalidIndex::kInt32;
                chooseNextRide( *pGuest );
            }
        }
    }

    void ThemeParkSimulation::dropLitter( const float3& position )
    {
        if ( static_cast<int32>( _listLitter.size() ) < kMaxLitter )
            _listLitter.push_back( position );
    }

    void ThemeParkSimulation::crashRide( ParkRide& inoutRide )
    {
        const vector<uint32> listRider = inoutRide._listRider;
        inoutRide._listRider.clear();
        inoutRide._cycleTimer.clear();
        inoutRide._repairTimer.start( _settings._rideRepairTime );
        inoutRide._sinceInspection = 0.0f;
        ++inoutRide._breakdownCount;
        ++_accidentCount;
        _accidentPenalty += static_cast<float32>( _settings._accidentRatingPenalty );
        _pWallet->charge( _settings._currency, _settings._rideRepairCost );
        for ( const uint32 guestID : listRider )
        {
            ParkGuest* pGuest = findGuest( guestID );
            if ( pGuest == nullptr )
                continue;
            pGuest->_needs.setValue( _needCatalog, ParkGuest::getHappinessName(), 0.0f );
            sendHome( *pGuest, ParkGuestThought::Accident );
        }
        scatterQueue( inoutRide );
    }

    bool ThemeParkSimulation::walkStaff( ParkStaff& inoutStaff, const float3& target, float32 deltaTime )
    {
        const bool bNewTarget = float3::getDistanceSquared( inoutStaff._target, target ) > ThemeParkSimulationInternal::kArriveDistanceSquared;
        const bool bStranded  = inoutStaff._listRoute.empty() && float3::getDistanceSquared( inoutStaff._position, target ) > ThemeParkSimulationInternal::kArriveDistanceSquared;
        if ( bNewTarget || bStranded )
        {
            inoutStaff._target = target;
            findWalkRoute( *_pWalkGrid, _pathfinder, inoutStaff._position, target, inoutStaff._listRoute );
        }
        float32 budget = _settings._staffSpeed * deltaTime;
        while ( inoutStaff._listRoute.empty() == false && budget > 0.0f )
        {
            const float3  next     = inoutStaff._listRoute.front();
            const float32 distance = float3::getDistance( inoutStaff._position, next );
            if ( distance > budget )
            {
                inoutStaff._position = float3::lerpDelta( inoutStaff._position, next, budget / distance );
                break;
            }
            inoutStaff._position = next;
            budget -= distance;
            VectorUtil::removeAt( inoutStaff._listRoute, 0 );
        }
        return inoutStaff._listRoute.empty();
    }

    void ThemeParkSimulation::updateStaff( float32 deltaTime )
    {
        _listLitterClaim.assign( _listLitter.size(), SW_FALSE );
        _listRideClaim.assign( _listRide.size(), 0 );
        for ( ParkStaff& staff : _listStaff )
        {
            switch ( staff._role )
            {
                case ParkStaffRole::Handyman:
                {
                    cleanLitter( staff, deltaTime );
                    break;
                }
                case ParkStaffRole::Mechanic:
                {
                    serviceRide( staff, deltaTime );
                    break;
                }
                case ParkStaffRole::Entertainer:
                {
                    entertainQueue( staff, deltaTime );
                    break;
                }
                case ParkStaffRole::Zookeeper:
                {
                    tendExhibit( staff, deltaTime );
                    break;
                }
                case ParkStaffRole::Count:
                {
                    break;
                }
            }
        }
    }

    bool ThemeParkSimulation::isRideFree( size_t rideIndex, ParkStaffRole role ) const
    {
        return ( _listRideClaim[rideIndex] & ( 1u << static_cast<uint32>( role ) ) ) == 0;
    }

    void ThemeParkSimulation::claimRide( size_t rideIndex, ParkStaffRole role )
    {
        _listRideClaim[rideIndex] = static_cast<uint8>( _listRideClaim[rideIndex] | ( 1u << static_cast<uint32>( role ) ) );
    }

    void ThemeParkSimulation::cleanLitter( ParkStaff& inoutStaff, float32 deltaTime )
    {
        // 겹침은 자리가 아니라 번호로 본다 — 쓰레기는 놀이기구 입구 한 점에 쌓인다.
        int32   litterIndex = constant::InvalidIndex::kInt32;
        float32 best        = std::numeric_limits<float32>::max();
        for ( size_t index = 0; index < _listLitter.size(); ++index )
        {
            const float32 distance = float3::getDistanceSquared( inoutStaff._position, _listLitter[index] );
            if ( distance < best && _listLitterClaim[index] == SW_FALSE )
            {
                best        = distance;
                litterIndex = static_cast<int32>( index );
            }
        }
        if ( litterIndex < 0 )
            return;
        _listLitterClaim[static_cast<size_t>( litterIndex )] = SW_TRUE;
        if ( walkStaff( inoutStaff, _listLitter[static_cast<size_t>( litterIndex )], deltaTime ) == false )
            return;
        VectorUtil::removeAt( _listLitter, static_cast<size_t>( litterIndex ) );
        VectorUtil::removeAt( _listLitterClaim, static_cast<size_t>( litterIndex ) );
        ++_litterCleaned;
    }

    void ThemeParkSimulation::serviceRide( ParkStaff& inoutStaff, float32 deltaTime )
    {
        // 고장 난 것이 먼저이고, 없으면 점검이 가장 오래된 것을 점검한다(점검 주기를 쓰는 공원만).
        optional<size_t> targetIndex;
        for ( size_t rideIndex = 0; rideIndex < _listRide.size(); ++rideIndex )
        {
            const bool bNeedsRepair = _listRide[rideIndex].isBroken() && _listRide[rideIndex]._bMechanicArrived == SW_FALSE;
            if ( bNeedsRepair && isRideFree( rideIndex, inoutStaff._role ) )
            {
                targetIndex = rideIndex;
                break;
            }
        }
        const float32 inspectionInterval = _settings._inspectionInterval.toSecondsFloat32();
        if ( targetIndex.has_value() == false && inspectionInterval > 0.0f )
        {
            float32 oldest = inspectionInterval * 0.5f; // 반이 지나기 전에는 가지 않는다
            for ( size_t rideIndex = 0; rideIndex < _listRide.size(); ++rideIndex )
            {
                const ParkRide& ride         = _listRide[rideIndex];
                const bool      bWorkingRide = ride._bExhibit == SW_FALSE && ride.isBroken() == false;
                const bool      bFreeRide    = bWorkingRide && isRideFree( rideIndex, inoutStaff._role );
                if ( bFreeRide && ride._sinceInspection > oldest )
                {
                    oldest      = ride._sinceInspection;
                    targetIndex = rideIndex;
                }
            }
        }
        if ( targetIndex.has_value() == false )
            return;
        claimRide( *targetIndex, inoutStaff._role );
        ParkRide* const pTarget = &_listRide[*targetIndex];
        if ( walkStaff( inoutStaff, pTarget->_entrance, deltaTime ) == false )
            return;
        if ( pTarget->isBroken() )
        {
            pTarget->_repairTimer.start( Duration::fromSeconds( pTarget->_repairTimer.getRemaining() * _settings._mechanicRepairScale ) );
            pTarget->_bMechanicArrived = SW_TRUE;
            ++_mechanicRepairCount;
        }
        pTarget->_sinceInspection = 0.0f;
    }

    void ThemeParkSimulation::entertainQueue( ParkStaff& inoutStaff, float32 deltaTime )
    {
        optional<size_t> longestIndex;
        size_t           longestCount = 0;
        for ( size_t rideIndex = 0; rideIndex < _listRide.size(); ++rideIndex )
        {
            const size_t queueCount = _listRide[rideIndex]._listQueue.size();
            if ( queueCount > longestCount && isRideFree( rideIndex, inoutStaff._role ) )
            {
                longestCount = queueCount;
                longestIndex = rideIndex;
            }
        }
        if ( longestIndex.has_value() )
        {
            claimRide( *longestIndex, inoutStaff._role );
            (void)walkStaff( inoutStaff, _listRide[*longestIndex]._entrance, deltaTime ); // 걷는 동안에도 둘레 손님을 돋운다
        }
        const float32 radiusSquared = _settings._entertainRadius * _settings._entertainRadius;
        const float3  center        = inoutStaff._position;
        // 읽는 것: 설정과 수치 정의. 쓰는 것: 제 손님의 기분.
        TaskSubsystem::parallelFor( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), span<ParkGuest>( _listGuest ), ParallelSchedule::byCost(), [this, center, radiusSquared, deltaTime]( uint32, ParkGuest& guest )
        {
            if ( guest._state == ParkGuestState::Queuing && float3::getDistanceSquared( guest._position, center ) <= radiusSquared )
                (void)guest._needs.addValue( _needCatalog, ParkGuest::getHappinessName(), _settings._entertainPerSecond * deltaTime );
        } );
    }

    void ThemeParkSimulation::tendExhibit( ParkStaff& inoutStaff, float32 deltaTime )
    {
        // 탈출한 우리가 먼저이고, 없으면 적합도가 가장 낮은 우리를 돌본다.
        ParkExhibit* pTarget = nullptr;
        bool         bLoose  = false;
        for ( ParkExhibit& exhibit : _listExhibit )
        {
            if ( isRideFree( static_cast<size_t>( exhibit._rideIndex ), inoutStaff._role ) == false )
                continue;
            const bool bThisLoose  = _listRide[static_cast<size_t>( exhibit._rideIndex )]._bAnimalLoose != SW_FALSE;
            const bool bFirstLoose = bThisLoose && bLoose == false;
            const bool bSameState  = pTarget != nullptr && bThisLoose == bLoose;
            const bool bWorse      = bSameState && exhibit.computeWelfare() < pTarget->computeWelfare();
            const bool bBetter     = bFirstLoose || bWorse;
            if ( pTarget == nullptr || bBetter )
            {
                pTarget = &exhibit;
                bLoose  = bThisLoose;
            }
        }
        if ( pTarget == nullptr )
            return;
        claimRide( static_cast<size_t>( pTarget->_rideIndex ), inoutStaff._role );
        if ( walkStaff( inoutStaff, _listRide[static_cast<size_t>( pTarget->_rideIndex )]._entrance, deltaTime ) == false )
            return;
        if ( bLoose )
            recaptureAnimal( *pTarget );
        else
            pTarget->_happiness = MathUtil::min( 1.0f, pTarget->_happiness + _settings._keeperCarePerSecond * deltaTime );
    }

    void ThemeParkSimulation::recaptureAnimal( ParkExhibit& inoutExhibit )
    {
        _listRide[static_cast<size_t>( inoutExhibit._rideIndex )]._bAnimalLoose = SW_FALSE;
        ++inoutExhibit._animalCount;
        inoutExhibit._looseElapsed   = 0.0f;
        inoutExhibit._unhappyElapsed = 0.0f;
        inoutExhibit._happiness      = MathUtil::max( inoutExhibit._happiness, _settings._escapeHappiness );
    }

    void ThemeParkSimulation::releaseAnimal( ParkExhibit& inoutExhibit )
    {
        ParkRide& ride = _listRide[static_cast<size_t>( inoutExhibit._rideIndex )];
        --inoutExhibit._animalCount;
        ride._bAnimalLoose = SW_TRUE;
        ++_escapeCount;
        const float32 radiusSquared = _settings._escapeScareRadius * _settings._escapeScareRadius;
        for ( ParkGuest& guest : _listGuest )
        {
            const bool bInPark = guest._state == ParkGuestState::Walking || guest._state == ParkGuestState::Queuing;
            if ( bInPark && float3::getDistanceSquared( guest._position, ride._entrance ) <= radiusSquared )
                sendHome( guest, ParkGuestThought::AnimalLoose );
        }
        scatterQueue( ride );
    }

    void ThemeParkSimulation::updateExhibits( float32 deltaTime )
    {
        const float32 escapeTime       = _settings._escapeTime.toSecondsFloat32();
        const float32 escapeReturnTime = _settings._escapeReturnTime.toSecondsFloat32();
        const float32 breedTime        = _settings._breedTime.toSecondsFloat32();
        for ( ParkExhibit& exhibit : _listExhibit )
        {
            ParkRide& ride = _listRide[static_cast<size_t>( exhibit._rideIndex )];
            exhibit._happiness += ( exhibit.computeWelfare() - exhibit._happiness ) * MathUtil::min( 1.0f, _settings._welfareRate * deltaTime );

            if ( ride._bAnimalLoose != SW_FALSE )
            {
                exhibit._looseElapsed += deltaTime;
                if ( exhibit._looseElapsed >= escapeReturnTime )
                    recaptureAnimal( exhibit ); // 사육사가 없어도 언젠가 잡힌다(우리가 영영 닫혀 있지 않게)
            }
            else
            {
                exhibit._unhappyElapsed = exhibit._happiness < _settings._escapeHappiness ? exhibit._unhappyElapsed + deltaTime : 0.0f;
                const bool bEscapeDue   = escapeTime > 0.0f && exhibit._unhappyElapsed >= escapeTime;
                if ( bEscapeDue && exhibit._animalCount > 0 )
                    releaseAnimal( exhibit );
            }

            const bool bHappyAtHome = ride._bAnimalLoose == SW_FALSE && exhibit._happiness >= _settings._breedHappiness;
            const bool bHasRoom     = 2 <= exhibit._animalCount && exhibit._animalCount < exhibit._maxAnimals;
            const bool bBreedOn     = breedTime > 0.0f && bHappyAtHome;
            const bool bCanBreed    = bBreedOn && bHasRoom;
            exhibit._breedProgress  = bCanBreed ? exhibit._breedProgress + deltaTime : 0.0f;
            if ( bCanBreed && exhibit._breedProgress >= breedTime )
            {
                ++exhibit._animalCount;
                ++_birthCount;
                exhibit._breedProgress = 0.0f;
            }
            ride._excitement = computeExhibitExcitement( exhibit );
        }
    }
} // namespace sw
