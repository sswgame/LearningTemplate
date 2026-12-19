#include "pch.h"

#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/ByteRange.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/DeterministicRunSubsystem.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/ContentSource.h"
#include "Engine/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/Navigation/Component/NavMeshObstacleComponent.h"
#include "Engine/Navigation/Component/NavMeshSurfaceComponent.h"
#include "Engine/Navigation/INavMesh.h"
#include "Engine/Navigation/NavMeshGeometry.h"
#include "Engine/Navigation/Scene/NavAgentCrowdSync.h"
#include "Engine/Navigation/Scene/NavGeometryCollector.h"
#include "Engine/Navigation/Scene/NavMeshState.h"
#include "Engine/Navigation/Scene/NavStreamRoute.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/Physics/IPhysicsDebugRenderer.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneStreamingSubsystem.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        constexpr float32 kNavIndexCellPerTile = 0.25f; ///< 기하 색인 셀은 타일보다 잘게 나눈다 — 타일 하나가 몇 셀만 훑게
        /** @brief 리플레이 키의 내비게이션 상태 바이트입니다. 에이전트 칸(`NavAgentSimulationState`)을 바꾸면 판을 올린다 — 옛 키는 읽지 않고 거절한다. */
        constexpr FormatDesc kSimulationStateFormat{ "SWNS" };

        /** @brief 리플레이 키의 내비게이션 몫입니다. 에이전트는 주인 id 차례입니다. */
        struct NavSimulationState
        {
            struct Agent
            {
                uint64                  _objectID{ 0 };
                NavAgentSimulationState _state;
            };
            vector<Agent> _listAgent;

            SW_DECLARE_STATE_IO();
        };

        void NavSimulationState::serializeState( StateIO& io )
        {
            io.list( _listAgent, sizeof( uint64 ), [&io]( Agent& agent )
            {
                io.value( agent._objectID );
                io.value( agent._state );
            } );
            io.end();
        }
    } // namespace
} // namespace sw

