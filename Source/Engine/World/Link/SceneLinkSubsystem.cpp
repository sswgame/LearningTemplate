#include "pch.h"

#include "Engine/World/Link/SceneLinkSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Link/SceneLinkStraddleComponent.h"
#include "Engine/World/Link/SceneLinkViewComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/Component/SubLevelEnvironmentComponent.h"
#include "Engine/World/Object/Component/SubLevelMemberComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"
#include "Engine/World/Significance/SignificanceSubsystem.h"

namespace sw
{
    // 틱 앞의 게임 스레드 자리다 — 로딩 전환이 몸을 옮기고(자리 · 든 세계) 하위 레벨 요청은 그 프레임 끝(`DestroyPost`)이 처리한다.
    SW_SCENE_SUBSYSTEM( SceneLinkSubsystem, FrameSystems, SceneFrameAccess::make( SceneDataTypeSet{ SceneDataType::Structure, SceneDataType::Transform }, SceneDataTypeSet{}, SceneDataTypeSet{} ) )

    namespace
    {
        struct SceneLinkSubsystemInternal
        {
            static constexpr int32 kWorldBudget    = 4;
            static constexpr int32 kMaxWorldBudget = 64;
        };
    } // namespace

    SW_GLOBAL_VARIABLE_RANGE( int32, gv_linkWorldBudget, SceneLinkSubsystemInternal::kWorldBudget, "링크가 함께 올려 두는 세계 수의 상한 (누가 든 세계는 넘어도 남긴다)", 0,
                              SceneLinkSubsystemInternal::kMaxWorldBudget );

    SceneLinkSubsystem::SceneLinkSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _heldList{}
        , _sources{}
        , _requests{}
        , _links{}
        , _openDoors{}
        , _streamingSources{}
        , _clocks{}
        , _declaredScales{}
        , _bFedSources{ SW_FALSE }
    {
    }

