#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

#include <limits>

// 직원 · 쓰레기 · 사고 · 동물 우리 — `ThemeParkSimulation` 의 운영 쪽 규칙이다.
namespace sw
{
    namespace
    {
        struct ThemeParkSimulationOperationsInternal
        {
            static constexpr float32 kArriveDistanceSquared = 1.0e-4f;
            static constexpr float32 kExcitementPerAnimal   = 0.3f;
            static constexpr float32 kMaxExcitement         = 10.0f;
            static constexpr float32 kHabitatStep           = 0.1f; ///< 우리 손보기 한 번이 옮기는 구성의 양
        };
    } // namespace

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
        const float32 excitement = exhibit._baseExcitement * exhibit._happiness + ThemeParkSimulationOperationsInternal::kExcitementPerAnimal * static_cast<float32>( exhibit._animalCount );
        return MathUtil::clamp( excitement, 0.0f, ThemeParkSimulationOperationsInternal::kMaxExcitement );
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
        ParkHabitat&  habitat = pExhibit->_habitat;
        float32*      arrValue[ParkHabitat::kFeatureCount]{ &habitat._grass, &habitat._foliage, &habitat._water };
        const float32 arrWanted[ParkHabitat::kFeatureCount]{ pExhibit->_preferred._grass, pExhibit->_preferred._foliage, pExhibit->_preferred._water };
        int32         worst = 0;
        for ( int32 index = 1; index < ParkHabitat::kFeatureCount; ++index )
        {
            if ( MathUtil::abs( *arrValue[index] - arrWanted[index] ) > MathUtil::abs( *arrValue[worst] - arrWanted[worst] ) )
                worst = index;
        }
        const float32 gap = arrWanted[worst] - *arrValue[worst];
        if ( gap == 0.0f || _pWallet->trySpend( _settings._currency, _settings._habitatImproveCost ) == false )
            return false;
        *arrValue[worst] += MathUtil::clamp( gap, -ThemeParkSimulationOperationsInternal::kHabitatStep, ThemeParkSimulationOperationsInternal::kHabitatStep );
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
                pGuest->_targetRideIndex = constant::invalid_index::kInt32;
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
        const bool bNewTarget = float3::getDistanceSquared( inoutStaff._target, target ) > ThemeParkSimulationOperationsInternal::kArriveDistanceSquared;
        const bool bStranded  = inoutStaff._listRoute.empty() && float3::getDistanceSquared( inoutStaff._position, target ) > ThemeParkSimulationOperationsInternal::kArriveDistanceSquared;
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
        int32   litterIndex = constant::invalid_index::kInt32;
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
        for ( ParkGuest& guest : _listGuest )
        {
            if ( guest._state == ParkGuestState::Queuing && float3::getDistanceSquared( guest._position, inoutStaff._position ) <= radiusSquared )
                (void)guest._needs.addValue( _needCatalog, ParkGuest::getHappinessName(), _settings._entertainPerSecond * deltaTime );
        }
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
