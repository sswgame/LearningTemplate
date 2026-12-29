#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/SmartObjectDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct SmartObjectDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDSO" };
        };
    } // namespace

    SmartObjectDemoComponent::SmartObjectDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pCatalog{}
        , _pLocator{}
        , _schedule{}
        , _listClaim{}
    {
    }

    SmartObjectDemoComponent::~SmartObjectDemoComponent() = default;

    bool SmartObjectDemoComponent::startGame()
    {
        if ( loadRequired( _scheduleDataPath, _pCatalog ) == false )
            return false;
        Scene* const pScene = game::ActiveSceneUtil::findActiveScene();
        if ( pScene == nullptr || pScene->getObjectManager() != findManager() )
        {
            SW_LOG_ERROR_ID( "FeatureDemo.SmartObjectNotInActiveScene", "Smart object demo: it is not in the active scene - the reservations cannot name its objects" );
            return false;
        }
        _pLocator = make_unique<SmartObjectScheduleSlotProvider>( *pScene );
        _schedule.setActivityLocator( _pLocator.get() );
        if ( restartSchedule() == false )
            return false; // 일정 시스템이 까닭을 남겼다
        _minute = _startMinute;
        _listClaim.assign( static_cast<size_t>( _schedule.getNPCCount() ), 0 );
        for ( int32 npcIndex = 0; npcIndex < _schedule.getNPCCount(); ++npcIndex )
        {
            if ( findBody( npcIndex ) == nullptr )
            {
                SW_LOG_ERROR_ID( "FeatureDemo.SmartObjectNoBody", "Smart object demo: the scene has no object named '%#' for its schedule NPC", _schedule.getNPCID( npcIndex ).c_str() );
                return false;
            }
        }
        return true;
    }

    bool SmartObjectDemoComponent::restartSchedule()
    {
        if ( _schedule.initialize( *_pCatalog, ScheduleSimulationRules{}, _startMinute ) == false )
            return false;
        for ( int32 npcIndex = 0; npcIndex < _schedule.getNPCCount(); ++npcIndex )
        {
            _schedule.setNPCLOD( npcIndex, ScheduleLOD::Near );
        }
        return true;
    }

    GameObject* SmartObjectDemoComponent::findBody( int32 npcIndex )
    {
        return findMutableManager()->findGameObjectByName( _schedule.getNPCID( npcIndex ) );
    }

    void SmartObjectDemoComponent::advanceToMinute( int32 minute )
    {
        if ( minute <= _minute )
            return;
        _minute = minute;
        _schedule.advanceTo( minute );
        processEvents();
        for ( int32 npcIndex = 0; npcIndex < _schedule.getNPCCount(); ++npcIndex )
        {
            GameObject*     pBody  = findBody( npcIndex );
            SceneComponent* pScene = pBody != nullptr ? pBody->getPrimarySceneComponent() : nullptr;
            if ( pScene != nullptr )
                pScene->setWorldPosition( findManager()->getWorldOrigin().toLocal( _schedule.getNPCView( npcIndex )._location._position ) ); // 일정은 절대 자리로 산다
        }
    }

    void SmartObjectDemoComponent::processEvents()
    {
        vector<ScheduleSimulation::Event> listEvent;
        _schedule.pollEvents( listEvent );
        for ( const ScheduleSimulation::Event& event : listEvent )
        {
            if ( event._type == ScheduleSimulation::Event::Type::ActivityStarted )
                claimSlot( event._npcIndex );
            else if ( event._type == ScheduleSimulation::Event::Type::ActivityEnded )
                releaseSlot( event._npcIndex );
        }
    }

    uint32 SmartObjectDemoComponent::findReservation( int32 npcIndex ) const
    {
        const ScheduleSimulation::NPCView view        = _schedule.getNPCView( npcIndex );
        const vector<ScheduleSegment>&    listSegment = _schedule.getPlan( npcIndex );
        const bool                        bInPlan     = view._segmentIndex.has_value() && *view._segmentIndex < static_cast<int32>( listSegment.size() );
        return bInPlan ? listSegment[static_cast<size_t>( *view._segmentIndex )]._reservationID : 0;
    }

    void SmartObjectDemoComponent::claimSlot( int32 npcIndex )
    {
        const uint32      reservationID = findReservation( npcIndex );
        const GameObject* pBody         = findBody( npcIndex );
        if ( reservationID == 0 || pBody == nullptr )
            return; // 슬롯을 쓰지 않는 활동이거나 몸이 사라졌다
        if ( _pLocator->claimReserved( reservationID, *pBody ) == false )
        {
            ++_refusedCount;
            return;
        }
        ++_claimCount;
        _listClaim[static_cast<size_t>( npcIndex )] = reservationID;
    }

    void SmartObjectDemoComponent::releaseSlot( int32 npcIndex )
    {
        uint32& inoutClaim = _listClaim[static_cast<size_t>( npcIndex )];
        if ( inoutClaim == 0 )
            return;
        const GameObject* pBody = findBody( npcIndex );
        if ( pBody != nullptr && _pLocator->releaseClaim( inoutClaim, *pBody ) )
            ++_releaseCount;
        inoutClaim = 0;
    }

    void SmartObjectDemoComponent::updateGame( GameSeconds /*frameTime*/ )
    {
        // 시각은 명령으로만 흐른다
    }

    void SmartObjectDemoComponent::serializeGameState( StateIO& io )
    {
        // 슬롯 점유는 스마트 오브젝트가, 시각 · 셈은 상태 칸이 싣는다. 일정은 시각의 함수라 그 시각으로 건너뛰고(이벤트는 버린다), 점유를 잇는 예약 번호만 다시 찾는다.
        io.header( SmartObjectDemoComponentInternal::kStateFormat );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // `skipTo` 는 앞으로만 간다. 돌던 판에 앞 시각을 읽으면(되감기) 시작 시각부터 다시 세운 뒤 건너뛴다.
        if ( _schedule.getMinute() > _minute && io.validate( restartSchedule() ) == false )
            return;
        _schedule.skipTo( _minute );
        vector<ScheduleSimulation::Event> listSkipped;
        _schedule.pollEvents( listSkipped );
        for ( int32 npcIndex = 0; npcIndex < _schedule.getNPCCount(); ++npcIndex )
        {
            const uint32      reservationID             = findReservation( npcIndex );
            const GameObject* pBody                     = findBody( npcIndex );
            const bool        bHeld                     = reservationID != 0 && pBody != nullptr && _pLocator->claimReserved( reservationID, *pBody ); // 이미 앉아 있으면 그대로 참이다
            _listClaim[static_cast<size_t>( npcIndex )] = bHeld ? reservationID : 0;
        }
    }
} // namespace sw