    void SceneLinkSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        const SceneSubsystem* const pSceneManager = engine::EngineScopeUtil::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr || pSceneManager->isWorldPlaying() == false )
            return;
        for ( const unique_ptr<Scene>& scene : pSceneManager->getLoadedScenes() )
        {
            if ( scene->getObjectManager() == &_manager )
            {
                advance( *scene );
                return;
            }
        }
    }

    void SceneLinkSubsystem::onSceneCleared()
    {
        _heldList.clear();
        _sources.clear();
        _requests.clear();
        _links.clear();
        _streamingSources.clear();
        for ( const SubLevelClock& entry : _clocks )
        {
            _manager.getTimeClocks().removeClock( entry._clock );
        }
        _clocks.clear();
        _declaredScales.clear();
        _bFedSources = SW_FALSE;
    }

    void SceneLinkSubsystem::applyStraddles()
    {
        _openDoors.clear();
        for ( const LinkFrame& frame : _links )
        {
            if ( frame._pLink->_state == SceneLinkState::Open && frame._pLink->getBoundary() == SceneLinkBoundary::Rectangle )
                _openDoors.push_back( frame._pLink );
        }
        for ( SceneLinkStraddleComponent* pStraddle : _manager.getComponentRegistry().getAll<SceneLinkStraddleComponent>() )
        {
            const SceneComponent* const  pRoot    = pStraddle->getOwner().getPrimarySceneComponent();
            const float3                 position = pRoot != nullptr ? pRoot->getWorldPosition() : float3{};
            optional<SceneLinkTransform> through;
            for ( const SceneLinkComponent* pLink : _openDoors )
            {
                if ( pRoot != nullptr && SceneLinkStraddleComponent::isAcrossDoor( *pLink, position, pStraddle->getHalfDepth() ) )
                    through = pLink->computeTransform();
                if ( through.has_value() )
                    break;
            }
            if ( through.has_value() )
                pStraddle->showCopy( _manager, *through );
            else
                pStraddle->hideCopy( _manager );
        }
    }

    void SceneLinkSubsystem::advance( Scene& scene )
    {
        _links.clear();
        for ( SceneLinkComponent* pLink : _manager.getComponentRegistry().getAll<SceneLinkComponent>() )
        {
            _links.push_back( LinkFrame{ pLink, false } );
        }
        // 링크가 없어도 세계별 환경은 고른다 — 영역 선포의 새 세계는 링크 없이 옮긴다
        const bool bNoWorld = _links.empty() && _heldList.empty() && _clocks.empty() && _declaredScales.empty();
        const bool bIdle    = bNoWorld && _manager.getComponentRegistry().getAll<SubLevelEnvironmentComponent>().empty();
        if ( bIdle && _bFedSources == SW_FALSE )
        {
            applyStraddles(); // 링크가 없어진 프레임에 남은 사본을 끈다
            return;
        }
        releaseCrossedObjects( scene ); // 하위 레벨을 내리기 전에
        holdExistingWorlds();
        collectSources();
        collectRequests();
        applyRequests( scene );
        updateLinks();
        applyWorldClocks();
        applyWorldEnvironment();
        applyViews();
        applyStraddles();
        applySignificance();
    }

    void SceneLinkSubsystem::applySignificance()
    {
        SignificanceSubsystem& significance = _manager.getSubsystem<SignificanceSubsystem>();
        for ( const LinkFrame& frame : _links )
        {
            const SceneLinkComponent& link = *frame._pLink;
            if ( link._state != SceneLinkState::Open )
                continue;
            const optional<SceneLinkTransform> through = link.computeTransform();
            if ( through.has_value() == false )
                continue;
            // 건너편의 거리는 문까지 가서 문 너머로 잰다 — 곧장 재면 공간에 떨어뜨려 놓은 세계가 모두 가장 낮은 단계다
            const string_view world = findWorldName( link.getOwner() );
            for ( const Source& source : _sources )
            {
                if ( source._world == world )
                    significance.addFrameSource( through->transformPoint( source._position ) );
            }
        }
    }

    void SceneLinkSubsystem::applyViews()
    {
        const auto showObject = []( GameObject* pObject, bool bShow )
        {
            if ( pObject != nullptr && pObject->isActiveSelf() != bShow )
                pObject->setActive( bShow );
        };
        for ( SceneLinkViewComponent* pView : _manager.getComponentRegistry().getAll<SceneLinkViewComponent>() )
        {
            const GameObject* const         pLinkObject = _manager.resolveGameObject( pView->_linkObject );
            const SceneLinkComponent* const pLink       = pLinkObject != nullptr ? pLinkObject->getComponent<SceneLinkComponent>() : nullptr;
            // 열린 링크만 건너편이 서 있다 — 닫혀 있으면 그리지도 않고 화면도 감춘다
            const bool bShow = pLink != nullptr && pLink->getState() == SceneLinkState::Open;
            showObject( &pView->getOwner(), bShow );
            showObject( _manager.resolveGameObject( pView->_screenObject ), bShow );
            pView->_bShown = bShow ? SW_TRUE : SW_FALSE;
        }
    }

    string SceneLinkSubsystem::findWorld( const GameObject& object ) const
    {
        return string( findWorldName( object ) );
    }

    bool SceneLinkSubsystem::areInSameWorld( const GameObject& first, const GameObject& second ) const
    {
        return findWorldName( first ) == findWorldName( second );
    }

    string_view SceneLinkSubsystem::findWorldName( const GameObject& object ) const
    {
        const SubLevelMemberComponent* const pMember = object.getComponent<SubLevelMemberComponent>();
        if ( pMember != nullptr )
            return pMember->getWorldName();
        return _manager.getSubsystem<SceneSubLevelSubsystem>().findSubLevelName( object.getObjectID() );
    }

    bool SceneLinkSubsystem::isHeld( string_view name ) const
    {
        return VectorUtil::contains( _heldList, name );
    }

    void SceneLinkSubsystem::releaseCrossedObjects( Scene& scene )
    {
        const SceneSubLevelSubsystem& subLevels = _manager.getSubsystem<SceneSubLevelSubsystem>();
        for ( SubLevelMemberComponent* pMember : _manager.getComponentRegistry().getAll<SubLevelMemberComponent>() )
        {
            // 하위 레벨이 지은 것이 다른 세계로 넘어갔으면 그 하위 레벨에서 뗀다 — 아니면 함께 내려간다
            GameObject&       object  = pMember->getOwner();
            const string_view builtBy = subLevels.findSubLevelName( object.getObjectID() );
            if ( builtBy.empty() || builtBy == pMember->getWorldName() )
                continue;
            object.detachFromParent( AttachRule::KeepWorld );
            scene.releaseFromParts( object );
        }
    }

    void SceneLinkSubsystem::holdExistingWorlds()
    {
        // 세이브 복원은 하위 레벨을 다시 세우지만 `_heldList` 는 비어 있다 — 링크의 세계 이름으로 선 것은 이어받아야 멀어지면 놓는다
        const SceneSubLevelSubsystem& subLevels = _manager.getSubsystem<SceneSubLevelSubsystem>();
        for ( const LinkFrame& frame : _links )
        {
            const SceneLinkComponent& link = *frame._pLink;
            SubLevelState             state{ SubLevelState::Queued };
            const bool                bStanding = link.isWorldLink() && subLevels.tryGetSubLevelState( link._worldName, state );
            if ( bStanding && state != SubLevelState::Removing )
                VectorUtil::addUnique( _heldList, link._worldName );
        }
    }

    void SceneLinkSubsystem::collectSources()
    {
        _sources.clear();
        for ( const SignificanceSourceComponent* pSource : _manager.getComponentRegistry().getAll<SignificanceSourceComponent>() )
        {
            const SceneComponent* const pRoot = pSource->getOwner().getPrimarySceneComponent();
            if ( pRoot != nullptr && pSource->isActiveInHierarchy() )
                _sources.push_back( Source{ pRoot->getWorldPosition(), findWorld( pSource->getOwner() ) } );
        }
    }

    void SceneLinkSubsystem::addRequest( const SubLevelRequest& request )
    {
        for ( SubLevelRequest& existing : _requests )
        {
            if ( existing._name != request._name )
                continue;
            if ( existing._pLink == nullptr )
                existing._pLink = request._pLink;
            existing._score      = MathUtil::min( existing._score, request._score );
            existing._bBuild     = existing._bBuild || request._bBuild;
            existing._bKeep      = existing._bKeep || request._bKeep;
            existing._bRequested = existing._bRequested || request._bRequested;
            return;
        }
        _requests.push_back( request );
    }

    void SceneLinkSubsystem::addKeepRequest( const string& world )
    {
        SubLevelRequest* const pExisting = VectorUtil::findBy<&SubLevelRequest::_name>( _requests, world );
        if ( pExisting == nullptr )
        {
            _requests.push_back( SubLevelRequest{ world, nullptr, 0.0f, false, true } );
            return;
        }
        pExisting->_score = 0.0f;
        pExisting->_bKeep = true;
    }

    void SceneLinkSubsystem::collectRequests()
    {
        _requests.clear();
        for ( LinkFrame& frame : _links )
        {
            SceneLinkComponent& link = *frame._pLink;
            if ( link.isActiveInHierarchy() == false )
                continue;
            const string_view ownerWorld = findWorldName( link.getOwner() );
            const bool        bCurrent   = _sources.empty() || VectorUtil::containsBy<&Source::_world>( _sources, ownerWorld );
            float32           score      = 0.0f;
            if ( _sources.empty() == false )
            {
                const float3 position = link.getWorldPosition();
                score                 = ( _sources[0]._position - position ).getLength();
                for ( const Source& source : _sources )
                {
                    score = MathUtil::min( score, ( source._position - position ).getLength() );
                }
            }
            VectorUtil::removeIf( link._pendingList, [this]( const SceneLinkPendingTraveler& pending )
            { return _manager.resolveGameObject( pending._traveler ) == nullptr; } );
            const bool bPending = link._pendingList.empty() == false;
            const bool bHeld    = link.isWorldLink() ? isHeld( link._worldName ) : link._state != SceneLinkState::Closed;
            const bool bNear    = bCurrent && score <= ( bHeld ? link._releaseDistance : link._preloadDistance );
            // 로딩 전환은 거리로 미리 읽지 않는다 — 넘은 몸이 있거나 게임 신호가 있을 때만 원한다
            const bool bRequested = link._bPreloadSignal == SW_TRUE;
            frame._bWanted        = bRequested || ( link._transition == SceneLinkTransition::Loading ? bPending : bNear );
            if ( frame._bWanted == false || link.isWorldLink() == false )
                continue;
            if ( link._worldName.empty() )
            {
                SW_LOG_ERROR_ID( "SceneLinks.WorldWithoutName", "링크 '%#' 은 World Scene 이 있으면 World Name 이 있어야 합니다 — 건너편을 올리지 않습니다", link.getOwner().getName().c_str() );
                continue;
            }
            SubLevelRequest request{};
            request._name       = link._worldName;
            request._pLink      = &link;
            request._score      = score;
            request._bBuild     = bPending || score <= link._openDistance;
            request._bKeep      = bPending;
            request._bRequested = bRequested;
            addRequest( request );
        }

        // 누가 든 세계는 링크가 멀어져도 놓지 않는다 — 넘어간 뒤에는 들어간 문이 아주 멀다
        for ( const SubLevelMemberComponent* pMember : _manager.getComponentRegistry().getAll<SubLevelMemberComponent>() )
        {
            if ( isHeld( pMember->getWorldName() ) )
                addKeepRequest( pMember->getWorldName() );
        }
        for ( const Source& source : _sources )
        {
            if ( isHeld( source._world ) )
                addKeepRequest( source._world );
        }
        keepReturnWorlds();

        VectorUtil::sort( _requests, []( const SubLevelRequest& left, const SubLevelRequest& right )
        {
            if ( left._bKeep != right._bKeep )
                return left._bKeep;
            if ( left._bRequested != right._bRequested )
                return left._bRequested;
            if ( left._score != right._score )
                return left._score < right._score;
            return left._name < right._name;
        } );
        const size_t budget = static_cast<size_t>( static_cast<int32>( gv_linkWorldBudget ) );
        while ( _requests.size() > budget && _requests.back()._bKeep == false )
        {
            _requests.pop_back();
        }
    }

    void SceneLinkSubsystem::keepReturnWorlds()
    {
        vector<string> keptList;
        for ( const SubLevelRequest& request : _requests )
        {
            if ( request._bKeep )
                keptList.push_back( request._name );
        }
        for ( size_t index = 0; index < keptList.size(); ++index ) // 돌아갈 곳의 돌아갈 곳까지 — 새로 든 것도 훑는다
        {
            const string world = keptList[index];
            for ( const LinkFrame& frame : _links )
            {
                const SceneLinkComponent& link    = *frame._pLink;
                const bool                bReturn = link.isWorldLink() == false && isHeld( link._worldName );
                if ( bReturn == false || findWorldName( link.getOwner() ) != world )
                    continue;
                if ( VectorUtil::addUnique( keptList, link._worldName ) )
                    addKeepRequest( link._worldName );
            }
        }
    }

    void SceneLinkSubsystem::setWorldTimeScale( const string& world, float32 scale )
    {
        for ( DeclaredScale& entry : _declaredScales )
        {
            if ( entry._world == world )
            {
                entry._scale = scale;
                return;
            }
        }
        _declaredScales.push_back( DeclaredScale{ world, scale } );
    }

    void SceneLinkSubsystem::applyWorldClocks()
    {
        SceneTimeClocks&              clocks    = _manager.getTimeClocks();
        const SceneSubLevelSubsystem& subLevels = _manager.getSubsystem<SceneSubLevelSubsystem>();
        // 적힌 배속은 그 하위 레벨이 서 있는 동안만 둔다
        VectorUtil::removeIf( _declaredScales, [&subLevels]( const DeclaredScale& entry )
        {
            SubLevelState state{ SubLevelState::Queued };
            return subLevels.tryGetSubLevelState( entry._world, state ) == false || state == SubLevelState::Removing;
        } );
        const auto needsClock = [this]( const string& world )
        { return isHeld( world ) || VectorUtil::containsBy<&DeclaredScale::_world>( _declaredScales, world ); };
        const auto findClock = [this, &needsClock]( const string& world ) -> uint16
        {
            const SubLevelClock* const pEntry = VectorUtil::findBy<&SubLevelClock::_world>( _clocks, world );
            return pEntry != nullptr && needsClock( world ) ? pEntry->_clock : SceneTimeClocks::kInheritClock;
        };

        // 앵커를 먼저 잇는다 — 새 시계의 부모는 링크가 앵커에게서 물려받는 시계다
        for ( const SubLevelClock& entry : _clocks )
        {
            GameObject* const pAnchor = _manager.findGameObjectByName( hashed_string( entry._world.c_str() ) );
            if ( pAnchor != nullptr && subLevels.isObjectInSubLevel( entry._world, pAnchor->getObjectID() ) )
                pAnchor->setTimeClock( findClock( entry._world ) );
        }

        // 앵커는 그 세계의 자식이 아니라 시계를 물려받지 못하므로, 부모가 기본 묶음이 아니면 1 배속도 시계를 둔다
        const auto setClock = [this, &clocks]( const string& world, float32 scale, uint16 parent )
        {
            const SubLevelClock* pEntry = VectorUtil::findBy<&SubLevelClock::_world>( _clocks, world );
            if ( pEntry == nullptr )
            {
                const bool bSameRate = MathUtil::abs( scale - 1.0f ) <= MathUtil::kEpsilon;
                if ( bSameRate && parent == SceneTimeClocks::kDefaultGroupClock )
                    return;
                _clocks.push_back( SubLevelClock{ world, clocks.addClock( parent ) } );
                pEntry = &_clocks.back();
            }
            else
            {
                // 링크의 앵커가 늦게 시계를 받으면 부모를 옮긴다. 서로를 여는 두 세계면 순환이라 거절되고 앞 부모를 둔다
                (void)clocks.setParent( pEntry->_clock, parent );
            }
            if ( clocks.setScale( pEntry->_clock, scale ) == false )
                SW_LOG_ERROR_ONCE_ID( "SceneLinks.WorldTimeScaleRefused", "세계 '%#' 의 배속 %# 은 시계가 받지 않는 값입니다", world, scale );
        };

        // 시계는 요청이 아니라 링크에서 정한다 — 세이브 복원처럼 든 것만 남긴 세계의 요청에는 링크가 없다
        for ( const string& world : _heldList )
        {
            SceneLinkComponent* pLink{ nullptr };
            for ( const LinkFrame& frame : _links )
            {
                if ( frame._pLink->isWorldLink() && frame._pLink->_worldName == world )
                {
                    pLink = frame._pLink;
                    break;
                }
            }
            if ( pLink == nullptr )
                continue;

            // 배속은 링크가 선 세계에 대한 값이다
            setClock( world, pLink->_worldTimeScale, pLink->getOwner().getTimeClock() );
        }
        for ( const DeclaredScale& entry : _declaredScales )
        {
            setClock( entry._world, entry._scale, SceneTimeClocks::kDefaultGroupClock );
        }

        for ( SubLevelMemberComponent* pMember : _manager.getComponentRegistry().getAll<SubLevelMemberComponent>() )
        {
            // 자기 시계(`TimeClockComponent`)를 든 오브젝트는 그대로 둔다
            GameObject&  object = pMember->getOwner();
            const uint16 own    = object.getOwnTimeClock();
            if ( own == SceneTimeClocks::kInheritClock || VectorUtil::containsBy<&SubLevelClock::_clock>( _clocks, own ) )
                object.setTimeClock( findClock( pMember->getWorldName() ) );
            pMember->_timeScale = object.computeTimeScale();
        }

        // 놓는 세계의 시계는 앵커와 오브젝트를 뗀 뒤에 지운다
        for ( const SubLevelClock& entry : _clocks )
        {
            if ( needsClock( entry._world ) == false )
                clocks.removeClock( entry._clock );
        }
        VectorUtil::removeIf( _clocks, [&needsClock]( const SubLevelClock& entry )
        { return needsClock( entry._world ) == false; } );
    }

    void SceneLinkSubsystem::applyWorldEnvironment()
    {
        const auto  environments = _manager.getComponentRegistry().getAll<SubLevelEnvironmentComponent>();
        string_view viewWorld    = _sources.empty() ? string_view{} : string_view( _sources[0]._world );
        bool        bOwnEnvironment{ false };
        for ( const SubLevelEnvironmentComponent* pEnvironment : environments )
        {
            bOwnEnvironment = bOwnEnvironment || findWorldName( pEnvironment->getOwner() ) == viewWorld;
        }
        if ( bOwnEnvironment == false )
            viewWorld = string_view{}; // 제 환경이 없는 세계는 바탕 씬의 것을 쓴다
        for ( SubLevelEnvironmentComponent* pEnvironment : environments )
        {
            GameObject& object = pEnvironment->getOwner();
            const bool  bShow  = findWorldName( object ) == viewWorld;
            if ( object.isActiveSelf() != bShow )
                object.setActive( bShow );
            pEnvironment->_bShown = bShow ? SW_TRUE : SW_FALSE;
        }
    }

    void SceneLinkSubsystem::applyRequests( Scene& scene )
    {
        SceneSubLevelSubsystem& subLevels     = _manager.getSubsystem<SceneSubLevelSubsystem>();
        SceneSubsystem* const   pSceneManager = engine::EngineScopeUtil::findSubsystem<SceneSubsystem>();

        const auto isNotRequested = [this]( const string& name )
        { return VectorUtil::containsBy<&SubLevelRequest::_name>( _requests, name ) == false; };
        for ( const string& name : _heldList )
        {
            SubLevelState state{ SubLevelState::Queued };
            const bool    bRelease = isNotRequested( name ) && subLevels.tryGetSubLevelState( name, state );
            if ( bRelease == false || state == SubLevelState::Removing )
                continue;
            // 링크 배속은 링크가 선 세계에 대한 값이라, 중첩 세계까지 곱해진 시계에서 읽는다
            // shortcut: 놓는 순간 정지 · 음수 배속이면 0 이 굳어 따라잡지 않는다. 정지 중에 놓는 일이 생기면 시계를 들고 있는다
            const SubLevelClock* const pClock    = VectorUtil::findBy<&SubLevelClock::_world>( _clocks, name );
            const float32              timeScale = pClock != nullptr ? _manager.getTimeClocks().getRelativeScale( pClock->_clock ) : 1.0f;
            (void)subLevels.stashSubLevel( name, timeScale ); // 있는 것을 물었으니 거절되지 않는다
        }
        VectorUtil::removeIf( _heldList, isNotRequested );

        for ( const SubLevelRequest& request : _requests )
        {
            if ( request._pLink == nullptr )
                continue;
            const SceneLinkComponent& link = *request._pLink;
            const string&             path = link._worldScene.get();
            SubLevelState             state{ SubLevelState::Queued };
            const bool                bPresent = subLevels.tryGetSubLevelState( request._name, state ) && state != SubLevelState::Removing;
            if ( bPresent == false )
            {
                const SceneSubLevelSubsystem::Placement placement{ link._worldPosition, link._worldRotation };
                if ( subLevels.addSubLevel( scene, request._name, path, placement, SubLevelBuildStart::OnRelease ) == false )
                    continue; // 까닭은 더하기가 남겼다
            }
            VectorUtil::addUnique( _heldList, request._name );
            bool       bRead     = true;
            const bool bFinished = bPresent && ( state == SubLevelState::Loaded || state == SubLevelState::Failed );
            if ( pSceneManager != nullptr && bFinished == false )
            {
                (void)pSceneManager->preloadScene( path ); // 목록이 없거나 자리가 없으면 아래가 true 라 기다리지 않고 짓는다
                bRead = pSceneManager->isScenePreloadDone( path );
            }
            if ( request._bBuild && bRead )
                subLevels.releaseBuild( request._name );
        }
    }

    void SceneLinkSubsystem::updateLinks()
    {
        const SceneSubLevelSubsystem& subLevels     = _manager.getSubsystem<SceneSubLevelSubsystem>();
        SceneStreamingSubsystem&      streaming     = _manager.getSubsystem<SceneStreamingSubsystem>();
        const SceneSubsystem* const   pSceneManager = engine::EngineScopeUtil::findSubsystem<SceneSubsystem>();
        const WorldOrigin&            origin        = _manager.getWorldOrigin();
        vector<SceneLinkComponent*>   arrivedList;
        _streamingSources.clear();

        for ( const LinkFrame& frame : _links )
        {
            SceneLinkComponent& link = *frame._pLink;
            if ( link._exitName.empty() == false )
            {
                string exitName = link._exitName;
                if ( link._worldName.empty() == false )
                    SceneDocument::makeInstanceMemberName( exitName, link._worldName, link._exitName );
                const GameObject* const pNamed = _manager.findGameObjectByName( hashed_string( exitName.c_str() ) );
                link._resolvedExit             = pNamed != nullptr ? pNamed->getHandle() : GameObjectHandle{};
            }
            const GameObject* const     pExit     = _manager.resolveGameObject( link.getExit() );
            const SceneComponent* const pExitRoot = pExit != nullptr ? pExit->getPrimarySceneComponent() : nullptr;
            const float3                exitLocal = pExitRoot != nullptr ? pExitRoot->getWorldPosition() : origin.toLocal( link._exitPosition );
            bool                        bCellsUp  = true;
            if ( link._streamingRadius > 0.0f && streaming.hasStreamingCells() )
            {
                if ( frame._bWanted )
                {
                    const int32 priority = MathUtil::clamp( link._streamingPriority, 0, static_cast<int32>( Priority::Highest ) );
                    _streamingSources.push_back( StreamingSource{ origin.toAbsolute( exitLocal ), link._streamingRadius, static_cast<Priority>( priority ) } );
                }
                bCellsUp = streaming.isFloorMissing( exitLocal ) == false;
            }

            SceneLinkState next = SceneLinkState::Closed;
            SubLevelState  subState{ SubLevelState::Queued };
            const bool     bHasSubLevel = link.isWorldLink() && subLevels.tryGetSubLevelState( link._worldName, subState );
            if ( link.isActiveInHierarchy() == false )
            {
                next = SceneLinkState::Closed;
            }
            else if ( link.isWorldLink() == false )
            {
                const bool bOpen = pExitRoot != nullptr && bCellsUp;
                if ( bOpen )
                    next = SceneLinkState::Open;
                else if ( frame._bWanted && link.needsLoad() )
                    next = SceneLinkState::Loading;
            }
            else if ( bHasSubLevel )
            {
                switch ( subState )
                {
                    case SubLevelState::Loading:
                    {
                        next = SceneLinkState::Loading;
                        break;
                    }
                    case SubLevelState::Queued:
                    {
                        const bool bRead = pSceneManager == nullptr || pSceneManager->isScenePreloadDone( link._worldScene.get() );
                        next             = bRead ? SceneLinkState::Ready : SceneLinkState::Loading;
                        break;
                    }
                    case SubLevelState::Building:
                    {
                        next = SceneLinkState::Ready;
                        break;
                    }
                    case SubLevelState::Loaded:
                    {
                        if ( pExitRoot != nullptr && bCellsUp )
                            next = SceneLinkState::Open;
                        else if ( pExitRoot == nullptr && link._state == SceneLinkState::Ready )
                            SW_LOG_ERROR_ID( "SceneLinks.ExitMissing", "링크 '%#' 의 출구 '%#' 가 세계 '%#' 에 없습니다", link.getOwner().getName().c_str(), link._exitName.c_str(), link._worldName.c_str() );
                        break;
                    }
                    case SubLevelState::Failed:
                    case SubLevelState::Removing:
                    {
                        break;
                    }
                }
            }
            link._state = next;
            if ( link._pendingList.empty() )
                continue;

            // 건너편이 설 수 없거나 링크가 꺼지면 기다리던 몸을 잊는다 — 남기면 세계 칸을 계속 쥐고, 나중에 있던 자리에서 끌려간다
            const bool bNoWorld     = link.isWorldLink() && bHasSubLevel == false; // 더하기가 거절됐다
            const bool bNoExit      = subState == SubLevelState::Loaded && pExitRoot == nullptr;
            const bool bCannotStand = bNoWorld || bNoExit || subState == SubLevelState::Failed;
            if ( bCannotStand || link.isActiveInHierarchy() == false )
            {
                SW_LOG_WARNING_ID( "SceneLinks.CrossingDropped", "링크 '%#' 의 건너편으로 옮길 수 없어 기다리던 %# 개를 그 자리에 둡니다", link.getOwner().getName().c_str(), static_cast<uint32>( link._pendingList.size() ) );
                link._pendingList.clear();
                continue;
            }
            if ( next == SceneLinkState::Open )
                arrivedList.push_back( &link );
        }

        const bool bHasSources = _streamingSources.empty() == false;
        const bool bFeed       = bHasSources || _bFedSources == SW_TRUE; // 비운 것도 한 번은 알린다
        if ( streaming.hasStreamingCells() && bFeed )
            (void)streaming.setLinkSources( span<const StreamingSource>( _streamingSources.data(), _streamingSources.size() ) ); // 거절은 오류로 남는다
        _bFedSources = streaming.hasStreamingCells() && bHasSources ? SW_TRUE : SW_FALSE;

        // 옮기기는 컴포넌트를 더할 수 있어 링크 순회 뒤에 한다
        for ( SceneLinkComponent* pLink : arrivedList )
        {
            vector<SceneLinkPendingTraveler> pendingList;
            pendingList.swap( pLink->_pendingList );
            for ( const SceneLinkPendingTraveler& pending : pendingList )
            {
                GameObject* const     pTraveler = _manager.resolveGameObject( pending._traveler );
                SceneComponent* const pRoot     = pTraveler != nullptr ? pTraveler->getPrimarySceneComponent() : nullptr;
                if ( pRoot == nullptr )
                    continue;
                pRoot->teleportTo( origin.toLocal( pending._position ), TeleportType::TeleportPhysics );
                (void)pLink->traverse( *pTraveler ); // 열려 있으니 바로 넘긴다
            }
        }
    }
} // namespace sw
