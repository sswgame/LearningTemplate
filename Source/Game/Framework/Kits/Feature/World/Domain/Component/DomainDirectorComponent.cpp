#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Domain/Component/DomainDirectorComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/World/Link/SceneLinkSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/Component/SubLevelMemberComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    DomainDirectorComponent::DomainDirectorComponent( GameObject& owner )
        : Component{ owner }
        , _pCatalog{}
    {
    }

    DomainDirectorComponent::~DomainDirectorComponent() = default;

    void DomainDirectorComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _pCatalog = SharedAssetCache<DomainCatalog>::acquire( _catalogPath );
        if ( _pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "DomainDirector.CatalogNotLoaded", "영역 카탈로그 '%#' 를 읽지 못했습니다", _catalogPath.c_str() );
            return;
        }
        _listPreloadScene.clear();
        for ( const DomainDef& def : _pCatalog->getEntries() )
        {
            if ( def._bPreload )
                VectorUtil::addUnique( _listPreloadScene, def._scene.get() ); // 같은 씬을 쓰는 영역은 한 번만 붙든다
        }
    }

    void DomainDirectorComponent::onEndPlay()
    {
        // 지움 표시는 오브젝트 · 컴포넌트를 지울 때만 붙는다. 모듈 다시 읽기는 열린 영역을 상태로 이어받으므로 닫으면 안 된다.
        GameObjectManager* const pManager = findMutableManager();
        if ( isPendingDestroy() && pManager != nullptr )
        {
            while ( _tree.getDomains().empty() == false )
            {
                close( *pManager, _tree.getDomains().front()._serial );
            }
        }
        Component::onEndPlay();
    }

    void DomainDirectorComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const bool bIdle = _tree.getDomains().empty() && _listPreloadScene.empty();
        if ( bIdle )
            return;
        _pendingDelta = context.getDeltaTime().count();
        // 영역이 열려 있거나 미리 읽을 씬이 있는 동안만 미룬다. 참가자 · 하위 레벨 · 씬 서비스는 남의 것이라 틱이 쓸 수 없다.
        context.deferPostTickOnComponent( *this, []( DomainDirectorComponent& self, GameObjectManager& manager )
        {
            self.preloadWorlds();
            self.advance( manager );
        } );
    }

    void DomainDirectorComponent::preloadWorlds()
    {
        SceneSubsystem* const pScenes = engine::findSubsystem<SceneSubsystem>();
        if ( pScenes == nullptr || _listPreloadScene.empty() )
            return;
        // 미리 읽은 세트는 다시 청하지 않으면 놓이므로(`gv_scenePreloadAheadFrames`) 프레임마다 청한다. 디렉터가 사라지면 그 프레임 수 뒤에 놓인다.
        // 프리로드 목록이 없는 씬(쿠킹 전 Dev 실행)은 선포할 때 읽으니 다시 묻지 않는다.
        // shortcut: 함께 붙드는 씬은 `gv_scenePreloadAheadCount` 까지고 넘는 씬은 목록 차례로 밀린다. 영역 씬이 그보다 많아지면 가까운 시전자의 것부터 청한다
        VectorUtil::removeIf( _listPreloadScene, [pScenes]( const string& path )
        { return pScenes->preloadScene( path ) == ScenePreloadResult::NoList; } );
    }

    bool DomainDirectorComponent::declareDomain( const GameObject& caster, const hashed_string& defID )
    {
        GameObjectManager* const pManager = findMutableManager();
        const DomainDef* const   pDef     = _pCatalog != nullptr ? _pCatalog->findEntry( defID ) : nullptr;
        if ( pManager == nullptr || pDef == nullptr )
        {
            SW_LOG_ERROR_ID( "DomainDirector.UnknownDomain", "영역 '%#' 이 카탈로그에 없습니다", defID.c_str() );
            return false;
        }
        const expected<uint32> opened = _tree.open( *pDef, caster.getHandle(), _maxDepth, _maxConcurrent );
        if ( opened.has_value() == false )
        {
            SW_LOG_INFO_ID( "DomainDirector.Refused", "영역 '%#' 선포를 거절했습니다: %#", defID.c_str(), opened.error() );
            return false;
        }
        DomainState& domain = *_tree.find( *opened );
        if ( domain._mode == DomainMode::InPlace )
        {
            enter( *pManager, domain );
            return _tree.find( *opened ) != nullptr;
        }

        Scene* const      pScene = game::findActiveScene();
        SubLevelPlacement placement;
        placement._position = _worldOrigin + float3{ static_cast<float32>( domain._slot ) * _worldSpacing, 0.0f, 0.0f };
        domain._center      = placement._position;
        const bool bAdded   = pScene != nullptr && pScene->getObjectManager() == pManager &&
                              pManager->getSubsystem<SceneSubLevelSubsystem>().addSubLevel( *pScene, makeSubLevelName( *opened ).c_str(), pDef->_scene.get(), placement );
        if ( bAdded == false )
            _tree.erase( *opened ); // 까닭은 하위 레벨 서비스가 남겼다
        return bAdded;
    }

    void DomainDirectorComponent::closeDomain( uint32 serial )
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
            close( *pManager, serial );
    }

    bool DomainDirectorComponent::declareByName( const hashed_string& casterName, const hashed_string& domainID )
    {
        GameObjectManager* const pManager = findMutableManager();
        const GameObject* const  pCaster  = pManager != nullptr ? pManager->findGameObjectByName( casterName ) : nullptr;
        return pCaster != nullptr && declareDomain( *pCaster, domainID );
    }

    bool DomainDirectorComponent::closeByName( const hashed_string& casterName )
    {
        GameObjectManager* const pManager = findMutableManager();
        const GameObject* const  pCaster  = pManager != nullptr ? pManager->findGameObjectByName( casterName ) : nullptr;
        const uint32             serial   = pCaster != nullptr ? _tree.findByCaster( pCaster->getHandle() ) : 0;
        if ( serial == 0 )
            return false;
        close( *pManager, serial );
        return true;
    }

    uint32 DomainDirectorComponent::countOpenDomains() const
    {
        uint32 count = 0;
        for ( const DomainState& domain : _tree.getDomains() )
        {
            count += domain._phase == DomainPhase::Open ? 1u : 0u;
        }
        return count;
    }

    optional<int32> DomainDirectorComponent::findDepth( const hashed_string& objectName ) const
    {
        const GameObjectManager* const pManager = getOwner().getManager();
        const GameObject* const        pObject  = pManager != nullptr ? pManager->findGameObjectByName( objectName ) : nullptr;
        if ( pObject == nullptr )
            return nullopt;
        return _tree.computeDepth( _tree.findHolder( pObject->getHandle() ) );
    }

    void DomainDirectorComponent::advance( GameObjectManager& manager )
    {
        // 닫기가 목록을 바꾸므로 번호를 먼저 모은다(그릇은 멤버라 프레임마다 새로 잡지 않는다)
        _listAdvanceSerial.clear();
        for ( const DomainState& domain : _tree.getDomains() )
        {
            _listAdvanceSerial.push_back( domain._serial );
        }
        for ( const uint32 serial : _listAdvanceSerial )
        {
            DomainState* const pDomain = _tree.find( serial );
            if ( pDomain == nullptr )
                continue;
            const GameObject* const pCaster = manager.resolveGameObject( pDomain->_caster );
            if ( pCaster == nullptr || pCaster->isActiveInHierarchy() == false )
            {
                close( manager, serial );
                continue;
            }
            if ( pDomain->_phase == DomainPhase::Opening )
            {
                pollOpening( manager, *pDomain );
                continue;
            }
            const DomainDef* const pDef = _pCatalog != nullptr ? _pCatalog->findEntry( pDomain->_defID ) : nullptr;
            if ( pDef != nullptr && pDomain->_mode == DomainMode::NewWorld )
                manager.getSubsystem<SceneLinkSubsystem>().setWorldTimeScale( makeSubLevelName( serial ).c_str(), pDef->_timeScale ); // 세이브를 되돌린 뒤에도 배속이 서도록 프레임마다 적는다
            const bool bTimeUp = pDomain->_bTimed && pDomain->_remaining.update( GameSeconds{ _pendingDelta } );
            if ( bTimeUp == false )
                keepInside( manager, *pDomain );
            // 시전자가 경계를 넘어 나갔거나, 부모에서 나갔거나, 더 높은 우선순위에 끌려갔으면 닫는다
            const bool bCasterInside = _tree.isCasterInside( serial );
            if ( bTimeUp || bCasterInside == false )
                close( manager, serial );
        }
    }

    void DomainDirectorComponent::pollOpening( GameObjectManager& manager, DomainState& domain )
    {
        SubLevelState state{ SubLevelState::Loading };
        const bool    bFound = manager.getSubsystem<SceneSubLevelSubsystem>().findSubLevelState( makeSubLevelName( domain._serial ).c_str(), state );
        if ( bFound && state == SubLevelState::Loaded )
        {
            enter( manager, domain );
            return;
        }
        if ( bFound && state != SubLevelState::Failed )
            return;
        SW_LOG_ERROR_ID( "DomainDirector.WorldNotOpened", "영역 '%#' 의 세계를 열지 못해 선포를 거둡니다", domain._defID.c_str() );
        close( manager, domain._serial );
    }

    void DomainDirectorComponent::enter( GameObjectManager& manager, DomainState& domain )
    {
        const DomainDef* const pDef    = _pCatalog != nullptr ? _pCatalog->findEntry( domain._defID ) : nullptr;
        GameObject* const      pCaster = manager.resolveGameObject( domain._caster );
        const SceneComponent*  pOrigin = pCaster != nullptr ? pCaster->getPrimarySceneComponent() : nullptr;
        // 새 세계를 여는 동안 시전자가 선포한 영역을 벗어났으면 아무도 옮기지 않고 거둔다
        const bool bCasterMoved = _tree.findHolder( domain._caster ) != domain._parentSerial;
        const bool bMissing     = pDef == nullptr || pOrigin == nullptr;
        if ( bMissing || bCasterMoved )
        {
            close( manager, domain._serial );
            return;
        }
        const float3 castPosition = manager.getWorldOrigin().toAbsolute( pOrigin->getWorldPosition() );
        if ( domain._mode == DomainMode::InPlace )
            domain._center = castPosition;

        vector<GameObject*> listCandidate;
        if ( pDef->_participantTag.isValid() )
            manager.getTagIndex().findObjectsWithTags( TagContainer{ pDef->_participantTag }, listCandidate );
        listCandidate.push_back( pCaster );

        const float32 radiusSquared = domain._radius * domain._radius;
        for ( GameObject* const pObject : listCandidate )
        {
            const SceneComponent* const pRoot = pObject->getPrimarySceneComponent();
            if ( pRoot == nullptr )
                continue;
            const float3 position = manager.getWorldOrigin().toAbsolute( pRoot->getWorldPosition() );
            const bool   bInRange = pObject == pCaster || float3::getHorizontalDistanceSquared( position, castPosition ) <= radiusSquared;
            // 태그를 가진 시전자는 두 번 나온다. 두 번째는 이미 든 영역이라 건너뛴다.
            const bool bTaken     = _tree.findHolder( pObject->getHandle() ) == domain._serial;
            const bool bCandidate = bInRange && bTaken == false;
            if ( bCandidate == false || _tree.canClaim( domain._serial, pObject->getHandle() ) == false )
                continue;
            _tree.claim( domain._serial, pObject->getHandle(), position, manager.getSubsystem<SceneLinkSubsystem>().findWorld( *pObject ) );
            if ( domain._mode != DomainMode::NewWorld )
                continue;
            // shortcut: 시전자보다 낮은 참가자는 시전자 높이에 놓는다(새 세계 바닥 밑 방지). 높이차가 있는 장소를 세계로 쓰면 지면 투사로 바꾼다
            float3 offset = position - castPosition;
            offset._y     = MathUtil::max( offset._y, 0.0f );
            moveTo( manager, *pObject, domain._center + offset );
            SubLevelMemberComponent::assign( *pObject, makeSubLevelName( domain._serial ).c_str() );
        }
        domain._phase = DomainPhase::Open;
    }

    void DomainDirectorComponent::keepInside( GameObjectManager& manager, const DomainState& domain )
    {
        const uint32  serial        = domain._serial;
        const float32 radiusSquared = domain._radius * domain._radius;
        // 빼기는 목록을 바꾸므로 훑은 뒤에 한다(참가자 목록을 프레임마다 베끼지 않는다 — 원소마다 돌아갈 세계 글이 있다)
        _listLeaving.clear();
        bool bNestedCollected{ false };
        for ( const DomainMember& member : domain._listMember )
        {
            GameObject* const pObject = manager.resolveGameObject( member._object );
            if ( pObject == nullptr )
            {
                _listLeaving.push_back( member._object );
                continue;
            }
            const SceneComponent* const pRoot = pObject->getPrimarySceneComponent();
            if ( pRoot == nullptr )
                continue;
            const float3 position = manager.getWorldOrigin().toAbsolute( pRoot->getWorldPosition() );
            if ( float3::getHorizontalDistanceSquared( position, domain._center ) <= radiusSquared )
                continue;
            // 경계 밖에 선 참가자만 세계를 묻는다(안에 선 참가자마다 트리를 훑으면 참가자² 이다). 더 깊은 새 세계에 든 참가자는 그 세계의 경계가 지킨다
            if ( bNestedCollected == false )
            {
                _tree.collectNestedWorldMembers( serial, _listNestedMember );
                bNestedCollected = true;
            }
            if ( std::binary_search( _listNestedMember.begin(), _listNestedMember.end(), member._object ) )
                continue;
            if ( domain._bExitAllowed )
            {
                if ( domain._mode == DomainMode::NewWorld )
                    sendBack( manager, *pObject, member );
                _listLeaving.push_back( member._object );
                continue;
            }
            const float3 outward = ( position - domain._center ).getHorizontal().normalizedOr( float3{ 0.0f, 0.0f, 0.0f }, MathUtil::kLooseEpsilon );
            float3       inside  = domain._center + outward * ( domain._radius * kClampInside );
            inside._y            = position._y;
            moveTo( manager, *pObject, inside );
        }
        for ( const GameObjectHandle leaving : _listLeaving )
        {
            _tree.removeMember( serial, leaving );
        }
    }

    void DomainDirectorComponent::close( GameObjectManager& manager, uint32 serial )
    {
        vector<uint32> listSerial;
        _tree.collectCloseOrder( serial, listSerial );
        for ( const uint32 closing : listSerial )
        {
            const DomainState* const pDomain = _tree.find( closing );
            if ( pDomain == nullptr )
                continue;
            if ( pDomain->_mode == DomainMode::NewWorld )
            {
                for ( const DomainMember& member : pDomain->_listMember )
                {
                    GameObject* const pObject = manager.resolveGameObject( member._object );
                    if ( pObject != nullptr && _tree.findWorld( member._object ) == closing )
                        sendBack( manager, *pObject, member );
                }
                SceneSubLevelSubsystem&                      subLevels = manager.getSubsystem<SceneSubLevelSubsystem>();
                const fixed_string<constant::buffer::kMax64> name      = makeSubLevelName( closing );
                SubLevelState                                state{ SubLevelState::Loading };
                if ( subLevels.findSubLevelState( name.c_str(), state ) && state != SubLevelState::Removing )
                    (void)subLevels.removeSubLevel( name.c_str() ); // 방금 찾은 이름이다
            }
            _tree.erase( closing );
        }
    }

    fixed_string<constant::buffer::kMax64> DomainDirectorComponent::makeSubLevelName( uint32 serial )
    {
        fixed_string<constant::buffer::kMax64> name;
        formatstring( name, "Domain_%#", serial );
        return name;
    }

    void DomainDirectorComponent::sendBack( GameObjectManager& manager, GameObject& object, const DomainMember& member )
    {
        moveTo( manager, object, member._returnPosition );
        SubLevelMemberComponent::assign( object, member._returnWorld );
    }

    void DomainDirectorComponent::moveTo( GameObjectManager& manager, GameObject& object, const float3& position )
    {
        const SceneComponent* const pRoot = object.getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return;
        const float3 current = pRoot->getWorldPosition();
        const float3 target  = manager.getWorldOrigin().toLocal( position );
        manager.traverseLink( object, SceneLinkTransform::make( current, quaternion::Identity, target, quaternion::Identity, false ) );
    }
} // namespace sw