namespace sw
{
    // 군중 진행(⑤)은 `Navigation` 단계 끝에 워커로 가고 `FlushPostAnimation` 본문 앞에서 마친다(⑥) — 그 사이 `Animation` 단계와 겹친다.
    // 그 일이 만지는 씬 데이터는 내비게이션(군중 · 에이전트 이동 상태)뿐이다. 오브젝트 자리 · 컨트롤러 속도는 ⑥ 이 게임 스레드에서 쓴다.
    SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB( SceneNavigationSubsystem, Navigation, SceneFrameAccess::make( SceneDataKindSet{ SceneDataKind::Navigation, SceneDataKind::Transform }, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure } ), FlushPostAnimation, SceneFrameAccess::make( SceneDataKindSet{ SceneDataKind::Navigation }, SceneDataKindSet{}, SceneDataKindSet{} ) )

    SceneNavigationSubsystem::SceneNavigationSubsystem( GameObjectManager& manager )
        : _settings{}
        , _sourcePath{}
        , _pCookedAsset{}
        , _listRuntime{}
        , _listAgent{}
        , _listSurface{}
        , _listObstacle{}
        , _listLink{}
        , _listGeometrySource{ "SceneNavigationSubsystem.GeometrySource", SW_DELEGATE_METHOD( RegistrationList<INavGeometrySource>::ReleaseFunction, &SceneNavigationSubsystem::releaseGeometrySource, this ) }
        , _listFailedAgentType{}
        , _listAreaCostOverride{}
        , _tileRebaker{}
        , _debugView{}
        , _pathSolver{ *this }
        , _pathQueue{ _pathSolver }
        , _crowdStage{}
        , _listAgentTransformWrite{}
        , _listWrittenAgent{}
        , _pManager{ &manager }
        , _waitingMeshCount{ 0 }
        , _crowdDeltaTime{ 0.0f }
        , _bSettingsLoaded{ SW_FALSE }
        , _bIgnoreCooked{ SW_FALSE }
        , _bCrowdUpdateLaunched{ SW_FALSE }
        , _bCrowdTasksInFlight{ SW_FALSE }
        , _bFinishTileJobs{ SW_FALSE }
    {
    }

    SceneNavigationSubsystem::~SceneNavigationSubsystem()
    {
        onSceneCleared();
    }

    void SceneNavigationSubsystem::onSceneCleared()
    {
        // 워커가 군중 · 내비메시를 읽고 있다 — 놓기 전에 기다린다. 넘긴 군중 결과(⑥)와 경로 요청은 씬과 함께 버린다(옛 핸들은 `Unknown`).
        waitCrowdUpdates();
        _bCrowdUpdateLaunched = SW_FALSE;
        (void)_pathQueue.clear(); // 내비메시를 놓는 것은 아래 줄이다 — 증표 없이 런타임을 통째로 지운다
        NavTileRebaker::waitForAllBakes( _listRuntime );
        _waitingMeshCount = 0; // 미룬 마련은 씬과 함께 사라진다 — 남기면 자동화 사진이 영영 기다린다
        for ( NavMeshAgentComponent* pAgent : _listAgent )
        {
            pAgent->_crowdAgentID   = NavigationConstant::kInvalidAgentID;
            pAgent->_crowdIndex     = kNotRegistered;
            pAgent->_bOnNavMesh     = SW_FALSE;
            pAgent->_bOnOffMeshLink = SW_FALSE;
        }
        for ( NavMeshObstacleComponent* pObstacle : _listObstacle )
        {
            pObstacle->_bCarved = SW_FALSE;
        }
        _listRuntime.clear();
        _tileRebaker.clear();
        _listAreaCostOverride.clear(); // 지역 프로필이 정한 비용은 그 씬의 것이다
    }

    bool SceneNavigationSubsystem::writeSimulationState( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        if ( _bCrowdUpdateLaunched == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "SceneNavigationSubsystem.SimulationStateMidUpdate", "The navigation state cannot be captured while the crowd update is still running - capture it at the frame start" );
            return false;
        }
        // 같은 상태면 같은 바이트여야 키끼리 견줄 수 있어 등록 차례 대신 주인 id 차례로 적는다.
        vector<NavMeshAgentComponent*> listAgent = _listAgent;
        VectorUtil::sort( listAgent, []( const NavMeshAgentComponent* pLhs, const NavMeshAgentComponent* pRhs )
        { return pLhs->getOwner()->getObjectID() < pRhs->getOwner()->getObjectID(); } );
        NavSimulationState state;
        state._listAgent.reserve( listAgent.size() );
        for ( const NavMeshAgentComponent* pAgent : listAgent )
        {
            const INavCrowd*           pCrowd = pAgent->_crowdIndex < _listRuntime.size() ? _listRuntime[pAgent->_crowdIndex]->_pCrowd.get() : nullptr;
            NavSimulationState::Agent& entry  = state._listAgent.emplace_back();
            entry._objectID                   = pAgent->getOwner()->getObjectID();
            NavAgentCrowdSync::captureAgentState( *pAgent, pCrowd, entry._state );
        }
        Archive arch;
        arch.writeFormatHead( kSimulationStateFormat );
        state.writeState( arch );
        outBytes.assign( arch.getData(), arch.getData() + arch.getSize() );
        restartCrowdPathSearches();
        _bFinishTileJobs = SW_TRUE;
        return true;
    }

    void SceneNavigationSubsystem::restartCrowdPathSearches() const
    {
        // 군중 경로 줄의 탐색 진행은 키에 실리지 않는다. 뜨는 쪽과 입히는 쪽이 다음 갱신에 같은 빈 줄에서 다시 세운다 — 에이전트가 없는 군중의 주인 잃은 탐색도 비운다.
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            if ( pRuntime->_pCrowd != nullptr )
                pRuntime->_pCrowd->restartPathSearches();
        }
    }

    bool SceneNavigationSubsystem::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        const unordered_map<uint64, uint64>&          mapObjectID = context._mapObjectID;
        unordered_map<uint64, NavMeshAgentComponent*> mapAgent;
        for ( NavMeshAgentComponent* pAgent : _listAgent )
        {
            mapAgent.emplace( pAgent->getOwner()->getObjectID(), pAgent );
        }
        // 끝까지 읽고 에이전트를 모두 짝지은 뒤에만 입힌다 — 가운데 에이전트에서 깨지면 앞 에이전트만 바뀐 채 남는다.
        Archive arch( bytes.data(), bytes.size() );
        if ( arch.readFormatHead( kSimulationStateFormat, "navigation state of the replay key" ) == false )
            return false;
        NavSimulationState state;
        if ( state.readState( arch ) == false )
        {
            SW_LOG_ERROR_ID( "SceneNavigationSubsystem.SimulationStateUnread", "The navigation state of the replay key could not be read - the navigation is not restored" );
            return false;
        }
        struct MatchedAgent
        {
            NavMeshAgentComponent*   _pAgent;
            NavAgentSimulationState* _pState;
        };
        vector<MatchedAgent> listMatched;
        listMatched.reserve( state._listAgent.size() );
        for ( NavSimulationState::Agent& entry : state._listAgent )
        {
            const auto mappedIt = mapObjectID.find( entry._objectID );
            if ( mappedIt == mapObjectID.end() )
                continue; // 스냅숏이 싣지 않는 오브젝트(일시 오브젝트)라 다시 서지 않았다
            const auto agentIt = mapAgent.find( mappedIt->second );
            if ( agentIt == mapAgent.end() )
            {
                SW_LOG_ERROR_ID( "SceneNavigationSubsystem.SimulationStateAgentMissing", "The replay key carries a navmesh agent for object %# but the restored object has none - the navigation is not restored", mappedIt->second );
                return false;
            }
            listMatched.push_back( MatchedAgent{ agentIt->second, &entry._state } );
        }
        for ( const MatchedAgent& matched : listMatched )
        {
            releaseAgent( matched._pAgent ); // 군중에 든 채면 빼고, 다음 갱신이 다시 넣으며 상태를 입힌다
            NavAgentCrowdSync::applyAgentState( *matched._pAgent, std::move( *matched._pState ) );
        }
        restartCrowdPathSearches();
        _bFinishTileJobs = SW_TRUE;
        return true;
    }

    void SceneNavigationSubsystem::onWorldOriginShifted( const float3& delta )
    {
        for ( NavMeshAgentComponent* pAgent : _listAgent )
        {
            pAgent->shiftOrigin( delta );
        }
        for ( NavMeshLinkComponent* pLink : _listLink )
        {
            if ( pLink->_reportedBounds.isValid() )
                pLink->_reportedBounds = AABB{ pLink->_reportedBounds._min + delta, pLink->_reportedBounds._max + delta };
        }
    }

    void SceneNavigationSubsystem::makePathLocal( NavPath& inoutPath ) const
    {
        const WorldOrigin& origin = _pManager->getWorldOrigin();
        if ( origin.isZero() )
            return;
        for ( vector<float3>* pListPoint : { &inoutPath._listPoint, &inoutPath._listCoarsePoint } )
        {
            for ( float3& point : *pListPoint )
            {
                point = origin.toLocal( point );
            }
        }
    }

    void SceneNavigationSubsystem::setSettings( const NavMeshSettings& settings )
    {
        onSceneCleared();
        _settings        = settings;
        _bSettingsLoaded = SW_TRUE;
        _listFailedAgentType.clear();
    }

    const NavMeshSettings& SceneNavigationSubsystem::getSettings()
    {
        if ( _bSettingsLoaded == false )
        {
            _bSettingsLoaded = SW_TRUE;
            _settings        = NavMeshSettings::getDefault(); // 기동이 읽어 둔 엔진 기본 표(디스크를 읽지 않는다)
        }
        return _settings;
    }

    Subscription SceneNavigationSubsystem::registerAgent( NavMeshAgentComponent* pAgent )
    {
        if ( pAgent == nullptr || pAgent->_navIndex != kNotRegistered )
            return {};
        pAgent->_navIndex = static_cast<uint32>( _listAgent.size() );
        _listAgent.push_back( pAgent );
        return _agentSubscriptions.issue( pAgent );
    }

    void SceneNavigationSubsystem::unregisterAgent( NavMeshAgentComponent* pAgent )
    {
        const bool bNotRegisteredAgent = pAgent == nullptr || pAgent->_navIndex >= _listAgent.size() || _listAgent[pAgent->_navIndex] != pAgent;
        if ( bNotRegisteredAgent )
            return;
        releaseAgent( pAgent );
        NavMeshAgentComponent* pMoved = _listAgent.back();
        _listAgent[pAgent->_navIndex] = pMoved;
        pMoved->_navIndex             = pAgent->_navIndex;
        _listAgent.pop_back();
        pAgent->_navIndex = kNotRegistered;
    }

    void SceneNavigationSubsystem::releaseAgent( NavMeshAgentComponent* pAgent )
    {
        if ( pAgent == nullptr || pAgent->_crowdAgentID == NavigationConstant::kInvalidAgentID )
            return;
        waitCrowdUpdates(); // 군중 진행(⑤)이 워커에서 도는 중이면 끝난 뒤에 뺀다
        if ( pAgent->_crowdIndex < _listRuntime.size() && _listRuntime[pAgent->_crowdIndex]->_pCrowd != nullptr )
            _listRuntime[pAgent->_crowdIndex]->_pCrowd->removeAgent( pAgent->_crowdAgentID );
        pAgent->_crowdAgentID   = NavigationConstant::kInvalidAgentID;
        pAgent->_crowdIndex     = kNotRegistered;
        pAgent->_bOnNavMesh     = SW_FALSE;
        pAgent->_bOnOffMeshLink = SW_FALSE;
        pAgent->_velocity       = float3{};
    }

    Subscription SceneNavigationSubsystem::registerSurface( NavMeshSurfaceComponent* pSurface )
    {
        // 표면은 내비 메시 하나에 하나라 씬에 많아야 수십 개이고 해제(선형)는 언로드 때만 온다 — 색인 구조를 두지 않는다. 등록은 컴포넌트의 onRegister 에서 한 번만 온다.
        if ( pSurface == nullptr )
            return {};
        _listSurface.push_back( pSurface );
        // 표면이 없어 실패로 둔 종류는 나중에 온 표면(스트리밍 셀 · 스폰한 프리팹)이 맡으면 다시 마련한다(언리얼도 경계 볼륨이 들어오면 다시 짓는다).
        if ( _listFailedAgentType.empty() == false )
        {
            const NavAgentTypeDef* pDefault    = getSettings().findAgentType( hashed_string{} );
            const hashed_string    defaultName = pDefault != nullptr ? pDefault->_name : hashed_string{};
            (void)VectorUtil::removeIf( _listFailedAgentType, [pSurface, &defaultName]( const hashed_string& failed )
            { return pSurface->supportsAgentType( failed, defaultName ); } );
        }
        return _surfaceSubscriptions.issue( pSurface );
    }

    void SceneNavigationSubsystem::unregisterSurface( NavMeshSurfaceComponent* pSurface )
    {
        (void)VectorUtil::removeSingleSwap( _listSurface, pSurface ); // 등록한 적 없는 표면이면 지울 것이 없다
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            if ( pRuntime->_pSurface == pSurface )
                pRuntime->_pSurface = nullptr;
        }
    }

    Subscription SceneNavigationSubsystem::registerObstacle( NavMeshObstacleComponent* pObstacle )
    {
        if ( pObstacle == nullptr || pObstacle->_navIndex != kNotRegistered )
            return {};
        pObstacle->_navIndex = static_cast<uint32>( _listObstacle.size() );
        _listObstacle.push_back( pObstacle );
        return _obstacleSubscriptions.issue( pObstacle );
    }

    void SceneNavigationSubsystem::unregisterObstacle( NavMeshObstacleComponent* pObstacle )
    {
        const bool bNotRegisteredObstacle = pObstacle == nullptr || pObstacle->_navIndex >= _listObstacle.size() || _listObstacle[pObstacle->_navIndex] != pObstacle;
        if ( bNotRegisteredObstacle )
            return;
        _tileRebaker.untrackObstacle( *pObstacle, _listRuntime ); // 다시 베이크 종류는 그 자리를 알리고, 캐시 종류는 캐시 장애물을 뺀다
        NavMeshObstacleComponent* pMoved    = _listObstacle.back();
        _listObstacle[pObstacle->_navIndex] = pMoved;
        pMoved->_navIndex                   = pObstacle->_navIndex;
        _listObstacle.pop_back();
        pObstacle->_navIndex = kNotRegistered;
        pObstacle->_bCarved  = SW_FALSE;
    }

    Subscription SceneNavigationSubsystem::registerGeometrySource( INavGeometrySource* pSource )
    {
        // nullptr · 이미 등록한 소스는 목록이 거절한다(같은 소스가 두 번 들면 빼기가 하나만 지워 죽은 포인터가 남는다).
        return _listGeometrySource.addSubscribed( pSource, "Navigation geometry source" );
    }

    void SceneNavigationSubsystem::releaseGeometrySource( INavGeometrySource* pSource )
    {
        (void)_listGeometrySource.remove( pSource ); // 구독 하나가 등록 하나라 늘 있다
    }

    Subscription SceneNavigationSubsystem::registerLink( NavMeshLinkComponent* pLink )
    {
        if ( pLink == nullptr || pLink->_navIndex != kNotRegistered )
            return {};
        pLink->_navIndex = static_cast<uint32>( _listLink.size() );
        // 막힌 채 들어온 링크(씬 데이터)는 다음 갱신에 막는다.
        pLink->_bEnabledDirty = pLink->_bLinkEnabled ? SW_FALSE : SW_TRUE;
        _listLink.push_back( pLink );
        return _linkSubscriptions.issue( pLink );
    }

    void SceneNavigationSubsystem::unregisterLink( NavMeshLinkComponent* pLink )
    {
        const bool bNotRegisteredLink = pLink == nullptr || pLink->_navIndex >= _listLink.size() || _listLink[pLink->_navIndex] != pLink;
        if ( bNotRegisteredLink )
            return;
        NavMeshLinkComponent* pMoved = _listLink.back();
        _listLink[pLink->_navIndex]  = pMoved;
        pMoved->_navIndex            = pLink->_navIndex;
        _listLink.pop_back();
        pLink->_navIndex = kNotRegistered;
    }

    const NavMeshLinkComponent* SceneNavigationSubsystem::findLink( uint32 linkID ) const
    {
        if ( linkID == 0 )
            return nullptr;
        return VectorUtil::findBy<&NavMeshLinkComponent::computeCurrentLinkID>( _listLink, linkID );
    }

    void SceneNavigationSubsystem::applyLinkStates( const NavMeshWriteAccess& /*access*/ )
    {
        for ( NavMeshLinkComponent* pLink : _listLink )
        {
            if ( pLink->_bEnabledDirty == SW_FALSE )
                continue;
            pLink->_bEnabledDirty = SW_FALSE;
            const uint32 linkID   = pLink->computeCurrentLinkID();
            for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
            {
                pRuntime->_pNavMesh->setOffMeshLinkEnabled( linkID, pLink->_bLinkEnabled );
            }
        }
    }

    void SceneNavigationSubsystem::invalidateArea( const AABB& bounds, bool bGeometryChanged )
    {
        _tileRebaker.invalidateArea( _pManager->getWorldOrigin().toAbsolute( bounds ), bGeometryChanged );
    }

    const NavAgentTypeDef* SceneNavigationSubsystem::resolveAgentType( const hashed_string& agentType )
    {
        const NavAgentTypeDef* pType = getSettings().findAgentType( agentType );
        if ( pType != nullptr )
            return pType;
        if ( VectorUtil::contains( _listFailedAgentType, agentType ) )
            return nullptr;
        _listFailedAgentType.push_back( agentType );
        SW_LOG_ERROR_ID( "SceneNavigationSubsystem.NavigationAgentTypeNot", "Navigation agent type '%#' is not in the navigation settings", agentType.c_str() );
        return nullptr;
    }

    bool SceneNavigationSubsystem::setAgentAreaCost( const hashed_string& agentType, const hashed_string& areaName, float32 cost, bool bAllowed )
    {
        const NavMeshSettings& settings  = getSettings();
        const NavAgentTypeDef* pType     = settings.findAgentType( agentType );
        const optional<uint8>  foundArea = settings.findAreaIndex( areaName );
        if ( pType == nullptr || foundArea.has_value() == false )
        {
            SW_LOG_ERROR_ID( "SceneNavigationSubsystem.AreaCostUnknown", "setAgentAreaCost: agent type '%#' or area '%#' is not in the navigation settings", agentType.c_str(), areaName.c_str() );
            return false;
        }
        const uint8       areaIndex = *foundArea;
        AreaCostOverride* pExisting = nullptr;
        for ( AreaCostOverride& entry : _listAreaCostOverride )
        {
            if ( entry._agentType == pType->_name && entry._areaIndex == areaIndex )
                pExisting = &entry;
        }
        if ( pExisting == nullptr )
        {
            _listAreaCostOverride.push_back( AreaCostOverride{ pType->_name, areaIndex, SW_TRUE, 1.0f } );
            pExisting = &_listAreaCostOverride.back();
        }
        pExisting->_cost     = MathUtil::max( cost, 1.0f ); // Recast 비용은 1 이상이다(보통 땅이 1)
        pExisting->_bAllowed = bAllowed ? SW_TRUE : SW_FALSE;
        if ( NavMeshState* pRuntime = findRuntime( pType->_name ) )
        {
            // 이미 넘긴 경로 요청은 넘길 때의 거름 사본으로 끝난다(`NavPathJob::_filter`). 군중은 진행 중이면 끝난 뒤에 바꾼다.
            applyAreaCostOverrides( pType->_name, pRuntime->_filter );
            waitCrowdUpdates();
            if ( pRuntime->_pCrowd != nullptr )
                pRuntime->_pCrowd->setQueryFilter( pRuntime->_filter );
        }
        return true;
    }

    bool SceneNavigationSubsystem::findAgentAreaCost( const hashed_string& agentType, const hashed_string& areaName, float32& outCost, bool& outbAllowed ) const
    {
        if ( _bSettingsLoaded == SW_FALSE )
            return false;
        const NavMeshSettings& settings  = _settings;
        const NavAgentTypeDef* pType     = settings.findAgentType( agentType );
        const optional<uint8>  foundArea = settings.findAreaIndex( areaName );
        if ( pType == nullptr || foundArea.has_value() == false )
            return false;
        const uint8    areaIndex = *foundArea;
        NavQueryFilter filter    = settings.makeDefaultFilter();
        applyAreaCostOverrides( pType->_name, filter );
        outCost     = filter._arrAreaCost[areaIndex];
        outbAllowed = ( filter._excludeAreaMask & static_cast<uint16>( 1u << areaIndex ) ) == 0;
        return true;
    }

    void SceneNavigationSubsystem::applyAreaCostOverrides( const hashed_string& agentType, NavQueryFilter& inoutFilter ) const
    {
        for ( const AreaCostOverride& entry : _listAreaCostOverride )
        {
            if ( entry._agentType != agentType )
                continue;
            inoutFilter._arrAreaCost[entry._areaIndex] = entry._cost;
            inoutFilter.setAreaAllowed( entry._areaIndex, entry._bAllowed == SW_TRUE );
        }
    }

    NavMeshState* SceneNavigationSubsystem::findRuntime( const hashed_string& agentType ) const
    {
        // 빈 이름은 기본 종류 — 표의 `_defaultAgentType`, 그것도 비면 첫 종류(`NavMeshSettings::findAgentType` 과 같은 규칙).
        const NavAgentTypeDef* pType  = _settings.findAgentType( agentType );
        const hashed_string&   wanted = pType != nullptr ? pType->_name : agentType;
        return VectorUtil::findBy<&NavMeshState::_agentType>( _listRuntime, wanted );
    }

    const NavMeshSurfaceComponent* SceneNavigationSubsystem::findSurface( const hashed_string& agentType )
    {
        const NavMeshSettings& settings    = getSettings();
        const NavAgentTypeDef* pDefault    = settings.findAgentType( hashed_string{} );
        const hashed_string    defaultName = pDefault != nullptr ? pDefault->_name : hashed_string{};
        for ( const NavMeshSurfaceComponent* pSurface : _listSurface )
        {
            if ( pSurface->isActiveInHierarchy() && pSurface->supportsAgentType( agentType, defaultName ) )
                return pSurface;
        }
        return nullptr;
    }

    SceneNavigationSubsystem::CookedInstall SceneNavigationSubsystem::installCooked( NavMeshState& runtime, const NavAgentTypeDef& agentType, uint64 inputHash )
    {
        // 스트리밍 씬은 셀이 반경 안에서만 오르므로 지금 모은 기하가 씬 전체가 아니다 — 전체 입력 해시 대신 타일마다 그 영역의 입력 해시를 타일을 올릴 때 견준다
        // (`updateTileStreaming`). 머리만 읽어 타일을 원점 둘레로 올리고 내린다(언리얼 World Partition 의 내비 데이터 청크).
        const bool                     bStreamTiles = _pManager != nullptr && _pManager->getSubsystem<SceneStreamingSubsystem>().isStreaming();
        const string                   cookedPath   = _pCookedAsset != nullptr ? string{ "(given)" } : NavMeshAsset::makeCookedPath( _sourcePath );
        shared_ptr<const NavMeshAsset> pAsset       = _pCookedAsset;
        // 쿠킹본만 읽는 실행은 런타임에 굽지 않는다(언리얼 `RequiresCookedData` 실행도 내비 데이터를 굽지 않는다). 소스 실행만 경고하고 굽는다.
        const auto reject = [&cookedPath, &agentType]( const utf8* pReason ) -> CookedInstall
        {
            if ( AssetIO::getContentSource() == ContentSource::Cooked )
            {
                SW_LOG_ERROR_ID( "SceneNavigationSubsystem.CookedNavmeshRefused", "Cooked navmesh '%#' (%#) %# - cooked content does not bake at runtime; cook again", cookedPath.c_str(), agentType._name.c_str(),
                                 pReason );
                return CookedInstall::Refused;
            }
            SW_LOG_WARNING_ID( "SceneNavigationSubsystem.CookedNavmeshBakedAtRuntime", "Cooked navmesh '%#' (%#) %# - baking at runtime", cookedPath.c_str(), agentType._name.c_str(), pReason );
            return CookedInstall::Bake;
        };
        // 여기 오는 종류는 표면이 맡는다(`createRuntime`) — 쿠커도 그 종류를 굽는다(`SceneNavigationCooker::cookScene`). 쿠킹본이 없으면 다시 쿠킹하라는 오류다.
        if ( pAsset == nullptr )
        {
            if ( cookedPath.empty() || AssetIO::hasAsset( AssetID{ cookedPath } ) == false )
                return AssetIO::getContentSource() == ContentSource::Cooked ? reject( "is missing" ) : CookedInstall::Bake;
            shared_ptr<NavMeshAsset> pLoaded = make_shared<NavMeshAsset>();
            const bool               bLoaded = bStreamTiles ? pLoaded->loadHeadFromAsset( AssetID{ cookedPath } ) : pLoaded->loadFromAsset( AssetID{ cookedPath } );
            if ( bLoaded == false )
                return reject( "could not be read" );
            pAsset = std::move( pLoaded );
        }
        const NavMeshAssetEntry* pEntry = pAsset->findEntry( agentType._name );
        if ( pEntry == nullptr )
            return reject( "has no entry for this agent type" );
        const bool bInputChanged = bStreamTiles == false && pEntry->_inputHash != inputHash;
        if ( pEntry->_settingsHash != NavMeshSettings::computeAgentTypeHash( agentType ) || bInputChanged )
            return reject( "does not match the scene or the settings" );
        const Stopwatch stopwatch;
        if ( bStreamTiles )
        {
            if ( runtime._pNavMesh->initialize( agentType, _settings, pEntry->_bounds ) == false )
                return reject( "could not be installed" );
            // 걸을 곳이 있는 타일만 자리를 둔다 — 빈 타일은 끼울 것이 없다. 타일은 다음 갱신부터 원점 둘레로 오른다.
            runtime._listStreamTile.clear();
            for ( size_t tileIndex = 0; tileIndex < pEntry->_listTile.size(); ++tileIndex )
            {
                const NavTileData&  tile      = pEntry->_listTile[tileIndex];
                const NavTileRange& range     = pEntry->_listTileRange.size() == pEntry->_listTile.size() ? pEntry->_listTileRange[tileIndex] : NavTileRange{ 0, tile._bytes.size() };
                const bool          bWalkable = pAsset->hasTileBytes() ? tile._bytes.empty() == false : range._size != 0;
                if ( bWalkable == false )
                    continue;
                NavStreamTile streamTile{};
                streamTile._tileX           = tile._tileX;
                streamTile._tileZ           = tile._tileZ;
                streamTile._range           = range;
                streamTile._pMemoryBytes    = pAsset->hasTileBytes() ? &tile._bytes : nullptr;
                streamTile._cookedInputHash = tileIndex < pEntry->_listTileInputHash.size() ? pEntry->_listTileInputHash[tileIndex] : 0; // 0 — 모른다(그 타일은 다시 굽는다)
                runtime._listStreamTile.push_back( std::move( streamTile ) );
            }
            // (Z, X) 순 — 타일 자리 찾기(`NavMeshState::findStreamTile`)가 이분 찾기다. 장애물 캐시의 묶음 순서는 쿠킹본이 약속하지 않는다.
            VectorUtil::sort( runtime._listStreamTile, []( const NavStreamTile& lhs, const NavStreamTile& rhs )
            {
                return lhs._tileZ != rhs._tileZ ? lhs._tileZ < rhs._tileZ : lhs._tileX < rhs._tileX;
            } );
            runtime._clusterGraph         = pEntry->_clusterGraph;
            runtime._pStreamAsset         = pAsset;
            runtime._streamPath           = cookedPath;
            runtime._bounds               = pEntry->_bounds;
            runtime._bFromCooked          = SW_TRUE;
            runtime._bakeStats            = NavMeshBakeStats{};
            runtime._bakeStats._tileCount = static_cast<uint32>( runtime._pNavMesh->getTileGrid().getTileCount() );
            return CookedInstall::Installed;
        }
        if ( runtime._pNavMesh->initialize( agentType, _settings, pEntry->_bounds ) == false ||
             NavMeshAsset::installTiles( *runtime._pNavMesh, pEntry->_listTile ) == false )
            return reject( "could not be installed" );
        runtime._bounds                     = pEntry->_bounds;
        runtime._bFromCooked                = SW_TRUE;
        runtime._bakeStats                  = NavMeshBakeStats{};
        runtime._bakeStats._milliseconds    = static_cast<float64>( stopwatch.getElapsed().toMicroseconds() ) / constant::time::kMicrosecondsPerMillisecond;
        runtime._bakeStats._tileCount       = static_cast<uint32>( runtime._pNavMesh->getTileGrid().getTileCount() );
        runtime._bakeStats._filledTileCount = runtime._pNavMesh->getLoadedTileCount();
        runtime._bakeStats._polygonCount    = runtime._pNavMesh->getPolygonCount();
        return CookedInstall::Installed;
    }

    NavMeshState* SceneNavigationSubsystem::createRuntime( const hashed_string& agentType, NavMeshArrival arrival )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 틱 밖(에디터 굽기 · 경로 질의의 `ensureNavMesh`)에서도 부른다 — 내비메시는 이 서비스의 몫이다
        SW_PROFILE_SCOPE( "GT.Navigation.createNavMesh" );
        const NavAgentTypeDef* pType = resolveAgentType( agentType );
        if ( pType == nullptr || _pManager == nullptr )
            return nullptr;
        NavMeshState* pExisting = findRuntime( pType->_name );
        if ( pExisting != nullptr )
            return pExisting;
        // 마련하다 실패한 종류는 다시 해 보지 않는다 — 갱신마다 기하를 모으고 오류를 남기게 된다.
        for ( const hashed_string& failed : _listFailedAgentType )
        {
            if ( failed == pType->_name )
                return nullptr;
        }

        // 소스 · 쿠킹 실행 모두 표면이 맡는 종류만 내비메시가 있다(언리얼 NavMeshBoundsVolume) — 쿠커가 표면 종류만 구우므로 두 실행이 같은 내비를 본다.
        const NavMeshSurfaceComponent* pSurface = findSurface( pType->_name );
        if ( pSurface == nullptr )
        {
            SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavmeshNoSurface", "Agent type '%#' has no NavMeshSurfaceComponent in this scene - it has no navmesh", pType->_name.c_str() );
            _listFailedAgentType.push_back( pType->_name ); // 표면이 들어오면 `registerSurface` 가 지운다
            return nullptr;
        }

        unique_ptr<NavMeshState> pRuntime = make_unique<NavMeshState>();
        pRuntime->_agentType              = pType->_name;
        pRuntime->_pSurface               = pSurface;
        pRuntime->_filter                 = _settings.makeDefaultFilter();
        applyAreaCostOverrides( pType->_name, pRuntime->_filter );
        const float32 reach     = MathUtil::max( 1.0f, pType->_radius * 4.0f );
        pRuntime->_searchExtent = float3{ reach, MathUtil::max( 1.0f, pType->_height ), reach };

        shared_ptr<NavMeshGeometry> pGeometry        = make_shared<NavMeshGeometry>();
        const uint32                pendingMeshCount = NavGeometryCollector::collectGeometry( SceneIterationKey{}, *_pManager, pRuntime->_pSurface, _settings, _listGeometrySource.getItems(), arrival, *pGeometry );
        // 메시를 아직 읽는 중이다 — 덜 모인 기하로 굽지 않는다(쿠킹본의 입력 해시도 맞지 않는다). 실패가 아니라 다음 갱신이 다시 마련한다.
        if ( pendingMeshCount > 0 )
        {
            _waitingMeshCount += pendingMeshCount;
            return nullptr;
        }
        // 장애물은 종류의 방식(`_obstacleMode`)대로 — 다시 베이크는 덧칠 부피로 타일에 베이크하고, 캐시는 베이크하지 않고 끼운 뒤 캐시 장애물로 넣는다.
        const bool                          bObstacleCache = pType->_obstacleMode == NavObstacleMode::TileCache;
        shared_ptr<vector<NavConvexVolume>> pVolume        = make_shared<vector<NavConvexVolume>>();
        if ( bObstacleCache == false )
            NavTileRebaker::collectObstacleVolumes( _listObstacle, *pVolume );
        pRuntime->_pNavMesh = NavMeshBackend::createNavMesh();

        const uint64        inputHash = pGeometry->computeHash();
        const CookedInstall cooked    = _bIgnoreCooked == false ? installCooked( *pRuntime, *pType, inputHash ) : CookedInstall::Bake;
        if ( cooked == CookedInstall::Refused )
        {
            _listFailedAgentType.push_back( pType->_name );
            return nullptr;
        }
        if ( cooked == CookedInstall::Installed )
        {
            // 쿠킹본에는 장애물이 없다 — 장애물 자리의 타일만 다시 베이크한다.
            pGeometry->rebuildSpatialIndex( MathUtil::max( 1.0f, pRuntime->_pNavMesh->getTileGrid()._tileWorldSize * kNavIndexCellPerTile ) );
            vector<int2> listTile;
            for ( const NavConvexVolume& volume : *pVolume )
            {
                pRuntime->_pNavMesh->collectTilesOverlapping( volume.computeBounds(), listTile );
                for ( const int2& tile : listTile )
                {
                    pRuntime->addDirtyTile( tile );
                }
            }
            SW_LOG_INFO_ID( "SceneNavigationSubsystem.NavmeshLoadedCookedFile", "Navmesh '%#' loaded from the cooked file: %# tiles, %# polygons, %# ms", pType->_name.c_str(), pRuntime->_bakeStats._filledTileCount,
                            pRuntime->_bakeStats._polygonCount, pRuntime->_bakeStats._milliseconds );
        }
        else
        {
            if ( pGeometry->isEmpty() )
                SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavmeshNoGeometryBake", "Navmesh '%#' has no geometry to bake (no visible static meshes or static bodies)", pType->_name.c_str() );
            const AABB bounds = NavGeometryCollector::computeBakeBounds( pRuntime->_pSurface, *pGeometry );
            if ( pRuntime->_pNavMesh->initialize( *pType, _settings, bounds ) == false )
            {
                _listFailedAgentType.push_back( pType->_name );
                return nullptr;
            }
            pRuntime->_bounds = bounds;
            // 못 구운 타일은 그 자리만 비운다 — 다시 굽기(`NavTileRebaker::applyFinishedBakes`)와 같은 정책이고 언리얼 · Recast 도 타일 하나의 실패로 내비메시를 버리지 않는다.
            // 몇 타일이 졌는지는 `bakeAllTiles` 가 남기고 통계(`_failedTileCount`)에 든다. 쿠킹은 구멍 난 내비를 쓰지 않는다(`makeCookedEntry`).
            (void)NavMeshAsset::bakeAllTiles( *pRuntime->_pNavMesh, *pGeometry, pVolume.get(), &pRuntime->_bakeStats );
            SW_LOG_INFO_ID( "SceneNavigationSubsystem.NavmeshBakedTilesPolygons", "Navmesh '%#' baked: %# of %# tiles, %# polygons, %# triangles in, %# ms", pType->_name.c_str(), pRuntime->_bakeStats._filledTileCount,
                            pRuntime->_bakeStats._tileCount, pRuntime->_bakeStats._polygonCount, pGeometry->getTriangleCount(), pRuntime->_bakeStats._milliseconds );
        }
        // 캐시 종류 — 지금 뚫고 있는 장애물을 캐시에 넣는다(쿠킹본 · 런타임 베이크 모두 장애물 없는 층이다). 다음 갱신이 닿은 타일을 층에서 짓는다.
        if ( bObstacleCache )
            NavTileRebaker::addCarvedObstaclesToCache( *pRuntime, _listObstacle );
        // 막힌 링크(닫힌 문)는 새 내비메시에도 막는다.
        for ( const NavMeshLinkComponent* pLink : _listLink )
        {
            if ( pLink->_bLinkEnabled == false )
                pRuntime->_pNavMesh->setOffMeshLinkEnabled( pLink->computeCurrentLinkID(), false );
        }
        pRuntime->_pGeometry = std::move( pGeometry );
        pRuntime->_pVolume   = std::move( pVolume );
        pRuntime->_pCrowd    = pRuntime->_pNavMesh->createCrowd( pType->_maxCrowdAgentCount, MathUtil::max( 1.0f, pType->_radius * 2.0f ) );
        if ( pRuntime->_pCrowd != nullptr )
            pRuntime->_pCrowd->setQueryFilter( pRuntime->_filter );
        _listRuntime.push_back( std::move( pRuntime ) );
        return _listRuntime.back().get();
    }

    NavMeshState* SceneNavigationSubsystem::getOrCreateRuntime( const hashed_string& agentType, NavMeshArrival arrival )
    {
        NavMeshState* pRuntime = findRuntime( agentType );
        return pRuntime != nullptr ? pRuntime : createRuntime( agentType, arrival );
    }

    const INavMesh* SceneNavigationSubsystem::ensureNavMesh( const hashed_string& agentType )
    {
        // 도구 · 테스트 · 쿠킹이 "지금" 마련하는 길이다 — 결과를 그 자리에서 쓰므로 메시를 그 자리에서 읽는다(갱신은 `Defer` 로 기다리지 않는다).
        NavMeshState* pRuntime = getOrCreateRuntime( agentType, NavMeshArrival::Wait );
        return pRuntime != nullptr ? pRuntime->_pNavMesh.get() : nullptr;
    }

    void SceneNavigationSubsystem::collectSurfaceAgentTypes( vector<hashed_string>& outListAgentType ) const
    {
        outListAgentType.clear();
        for ( const NavMeshSurfaceComponent* pSurface : _listSurface )
        {
            if ( pSurface->isActiveInHierarchy() == false )
                continue;
            if ( pSurface->getAgentTypes().empty() )
                outListAgentType.push_back( hashed_string{} );
            for ( const hashed_string& agentType : pSurface->getAgentTypes() )
            {
                outListAgentType.push_back( agentType );
            }
        }
    }

    void SceneNavigationSubsystem::collectBakedAgentTypes( vector<hashed_string>& outListAgentType ) const
    {
        outListAgentType.clear();
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            outListAgentType.push_back( pRuntime->_agentType );
        }
    }

    uint32 SceneNavigationSubsystem::rebakeAllNavMeshes()
    {
        SW_PROFILE_SCOPE( "GT.Navigation.rebakeAll" );
        vector<hashed_string> listAgentType;
        collectBakedAgentTypes( listAgentType );
        vector<hashed_string> listSurfaceAgentType;
        collectSurfaceAgentTypes( listSurfaceAgentType );
        listAgentType.insert( listAgentType.end(), listSurfaceAgentType.begin(), listSurfaceAgentType.end() );
        onSceneCleared();
        _listFailedAgentType.clear();
        _bIgnoreCooked = SW_TRUE;
        for ( const hashed_string& agentType : listAgentType )
        {
            (void)ensureNavMesh( agentType ); // 모르는 종류 · 기하 없음은 ensureNavMesh 가 이미 남긴다 — 센 수가 말해 준다
        }
        _bIgnoreCooked = SW_FALSE;
        return static_cast<uint32>( _listRuntime.size() );
    }

    bool SceneNavigationSubsystem::makeCookedEntry( const hashed_string& agentType, NavMeshAssetEntry& outEntry )
    {
        outEntry                            = NavMeshAssetEntry{};
        const INavMesh* pNavMesh            = ensureNavMesh( agentType );
        NavMeshState*   pRuntime            = findRuntime( agentType );
        const bool      bRuntimeUnavailable = pNavMesh == nullptr || pRuntime == nullptr || pRuntime->_pGeometry == nullptr;
        if ( bRuntimeUnavailable )
            return false;
        // 런타임은 못 구운 타일을 비운 채 쓰지만 쿠킹본은 배포본이 그대로 읽는다 — 구멍 난 쿠킹본을 쓰지 않는다(타일 수는 `bakeAllTiles` 가 남겼다).
        if ( pRuntime->_bakeStats._failedTileCount > 0 )
            return false;
        outEntry._agentType    = pRuntime->_agentType;
        outEntry._settingsHash = NavMeshSettings::computeAgentTypeHash( pNavMesh->getAgentType() );
        outEntry._inputHash    = pRuntime->_pGeometry->computeHash();
        outEntry._bounds       = pRuntime->_bounds;
        pNavMesh->collectTiles( outEntry._listTile );
        // 타일마다 그 베이크 영역의 입력 해시 — 스트리밍 씬이 타일을 올릴 때 런타임 기하와 견주어 다른 타일만 다시 굽는다.
        outEntry._listTileInputHash.reserve( outEntry._listTile.size() );
        for ( const NavTileData& tile : outEntry._listTile )
        {
            outEntry._listTileInputHash.push_back( pRuntime->_pGeometry->computeRegionHash( pNavMesh->computeTileBakeRegion( tile._tileX, tile._tileZ ) ) );
        }
        // 모든 타일이 끼워진 지금의 대략 그래프 — 스트리밍 씬이 오르지 않은 구역을 지나는 먼 경로를 이것으로 정한다(`NavStreamRoute`).
        return pNavMesh->collectClusterGraph( outEntry._clusterGraph );
    }

    const INavMesh* SceneNavigationSubsystem::findNavMesh( const hashed_string& agentType ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        return pRuntime != nullptr ? pRuntime->_pNavMesh.get() : nullptr;
    }

    INavCrowd* SceneNavigationSubsystem::findCrowd( const hashed_string& agentType ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        return pRuntime != nullptr ? pRuntime->_pCrowd.get() : nullptr;
    }

    const NavMeshBakeStats* SceneNavigationSubsystem::findBakeStats( const hashed_string& agentType ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        return pRuntime != nullptr ? &pRuntime->_bakeStats : nullptr;
    }

    bool SceneNavigationSubsystem::isLoadedFromCooked( const hashed_string& agentType ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        return pRuntime != nullptr && pRuntime->_bFromCooked;
    }

    NavPathStatus SceneNavigationSubsystem::findPath( const hashed_string& agentType, const float3& start, const float3& end, NavPath& outPath ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
        {
            outPath = NavPath{};
            return NavPathStatus::Failed;
        }
        return findPath( agentType, start, end, pRuntime->_filter, outPath );
    }

    NavPathStatus SceneNavigationSubsystem::findPath( const hashed_string& agentType, const float3& start, const float3& end, const NavQueryFilter& filter,
                                                      NavPath& outPath ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
        {
            outPath = NavPath{};
            return NavPathStatus::Failed;
        }
        const WorldOrigin&  origin = _pManager->getWorldOrigin();
        const NavPathStatus status = pRuntime->_pNavMesh->findPath( origin.toAbsolute( start ), origin.toAbsolute( end ), pRuntime->_searchExtent, filter, outPath );
        makePathLocal( outPath );
        return status;
    }

    NavPathStatus SceneNavigationSubsystem::findStreamingPath( const hashed_string& agentType, const float3& start, const float3& end, NavPath& outPath ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
        {
            outPath = NavPath{};
            return NavPathStatus::Failed;
        }
        const WorldOrigin&  origin = _pManager->getWorldOrigin();
        const NavPathStatus status = NavStreamRoute::findPath( *pRuntime, origin.toAbsolute( start ), origin.toAbsolute( end ), pRuntime->_searchExtent, pRuntime->_filter, outPath );
        makePathLocal( outPath );
        return status;
    }

    void SceneNavigationSubsystem::collectStreamStats( vector<NavStreamStats>& outListStats ) const
    {
        outListStats.clear();
        for ( size_t runtimeIndex = 0; runtimeIndex < _listRuntime.size(); ++runtimeIndex )
        {
            const NavMeshState& runtime = *_listRuntime[runtimeIndex];
            NavStreamStats      stats{};
            stats._agentType        = runtime._agentType;
            stats._clusterCount     = static_cast<uint32>( runtime._clusterGraph.getClusterList().size() );
            stats._clusterEdgeCount = static_cast<uint32>( runtime._clusterGraph.getEdges().size() );
            stats._streamTileCount  = static_cast<uint32>( runtime._listStreamTile.size() );
            stats._replanCount      = runtime._routeReplanCount;
            for ( const NavStreamTile& tile : runtime._listStreamTile )
            {
                stats._loadedTileCount += tile._state == AsyncLoadState::Ready ? 1u : 0u;
                stats._loadingTileCount += tile._state == AsyncLoadState::Pending ? 1u : 0u;
                stats._failedTileCount += tile._state == AsyncLoadState::Failed ? 1u : 0u;
            }
            for ( const NavMeshAgentComponent* pAgent : _listAgent )
            {
                if ( pAgent->_crowdIndex != runtimeIndex )
                    continue;
                stats._coarseRouteAgentCount += pAgent->isFollowingCoarseRoute() ? 1u : 0u;
                stats._virtualAgentCount += pAgent->isInVirtualMove() ? 1u : 0u;
            }
            outListStats.push_back( stats );
        }
    }

    NavPathTicket SceneNavigationSubsystem::requestPath( const hashed_string& agentType, const float3& start, const float3& end )
    {
        NavPathJob job;
        job._agentType = agentType;
        job._start     = _pManager->getWorldOrigin().toAbsolute( start ); // 풀이는 절대 자리에서 한다 — 원점이 그 사이 옮겨져도 같은 길이다
        job._end       = _pManager->getWorldOrigin().toAbsolute( end );
        return _pathQueue.request( std::move( job ) );
    }

    NavPathTicket SceneNavigationSubsystem::requestPath( const hashed_string& agentType, const float3& start, const float3& end, const NavQueryFilter& filter )
    {
        NavPathJob job;
        job._agentType     = agentType;
        job._start         = _pManager->getWorldOrigin().toAbsolute( start );
        job._end           = _pManager->getWorldOrigin().toAbsolute( end );
        job._filter        = filter;
        job._bCustomFilter = true;
        return _pathQueue.request( std::move( job ) );
    }

    PathRequestState SceneNavigationSubsystem::takePathResult( NavPathTicket& inoutTicket, NavPath& outPath )
    {
        NavPathJob             job;
        const PathRequestState state = _pathQueue.takeResult( inoutTicket, job );
        if ( state == PathRequestState::Ready )
        {
            outPath = std::move( job._path );
            makePathLocal( outPath );
        }
        return state;
    }

    bool SceneNavigationSubsystem::findNearestPoint( const hashed_string& agentType, const float3& position, NavLocation& outLocation ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
            return false;
        const WorldOrigin& origin = _pManager->getWorldOrigin();
        if ( pRuntime->_pNavMesh->findNearestPoint( origin.toAbsolute( position ), pRuntime->_searchExtent, pRuntime->_filter, outLocation ) == false )
            return false;
        outLocation._position = origin.toLocal( outLocation._position );
        return true;
    }

    bool SceneNavigationSubsystem::raycast( const hashed_string& agentType, const float3& start, const float3& end, NavRaycastHit& outHit ) const
    {
        const NavMeshState* pRuntime = findRuntime( agentType );
        if ( pRuntime == nullptr )
            return false;
        const WorldOrigin& origin = _pManager->getWorldOrigin();
        if ( pRuntime->_pNavMesh->raycast( origin.toAbsolute( start ), origin.toAbsolute( end ), pRuntime->_searchExtent, pRuntime->_filter, outHit ) == false )
            return false;
        outHit._position = origin.toLocal( outHit._position );
        return true;
    }

    uint32 SceneNavigationSubsystem::getPendingTileCount() const
    {
        uint32 count = 0;
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            count += static_cast<uint32>( pRuntime->_listDirtyTile.size() + pRuntime->_listJob.size() );
        }
        return count + _tileRebaker.getPendingAreaCount();
    }

    void SceneNavigationSubsystem::update( GameSeconds deltaTime )
    {
        const bool bAnything = _listAgent.empty() == false || _listObstacle.empty() == false || _listSurface.empty() == false || _listRuntime.empty() == false ||
                               _listLink.empty() == false;
        _waitingMeshCount = 0; // 이번 갱신에 미룬 마련만 센다(사라진 표면 · 에이전트의 옛 기다림이 남지 않게)
        SW_PROFILE_SCOPE( "GT.Navigation.tick" );
        // ⓪ 지난 프레임에 넘긴 경로 질의를 수확한다 — 내비메시가 없어도 돈다(요청자는 `Failed` 결과를 받아야 기다림이 끝난다).
        const NavMeshWriteAccess access = completeNavMeshReads();
        if ( bAnything == false || _pManager == nullptr )
        {
            launchPathRequests();
            return;
        }
        // 플레이 중이면 표면이 맡은 종류를 마련한다(처음 쓸 때 — 쿠킹본이 맞으면 읽고 아니면 베이크한다).
        if ( _pManager->hasBegunPlay() )
        {
            // 있게만 한다 — 모르는 종류 · 기하 없음은 createRuntime 이 이미 남긴다. 메시를 읽는 중이면 다음 갱신이 다시 마련한다(게임 스레드가 디스크를 기다리지 않는다).
            collectSurfaceAgentTypes( _listSurfaceAgentTypeScratch );
            for ( const hashed_string& agentType : _listSurfaceAgentTypeScratch )
            {
                (void)getOrCreateRuntime( agentType, NavMeshArrival::Defer );
            }
        }
        // 순서에 뜻이 있다 — 끝난 타일 끼우기는 읽는 워커가 없는 이 자리(⓪ 의 증표)에서만, 새 일(베이크 · 경로 질의 · 군중)은 끼운 뒤에 넘긴다.
        _tileRebaker.updateObstacles( _listRuntime, _listObstacle, getSettings()._obstacleMoveThreshold );
        processDirtyAreas( NavMeshArrival::Defer );
        updateTileStreaming( access );
        if ( _bFinishTileJobs == SW_TRUE )
        {
            // 키를 뜨거나 입힌 뒤에는 재베이크 줄과 장애물 캐시 줄을 그 자리에서 비운다(`_bFinishTileJobs`). 메시를 읽느라 마련이 밀렸거나 영역이 남았으면 표시를 두고 다음 갱신이 다시 비운다.
            finishTileJobs( access, NavMeshArrival::Defer );
            _bFinishTileJobs = _waitingMeshCount > 0 || _tileRebaker.getPendingAreaCount() > 0 ? SW_TRUE : SW_FALSE;
        }
        else
        {
            _tileRebaker.applyFinishedBakes( _listRuntime, access );
            NavTileRebaker::updateObstacleCaches( _listRuntime, deltaTime.count(), access ); // 캐시 종류는 장애물 요청을 층에서 바로 짓는다(끼우기와 같은 자리)
        }
        applyLinkStates( access );
        NavTileRebaker::launchTileBakes( _listRuntime, _settings._maxConcurrentTileBakeCount );
        syncAgentsIntoCrowds();
        launchPathRequests();
        launchCrowdUpdates( deltaTime );
    }

    void SceneNavigationSubsystem::launchPathRequests()
    {
        // 한 갱신의 경로 일은 설정의 상한까지다 — 몰린 요청이 한 프레임을 붙들지 않고 다음 갱신으로 넘어간다(요청 순서는 그대로).
        _pathQueue.launch( "NavPathQuery", engine::isEveryEngineSubsystemBound() ? &engine::getSubsystem<TaskSubsystem>() : nullptr, getSettings()._maxPathRequestsPerUpdate );
    }

    NavMeshWriteAccess SceneNavigationSubsystem::completeNavMeshReads()
    {
        waitCrowdUpdates();
        return NavMeshWriteAccess{ _pathQueue.complete() };
    }

    void SceneNavigationSubsystem::processDirtyAreas( NavMeshArrival arrival )
    {
        _tileRebaker.processDirtyAreas( _listRuntime, _listObstacle, *_pManager, _settings, _listGeometrySource.getItems(), arrival );
    }

    void SceneNavigationSubsystem::updateTileStreaming( const NavMeshWriteAccess& /*access*/ )
    {
        if ( _pManager == nullptr )
            return;
        const SceneStreamingSubsystem& streaming = _pManager->getSubsystem<SceneStreamingSubsystem>();
        if ( streaming.isStreaming() == false )
            return;
        const span<const StreamingSource> listSource       = streaming.getActiveSources();
        const float32                     unloadMargin     = streaming.getUnloadMargin();
        const bool                        bFinishEachFrame = engine::getRunPolicy().shouldFinishAssetJobsEachFrame();

        // 셀이 오르내렸으면 그 구역의 입력이 바뀌었다 — 기하를 다시 모으고 닿은 타일의 입력 해시를 다시 잰다(언리얼 내비 타일 무효화).
        vector<StreamingCellBounds> listChangedBounds;
        const uint64                changeSerial = streaming.getChangeSerial();
        if ( changeSerial != _streamingChangeSerial )
            streaming.collectBoundsChangedSince( _streamingChangeSerial, listChangedBounds );
        bool       bChangeConsumed     = true;
        const auto overlapsChangedCell = [&listChangedBounds]( const AABB& region )
        {
            for ( const StreamingCellBounds& bounds : listChangedBounds )
            {
                const bool bOverlapsX = bounds._minX <= region._max._x && bounds._maxX >= region._min._x;
                const bool bOverlapsZ = bounds._minZ <= region._max._z && bounds._maxZ >= region._min._z;
                if ( bOverlapsX && bOverlapsZ )
                    return true;
            }
            return false;
        };

        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            NavMeshState& runtime = *pRuntime;
            if ( runtime._listStreamTile.empty() )
                continue;
            const NavTileGrid& grid = runtime._pNavMesh->getTileGrid();

            bool bGeometryRefreshed = false;
            if ( listChangedBounds.empty() == false )
            {
                shared_ptr<NavMeshGeometry> pGeometry        = make_shared<NavMeshGeometry>();
                const uint32                pendingMeshCount = NavGeometryCollector::collectGeometry( SceneIterationKey{}, *_pManager, runtime._pSurface, _settings, _listGeometrySource.getItems(),
                                                                                                      NavMeshArrival::Defer, *pGeometry );
                if ( pendingMeshCount > 0 )
                {
                    bChangeConsumed = false; // 오른 셀의 메시를 아직 읽는 중이다 — 덜 모인 기하로 재지 않고 다음 갱신에 다시 모은다
                }
                else
                {
                    pGeometry->rebuildSpatialIndex( MathUtil::max( 1.0f, grid._tileWorldSize * kNavIndexCellPerTile ) );
                    runtime._pGeometry = std::move( pGeometry ); // 다시 베이크는 이 지금 기하를 읽는다(옛 일은 옛 사본을 끝까지 읽는다)
                    bGeometryRefreshed = true;
                }
            }

            // 쿠킹본 타일을 구간으로 읽기 시작한다 — 메모리 쿠킹본이면 그 자리에서 결과를 채운다. IO 우선순위는 그 자리 셀의 우선순위다(셀 읽기와 같은 값).
            const auto startCookedRead = [&runtime]( NavStreamTile& tile, Priority priority ) -> bool
            {
                if ( tile._pMemoryBytes != nullptr )
                {
                    tile._pRead                   = make_shared<NavStreamTile::Read>();
                    tile._pRead->getValueToFill() = *tile._pMemoryBytes;
                    tile._pRead->publish( AsyncLoadState::Ready );
                    return true;
                }
                const shared_ptr<NavStreamTile::Read> pRead = make_shared<NavStreamTile::Read>();
                tile._readHandle                            = AssetIO::readBinaryAssetAsync( AssetID{ runtime._streamPath }, ByteRange{ tile._range._offset, tile._range._size }, priority,
                                                                                             SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [pRead]( bool bSuccess, vector<uint8>& bytes )
                                           {
                    if ( bSuccess )
                        pRead->getValueToFill().swap( bytes );
                    pRead->publish( bSuccess ? AsyncLoadState::Ready : AsyncLoadState::Failed );
                } ) );
                if ( tile._readHandle.isValid() == false )
                {
                    SW_LOG_ERROR_ID( "SceneNavigationSubsystem.NavTileReadNotStarted", "Navmesh '%#' could not start reading tile (%#, %#) from '%#' - it stays out", runtime._agentType.c_str(), tile._tileX,
                                     tile._tileZ, runtime._streamPath.c_str() );
                    return false;
                }
                tile._pRead = pRead;
                return true;
            };
            // 타일의 입력이 쿠킹 때와 같으면 쿠킹본 타일을 읽고, 다르면 그 타일만 지금 기하로 다시 굽는다(이웃 타일은 쿠킹본 그대로).
            const WorldOrigin& worldOrigin      = _pManager->getWorldOrigin();
            const auto         resolveTileInput = [&runtime, &startCookedRead, &streaming, &worldOrigin]( NavStreamTile& tile, const AABB& region )
            {
                const Priority priority = streaming.computePriorityAt( worldOrigin.toLocal( region.getCenter() ) ); // 타일은 절대, 묻는 자리는 로컬이다
                tile._geometryHash      = runtime._pGeometry != nullptr ? runtime._pGeometry->computeRegionHash( region ) : 0;
                if ( tile._cookedInputHash != 0 && tile._geometryHash == tile._cookedInputHash )
                {
                    tile._state = startCookedRead( tile, priority ) ? AsyncLoadState::Pending : AsyncLoadState::Failed;
                    return;
                }
                tile._state = AsyncLoadState::Ready; // 자리는 끼운 것으로 친다 — 다시 베이크 결과를 받는다
                runtime.addDirtyTile( int2{ tile._tileX, tile._tileZ } );
            };

            for ( NavStreamTile& tile : runtime._listStreamTile )
            {
                // 타일의 XZ 사각형과 원점 사이 거리를 원점마다 그 반경과 잰다 — 셀과 같은 재기(`StreamingCellGrid::computeCellDistanceSquared` · 원점 반경)다.
                const AABB tileBounds = grid.computeTileBounds( tile._tileX, tile._tileZ, 0.0f, 0.0f );
                bool       bInLoad    = false;
                bool       bInKeep    = false; // 어느 원점이든 (반경 + 여유) 안이면 내리지 않는다
                for ( const StreamingSource& source : listSource )
                {
                    const float32 dx              = MathUtil::max( MathUtil::max( tileBounds._min._x - source._position._x, 0.0f ), source._position._x - tileBounds._max._x );
                    const float32 dz              = MathUtil::max( MathUtil::max( tileBounds._min._z - source._position._z, 0.0f ), source._position._z - tileBounds._max._z );
                    const float32 distanceSquared = dx * dx + dz * dz;
                    const float32 keepRadius      = source._loadingRadius + unloadMargin;
                    bInLoad                       = bInLoad || distanceSquared <= source._loadingRadius * source._loadingRadius;
                    bInKeep                       = bInKeep || distanceSquared <= keepRadius * keepRadius;
                }
                const int2 tileCoord{ tile._tileX, tile._tileZ };
                if ( bInKeep == false )
                {
                    // 실패한 타일도 `Idle` 로 돌린다. 남겨 두면 반경에 다시 들어와도 `Idle && bInLoad` 에 걸리지 않아 그 세션 내내 다시 읽지 않는다.
                    // 끼우기가 실패하면 옛 타일이 남아 있을 수 있어(`INavMesh::replaceTile`) 실패한 자리도 뺀다.
                    if ( tile._state != AsyncLoadState::Idle )
                    {
                        if ( tile._state == AsyncLoadState::Pending )
                            (void)tile._readHandle.cancel(); // 결과는 완료 콜백이 쥔 사본과 함께 사라진다
                        tile._pRead.reset();
                        tile._readHandle = AsyncReadHandle{};
                        // 바이트가 빈 타일은 그 자리를 뺀다(`dtNavMesh::removeTile`) — 그 구역의 질의 · 군중은 "경로 없음" 이 된다. 끼운 적 없는 자리면 할 일이 없다.
                        NavTileData removal{};
                        removal._tileX = tile._tileX;
                        removal._tileZ = tile._tileZ;
                        if ( runtime._pNavMesh->replaceTile( removal ) == false )
                        {
                            SW_LOG_ERROR_ID( "SceneNavigationSubsystem.NavTileNotUnloaded", "Navmesh '%#' could not unload tile (%#, %#) - the old tile stays in the navmesh", runtime._agentType.c_str(), tile._tileX,
                                             tile._tileZ );
                        }
                        tile._geometryHash = 0;
                        tile._state        = AsyncLoadState::Idle;
                    }
                    continue;
                }
                const AABB region        = runtime._pNavMesh->computeTileBakeRegion( tile._tileX, tile._tileZ );
                const bool bRefreshReady = tile._state == AsyncLoadState::Ready && bGeometryRefreshed;
                if ( tile._state == AsyncLoadState::Idle && bInLoad )
                {
                    resolveTileInput( tile, region );
                }
                else if ( bRefreshReady && overlapsChangedCell( region ) )
                {
                    // 오르내린 셀이 이 타일 영역에 닿았다 — 입력이 바뀌었으면 다시 정한다(같으면 그대로 둔다).
                    if ( runtime._pGeometry->computeRegionHash( region ) != tile._geometryHash )
                        resolveTileInput( tile, region );
                }
                if ( tile._state != AsyncLoadState::Pending )
                    continue;
                if ( bFinishEachFrame && tile._readHandle.isValid() )
                    tile._readHandle.wait();
                const AsyncLoadState readState = tile._pRead->getState();
                if ( readState == AsyncLoadState::Pending )
                    continue;
                NavTileData install{};
                install._tileX = tile._tileX;
                install._tileZ = tile._tileZ;
                install._bytes = std::move( tile._pRead->getValue() );
                tile._pRead.reset();
                tile._readHandle = AsyncReadHandle{};
                if ( readState != AsyncLoadState::Ready || runtime._pNavMesh->replaceTile( install ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneNavigationSubsystem.NavTileStreamFailed", "Navmesh '%#' could not stream in tile (%#, %#) - it stays out", runtime._agentType.c_str(), tile._tileX, tile._tileZ );
                    tile._state = AsyncLoadState::Failed;
                    continue;
                }
                tile._state = AsyncLoadState::Ready;
                // 쿠킹본에는 장애물이 없다 — 끼운 타일에 닿는 장애물이 있으면 그 타일을 다시 베이크한다(쿠킹본을 처음 끼울 때와 같다).
                if ( runtime._pVolume == nullptr )
                    continue;
                vector<int2> listTouched;
                for ( const NavConvexVolume& volume : *runtime._pVolume )
                {
                    runtime._pNavMesh->collectTilesOverlapping( volume.computeBounds(), listTouched );
                    for ( const int2& touched : listTouched )
                    {
                        if ( touched._x == tileCoord._x && touched._y == tileCoord._y )
                            runtime.addDirtyTile( tileCoord );
                    }
                }
            }
        }
        if ( bChangeConsumed )
            _streamingChangeSerial = changeSerial;
    }

    void SceneNavigationSubsystem::flushTileBakes()
    {
        const NavMeshWriteAccess access = completeNavMeshReads();
        _tileRebaker.updateObstacles( _listRuntime, _listObstacle, getSettings()._obstacleMoveThreshold );
        finishTileJobs( access, NavMeshArrival::Wait ); // 그 자리에서 끝내는 길이다(테스트 · 쿠킹). 메시를 기다려 영역도 남지 않는다
    }

    void SceneNavigationSubsystem::finishTileJobs( const NavMeshWriteAccess& access, NavMeshArrival arrival )
    {
        // 영역은 세지 않는다. `Defer` 면 메시를 읽는 동안 영역이 남아 반복이 끝나지 않는다(남은 영역은 부른 쪽이 본다).
        const auto countRuntimeTiles = [this]()
        {
            size_t count = 0;
            for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
            {
                count += pRuntime->_listDirtyTile.size() + pRuntime->_listJob.size();
            }
            return count;
        };
        processDirtyAreas( arrival );
        while ( countRuntimeTiles() > 0 )
        {
            NavTileRebaker::launchTileBakes( _listRuntime, _settings._maxConcurrentTileBakeCount );
            NavTileRebaker::waitForAllBakes( _listRuntime );
            _tileRebaker.applyFinishedBakes( _listRuntime, access );
            processDirtyAreas( arrival );
        }
        NavTileRebaker::finishObstacleCaches( _listRuntime, access ); // 장애물 캐시는 갱신마다 타일 하나를 짓는다(Detour 가 비용을 프레임에 나눈다). 다 지을 때까지 돈다
    }

    void SceneNavigationSubsystem::syncAgentsIntoCrowds()
    {
        if ( _listAgent.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.agents" );
        // 키 복원이 기록 쪽 슬롯에 다시 넣는 에이전트를 먼저 넣고(`NavAgentCrowdSync::syncAgentIntoCrowd`), 나머지는 등록 차례로 뒤에 넣는다.
        // 같은 갱신에 새로 든 에이전트가 빈 첫 슬롯을 받아 복원할 슬롯을 먼저 차지하지 않게 한다.
        bool bRestoredSlot = false;
        for ( const NavMeshAgentComponent* pAgent : _listAgent )
        {
            bRestoredSlot = bRestoredSlot || pAgent->_pendingCrowdSlot != NavigationConstant::kInvalidAgentID;
        }
        vector<NavMeshAgentComponent*> listRestoreOrder;
        if ( bRestoredSlot )
        {
            listRestoreOrder = _listAgent;
            VectorUtil::sort<SortStability::Stable>( listRestoreOrder, []( const NavMeshAgentComponent* pLhs, const NavMeshAgentComponent* pRhs )
            { return pLhs->computeCrowdRestoreOrder() < pRhs->computeCrowdRestoreOrder(); } );
        }
        const vector<NavMeshAgentComponent*>& listSync = bRestoredSlot ? listRestoreOrder : _listAgent;
        for ( size_t agentIndex = 0; agentIndex < listSync.size(); ++agentIndex )
        {
            NavMeshAgentComponent& agent = *listSync[agentIndex];
            if ( NavMeshState::isLive( agent ) == false )
            {
                releaseAgent( &agent );
                continue;
            }
            NavMeshState* pRuntime = agent._crowdIndex < _listRuntime.size() ? _listRuntime[agent._crowdIndex].get() : nullptr;
            if ( pRuntime == nullptr )
                pRuntime = getOrCreateRuntime( agent._agentType, NavMeshArrival::Defer );
            // 기하의 메시를 아직 읽는 중이라 마련을 미뤘다 — 실패로 두지 않고 다음 갱신에 다시 마련한다(목적지는 그대로 기다린다).
            if ( pRuntime == nullptr && _waitingMeshCount > 0 )
                continue;
            if ( pRuntime == nullptr || pRuntime->_pCrowd == nullptr )
            {
                if ( agent._bHasDestination == SW_TRUE )
                    agent._moveStatus = NavMoveStatus::Failed;
                continue;
            }
            NavAgentCrowdSync::syncAgentIntoCrowd( agent, *pRuntime, _listRuntime );
        }
    }

    void SceneNavigationSubsystem::launchCrowdUpdates( GameSeconds deltaTime )
    {
        if ( _listAgent.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.launchCrowd" );
        _crowdDeltaTime       = deltaTime.count();
        _bCrowdUpdateLaunched = SW_TRUE;
        const bool bWorkers   = engine::isEveryEngineSubsystemBound();
        // 종류 하나의 군중은 일 하나가 통째로 진행한다(Detour 군중은 안에서 나누지 않는다) — 종류끼리는 서로 모르므로 같이 돈다. 결과는 스레드 수와 상관없다.
        for ( const unique_ptr<NavMeshState>& pRuntime : _listRuntime )
        {
            if ( pRuntime->_pCrowd == nullptr || pRuntime->_pCrowd->getActiveAgentCount() == 0 )
                continue;
            pRuntime->_crowdDeltaTime = deltaTime.count();
            if ( bWorkers == false )
            {
                pRuntime->updateCrowd(); // 워커가 없으면(테스트 · 도구) 지금 진행한다 — 쓰기는 그래도 ⑥ 이다
                continue;
            }
            TaskSubsystem& taskManager = engine::getSubsystem<TaskSubsystem>();
            TaskHandle     task        = taskManager.emplaceTask( "NavCrowdUpdate", SW_DELEGATE_METHOD( TaskDelegate, &NavMeshState::updateCrowd, pRuntime.get() ) );
            taskManager.addToStage( _crowdStage, task, "NavCrowdUpdate" );
            task.submit();
            _bCrowdTasksInFlight = SW_TRUE;
        }
    }

    void SceneNavigationSubsystem::waitCrowdUpdates()
    {
        if ( _bCrowdTasksInFlight == SW_FALSE )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.waitCrowd" );
        engine::getSubsystem<TaskSubsystem>().waitStage( _crowdStage, "SceneNavigationSubsystem" );
        _bCrowdTasksInFlight = SW_FALSE;
    }

    void SceneNavigationSubsystem::completeFrameJob()
    {
        if ( _bCrowdUpdateLaunched == SW_FALSE )
            return;
        SW_PROFILE_SCOPE( "GT.Navigation.writeAgents" );
        waitCrowdUpdates();
        _bCrowdUpdateLaunched = SW_FALSE;
        _listAgentTransformWrite.clear();
        _listWrittenAgent.clear();
        for ( NavMeshAgentComponent* pAgent : _listAgent )
        {
            const bool bWritten = pAgent->_crowdAgentID != NavigationConstant::kInvalidAgentID && pAgent->_crowdIndex < _listRuntime.size() &&
                                  NavAgentCrowdSync::writeAgentResult( *pAgent, *_listRuntime[pAgent->_crowdIndex], _crowdDeltaTime, _listAgentTransformWrite );
            if ( bWritten )
                _listWrittenAgent.push_back( pAgent );
        }
        // 부모 없는 에이전트의 자리 · 회전은 한 번에 적용하고 펼친다(물리 `ScenePhysicsSubsystem::applyPoseWrites` 와 같은 길) — 쓴 번호를 펼친 뒤 읽어 에이전트마다 월드를 따로 합성하지 않는다.
        if ( _listAgentTransformWrite.empty() == false )
            (void)_pManager->applyTransformBatch( _listAgentTransformWrite.data(), static_cast<uint32>( _listAgentTransformWrite.size() ) );
        if ( _listWrittenAgent.empty() == false && _pManager->hasDirtySceneTransforms() )
            _pManager->flushSceneTransforms();
        for ( NavMeshAgentComponent* pAgent : _listWrittenAgent )
        {
            NavAgentCrowdSync::recordWrittenTransform( *pAgent );
        }
    }

    void SceneNavigationSubsystem::drawDebug( IPhysicsDebugRenderer& renderer, uint32 flags ) const
    {
        NavDebugView::drawLines( renderer, flags, _pManager->getWorldOrigin(), _listRuntime, _listObstacle, _listAgent );
    }

    void SceneNavigationSubsystem::updateDebugView( bool bShown )
    {
        if ( _pManager == nullptr )
            return;
        _debugView.updateSolidView( *_pManager, bShown, _listRuntime, _listAgent );
    }

    AABB SceneNavigationSubsystem::computeBakeBounds( const NavMeshSurfaceComponent* pSurface, const NavMeshGeometry& geometry )
    {
        return NavGeometryCollector::computeBakeBounds( pSurface, geometry );
    }

    void SceneNavigationSubsystem::collectGeometry( const SceneIterationKey& key, GameObjectManager& manager, const NavMeshSurfaceComponent* pSurface, const NavMeshSettings& settings,
                                                    const vector<INavGeometrySource*>& listSource, NavMeshGeometry& outGeometry )
    {
        // 쿠킹이 쓰는 길이다 — 런타임 베이크와 같은 기하(입력 해시)를 그 자리에서 내야 하므로 메시를 기다린다(`Wait` 는 늘 0 을 돌려준다).
        (void)NavGeometryCollector::collectGeometry( key, manager, pSurface, settings, listSource, NavMeshArrival::Wait, outGeometry );
    }
} // namespace sw
