#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Domain/Component/DomainDirectorComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/World/Link/SceneLinkSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/Component/SceneWorldMemberComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"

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
            SW_LOG_ERROR_ID( "DomainDirector.CatalogNotLoaded", "영역 카탈로그 '%#' 를 읽지 못했습니다", _catalogPath.c_str() );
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
        if ( _tree.getDomains().empty() )
            return;
        _pendingDelta = context.getDeltaTime().count();
        // 영역이 열려 있는 동안만 미룬다. 참가자 · 하위 레벨은 남의 오브젝트라 틱이 쓸 수 없다.
        context.deferPostTickOnComponent( *this, []( DomainDirectorComponent& self, GameObjectManager& manager )
        { self.advance( manager ); } );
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

        Scene* const                           pScene = game::findActiveScene();
        fixed_string<constant::buffer::kMax64> name;
        formatSubLevelName( *opened, name );
        SubLevelPlacement placement;
        placement._position = _worldOrigin + float3{ static_cast<float32>( domain._slot ) * _worldSpacing, 0.0f, 0.0f };
        domain._center      = placement._position;
        const bool bAdded   = pScene != nullptr && pScene->getObjectManager() == pManager &&
                            pManager->getSubsystem<SceneSubLevelSubsystem>().addSubLevel( *pScene, name.c_str(), pDef->_scene.get(), placement );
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
        // 닫기가 목록을 바꾸므로 번호를 먼저 모은다
        vector<uint32> listSerial;
        for ( const DomainState& domain : _tree.getDomains() )
        {
            listSerial.push_back( domain._serial );
        }
        for ( const uint32 serial : listSerial )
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
            {
                // 세이브를 되돌린 뒤에도 배속이 서도록 프레임마다 적는다
                fixed_string<constant::buffer::kMax64> name;
                formatSubLevelName( serial, name );
                manager.getSubsystem<SceneLinkSubsystem>().setWorldTimeScale( name.c_str(), pDef->_timeScale );
            }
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
        fixed_string<constant::buffer::kMax64> name;
        formatSubLevelName( domain._serial, name );
        SubLevelState state{ SubLevelState::Loading };
        const bool    bFound = manager.getSubsystem<SceneSubLevelSubsystem>().findSubLevelState( name.c_str(), state );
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
            fixed_string<constant::buffer::kMax64> name;
            formatSubLevelName( domain._serial, name );
            SceneWorldMemberComponent::assign( *pObject, name.c_str() );
        }
        domain._phase = DomainPhase::Open;
    }

    void DomainDirectorComponent::keepInside( GameObjectManager& manager, const DomainState& domain )
    {
        const uint32               serial        = domain._serial;
        const uint32               world         = _tree.findWorldOfDomain( serial );
        const float32              radiusSquared = domain._radius * domain._radius;
        const vector<DomainMember> listMember    = domain._listMember; // 빼기가 목록을 바꾼다
        for ( const DomainMember& member : listMember )
        {
            GameObject* const pObject = manager.resolveGameObject( member._object );
            if ( pObject == nullptr )
            {
                _tree.removeMember( serial, member._object );
                continue;
            }
            const SceneComponent* const pRoot = pObject->getPrimarySceneComponent();
            if ( pRoot == nullptr || _tree.findWorld( member._object ) != world )
                continue; // 더 깊은 새 세계에 있다
            const float3 position = manager.getWorldOrigin().toAbsolute( pRoot->getWorldPosition() );
            if ( float3::getHorizontalDistanceSquared( position, domain._center ) <= radiusSquared )
                continue;
            if ( domain._bExitAllowed )
            {
                if ( domain._mode == DomainMode::NewWorld )
                    sendBack( manager, *pObject, member );
                _tree.removeMember( serial, member._object );
                continue;
            }
            const float3 outward = ( position - domain._center ).getHorizontal().normalizeOr( float3{ 0.0f, 0.0f, 0.0f }, MathUtil::kLooseEpsilon );
            float3       inside  = domain._center + outward * ( domain._radius * kClampInside );
            inside._y            = position._y;
            moveTo( manager, *pObject, inside );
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
                SceneSubLevelSubsystem&                subLevels = manager.getSubsystem<SceneSubLevelSubsystem>();
                fixed_string<constant::buffer::kMax64> name;
                formatSubLevelName( closing, name );
                SubLevelState state{ SubLevelState::Loading };
                if ( subLevels.findSubLevelState( name.c_str(), state ) && state != SubLevelState::Removing )
                    (void)subLevels.removeSubLevel( name.c_str() ); // 방금 찾은 이름이다
            }
            _tree.erase( closing );
        }
    }

    void DomainDirectorComponent::formatSubLevelName( uint32 serial, fixed_string<constant::buffer::kMax64>& outName )
    {
        (void)formatInto( outName, "Domain_%#", serial ); // 번호 열 자리까지라 넘치지 않는다
    }

    void DomainDirectorComponent::sendBack( GameObjectManager& manager, GameObject& object, const DomainMember& member )
    {
        moveTo( manager, object, member._returnPosition );
        SceneWorldMemberComponent::assign( object, member._returnWorld );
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
