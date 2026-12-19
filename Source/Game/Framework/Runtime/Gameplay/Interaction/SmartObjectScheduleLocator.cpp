#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectScheduleLocator.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneObjectReference.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ISchedulePathing.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"

namespace sw
{
    SmartObjectScheduleLocator::SmartObjectScheduleLocator()
        : _pScene{ nullptr }
        , _pManager{ nullptr }
        , _defaultArea{}
        , _reservationList{}
    {
    }

    void SmartObjectScheduleLocator::initialize( Scene* pScene )
    {
        _pScene   = pScene;
        _pManager = Scene::findObjectManager( pScene );
        clear();
    }

    void SmartObjectScheduleLocator::clear()
    {
        _reservationList.clear();
    }

    void SmartObjectScheduleLocator::collectCandidates( const hashed_string& kind, vector<Candidate>& outListCandidate ) const
    {
        outListCandidate.clear();
        if ( _pManager == nullptr )
            return;
        // 씬을 훑지 않는다 — 스마트 오브젝트는 붙을 때 컴포넌트 레지스트리에 등록된다.
        for ( SmartObjectComponent* pSmart : _pManager->getComponentRegistry().getAll<SmartObjectComponent>() )
        {
            const GameObject* pOwner           = pSmart->getOwner();
            const bool        bSkipSmartObject = pOwner == nullptr || pSmart->isPendingDestroy() || pSmart->getDefinitionID() != kind;
            if ( bSkipSmartObject )
                continue;
            const int32 slotCount = pSmart->getSlotCount();
            for ( int32 slot = 0; slot < slotCount; ++slot )
            {
                Candidate candidate;
                float32   yaw{ 0.0f };
                if ( pSmart->computeSlotTransform( slot, candidate._position, yaw ) == false )
                    continue;
                candidate._position = _pManager->getWorldOrigin().toAbsolute( candidate._position ); // 일정은 절대 자리로 산다
                candidate._slot     = ScheduleSlotKey{ pOwner->getObjectID(), slot };
                outListCandidate.push_back( candidate );
            }
        }
        // 순회 순서에 기대지 않는다 — (오브젝트 id, 슬롯) 순이라 같은 씬이면 늘 같은 후보 순서다.
        VectorUtil::sort( outListCandidate, []( const Candidate& a, const Candidate& b )
        {
            return Ascending<&ScheduleSlotKey::_objectID, &ScheduleSlotKey::_index>{}( a._slot, b._slot );
        } );
    }

    bool SmartObjectScheduleLocator::computeSlotPosition( const ScheduleSlotKey& slot, float3& outPosition ) const
    {
        if ( _pManager == nullptr )
            return false;
        const GameObject* pObject = _pManager->findGameObjectByID( slot._objectID );
        if ( pObject == nullptr )
            return false;
        const SmartObjectComponent* pSmart = pObject->getComponent<SmartObjectComponent>();
        float32                     yaw{ 0.0f };
        if ( pSmart == nullptr || pSmart->computeSlotTransform( slot._index, outPosition, yaw ) == false )
            return false;
        outPosition = _pManager->getWorldOrigin().toAbsolute( outPosition );
        return true;
    }

    bool SmartObjectScheduleLocator::reserve( const ScheduleReserveRequest& request, ScheduleLocation& outLocation, uint32& outReservationID )
    {
        if ( _pManager == nullptr )
            return false;
        const hashed_string area = request._area.empty() ? _defaultArea : request._area;

        // 멱등 — 같은 NPC · 종류 · 날의 겹치는 창이면 이미 가진 예약이다. 오브젝트가 사라졌으면 그 예약은 버리고 새로 고른다.
        for ( size_t reservationIndex = 0; reservationIndex < _reservationList.getCount(); ++reservationIndex )
        {
            const ScheduleReservation& reservation = _reservationList.getAll()[reservationIndex];
            if ( reservation.isHeldFor( request ) == false )
                continue;
            float3 position{};
            if ( computeSlotPosition( reservation._slot, position ) )
            {
                if ( _reservationList.tryExtend( reservationIndex, request, kSlotCapacity ) == false )
                    continue; // 나머지 시간은 남의 것이다 — 새로 고른다
                outLocation      = ScheduleLocation{ position, area };
                outReservationID = reservation._id;
                return true;
            }
            _reservationList.removeAt( reservationIndex );
            break;
        }

        vector<Candidate> listCandidate;
        collectCandidates( request._objectKind, listCandidate );
        int32   bestIndex    = constant::invalid_index::kInt32;
        float32 bestDistance = 0.0f;
        for ( int32 candidateIndex = 0; candidateIndex < static_cast<int32>( listCandidate.size() ); ++candidateIndex )
        {
            const Candidate& candidate = listCandidate[static_cast<size_t>( candidateIndex )];
            if ( _reservationList.countOthersOverlapping( request._npc, candidate._slot, request._day, request._startMinute, request._endMinute ) >= kSlotCapacity )
                continue;
            const float32 distance = float3::getDistance( candidate._position, request._near );
            if ( bestIndex < 0 || distance < bestDistance )
            {
                bestIndex    = candidateIndex;
                bestDistance = distance;
            }
        }
        if ( bestIndex < 0 )
            return false;

        const Candidate& chosen = listCandidate[static_cast<size_t>( bestIndex )];
        outReservationID        = _reservationList.add( request, chosen._slot );
        outLocation             = ScheduleLocation{ chosen._position, area };
        return true;
    }

    void SmartObjectScheduleLocator::release( uint32 reservationID )
    {
        _reservationList.release( reservationID );
    }

    SmartObjectComponent* SmartObjectScheduleLocator::findReservedSmartObject( uint32 reservationID, int32& outSlot ) const
    {
        const ScheduleReservation* pReservation = _reservationList.findByID( reservationID );
        if ( _pManager == nullptr || pReservation == nullptr )
            return nullptr;
        GameObject* pObject = _pManager->findGameObjectByID( pReservation->_slot._objectID );
        outSlot             = pReservation->_slot._index;
        return pObject != nullptr ? pObject->getComponent<SmartObjectComponent>() : nullptr;
    }

    bool SmartObjectScheduleLocator::claimReserved( uint32 reservationID, const GameObject& npc )
    {
        int32                 slot{ 0 };
        SmartObjectComponent* pSmart = findReservedSmartObject( reservationID, slot );
        return pSmart != nullptr && pSmart->claimSlot( npc, slot );
    }

    bool SmartObjectScheduleLocator::releaseClaim( uint32 reservationID, const GameObject& npc )
    {
        int32                 slot{ 0 };
        SmartObjectComponent* pSmart = findReservedSmartObject( reservationID, slot );
        return pSmart != nullptr && pSmart->releaseSlot( npc );
    }

    void SmartObjectScheduleLocator::fillState( vector<ScheduleReservationSaveState>& outListReservation ) const
    {
        outListReservation.clear();
        if ( _pScene == nullptr )
            return;
        for ( const ScheduleReservation& reservation : _reservationList.getAll() )
        {
            float3 position{};
            if ( computeSlotPosition( reservation._slot, position ) == false )
                continue; // 사라진 오브젝트 — 복원도 버린다
            ScheduleReservationSaveState state;
            if ( SceneObjectReference::makeReference( *_pScene, reservation._slot._objectID, state._object ) == false )
            {
                SW_LOG_ERROR_ID( "SmartObject.ReservationHasNoIdentity", "The smart object reserved by '%#' has no saved identity in scene '%#' - the reservations are not saved",
                                 reservation._npc.c_str(), _pScene->getSourcePath() );
                outListReservation.clear();
                return;
            }
            state._npc         = reservation._npc;
            state._kind        = reservation._kind;
            state._id          = reservation._id;
            state._slot        = reservation._slot._index;
            state._day         = reservation._day;
            state._startMinute = reservation._startMinute;
            state._endMinute   = reservation._endMinute;
            outListReservation.push_back( std::move( state ) );
        }
    }

    void SmartObjectScheduleLocator::restoreState( const vector<ScheduleReservationSaveState>& listReservation )
    {
        clear();
        if ( _pScene == nullptr )
            return;
        for ( const ScheduleReservationSaveState& state : listReservation )
        {
            ScheduleSlotKey slot{ 0, state._slot };
            if ( SceneObjectReference::resolveInScene( *_pScene, state._object, slot._objectID ) != SceneObjectResolveResult::Resolved )
                continue; // 지웠거나 내려간(`ObjectNotLoaded`) 오브젝트다. 예약은 살아 있는 오브젝트 id 로만 들므로 다시 세운 계획이 새 자리를 고른다
            float3 position{};
            if ( computeSlotPosition( slot, position ) == false )
                continue;
            _reservationList.restore( state, slot ); // 깨진 저장의 id(0 · 최댓값 · 겹침)는 표가 버린다
        }
    }
} // namespace sw
