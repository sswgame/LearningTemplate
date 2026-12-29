/**
 * @file DomainDirectorComponent.cpp
 * @brief 영역 선포의 디렉터입니다. 영역을 열고(새 세계 · 제자리), 경계를 지키고, 끝나면 자식부터 접어 참가자를 돌려보냅니다. 씬에 하나 둡니다.
 * @details 새 세계는 하위 레벨을 공간에 떨어뜨려 놓고 참가자를 링크 변환(`GameObjectManager::traverseLink`)으로 옮긴다(언리얼 LoadLevelInstance + 텔레포트). 소속은 규칙(`DomainTree`)이 정하고
 *          카메라가 정하지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Link/SceneLinkSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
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

#include "Game/Framework/Kits/Feature/World/Domain/DomainTree.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class DomainDirectorComponent
     * @brief 파일 머리말 참고. 선언은 게임 코드(`declareDomain`)나 개발 명령 `domain.declare` 로, 거두기는 `closeDomain` · `domain.close` 로 합니다.
     */
    REFLECT( Category = "Domain", DisplayName = "Domain Director", Tooltip = "Declares and runs domains: separate worlds or in-place fields around a caster" )
    class DomainDirectorComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup   = TickGroup::PostPhysics; ///< 참가자가 이번 프레임에 움직인 뒤 경계를 본다
        static constexpr float32   kClampInside = 0.98f;                  ///< 나갈 수 없는 경계에서 되돌려 놓는 반경 비율(경계에 걸려 다시 밖으로 판정되지 않게)

        explicit DomainDirectorComponent( GameObject& owner );
        ~DomainDirectorComponent() override;

        void onBeginPlay() override;
        /** @brief 디렉터만 지워지면 연 영역을 모두 닫습니다(참가자를 돌려보내고 하위 레벨을 내린다). 씬 정리 · 모듈 다시 읽기는 지움 표시가 없어 건드리지 않는다. */
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief @p caster 가 영역 @p defID 를 엽니다(게임 스레드 · 틱 밖). 규칙이 거절하면 까닭을 남기고 false 입니다. 새 세계는 하위 레벨을 다 읽은 뒤에 참가자가 옮겨집니다. */
        [[nodiscard]] bool declareDomain( const GameObject& caster, const hashed_string& defID );
        /** @brief 영역 @p serial 과 그 자손을 자식부터 닫습니다(게임 스레드 · 틱 밖). */
        void closeDomain( uint32 serial );

        [[nodiscard]] FUNCTION( DevCommand = "domain.declare", Tooltip = "Let an object declare a domain of the director's catalog" )
        bool declareByName( const hashed_string& casterName, const hashed_string& domainID );
        /** @brief @p casterName 이 연 가장 깊은 영역을 닫습니다. 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "domain.close", Tooltip = "Close the deepest domain an object has declared" )
        bool closeByName( const hashed_string& casterName );

        /** @brief 참가자가 든 영역 수입니다(여는 중은 빼고). */
        FUNCTION( Watch = "Domain.OpenCount", Tooltip = "Domains of the director that participants are in" )
        uint32 countOpenDomains() const;
        /** @brief @p objectName 이 든 가장 깊은 영역의 깊이입니다(바탕 세계 0). 없는 오브젝트면 값이 없습니다. */
        FUNCTION( Watch = "Domain.Depth", Tooltip = "Nesting depth of the domain the object named key is in (0 outside any domain)" )
        optional<int32> findDepth( const hashed_string& objectName ) const;

        const DomainTree& getTree() const { return _tree; }

    private:
        /** @brief 틱 뒤에 영역마다 시전자 · 시한 · 경계 · 읽기를 봅니다. */
        void advance( GameObjectManager& manager );
        /** @brief 미리 읽기를 켠 영역의 씬 파일을 씬 서비스에 청합니다(`SceneSubsystem::preloadScene`, 언리얼 레벨 프리스트리밍 자리). 선포하면 하위 레벨이 캐시에서 읽습니다. */
        void preloadWorlds();
        /** @brief 여는 영역의 참가자를 고르고(새 세계면 옮긴다) `Open` 으로 바꿉니다. */
        void enter( GameObjectManager& manager, DomainState& domain );
        /** @brief 죽은 참가자를 빼고, 경계를 넘은 참가자를 되돌리거나 내보냅니다. */
        void keepInside( GameObjectManager& manager, const DomainState& domain );
        /** @brief 새 세계를 읽었으면 들이고, 읽지 못했으면 영역을 지웁니다. */
        void pollOpening( GameObjectManager& manager, DomainState& domain );
        void close( GameObjectManager& manager, uint32 serial );

        /** @brief 영역 @p serial 이 연 새 세계(하위 레벨)의 이름입니다. */
        static fixed_string<constant::buffer::kMax64> makeSubLevelName( uint32 serial );
        /** @brief @p object 를 절대 자리 @p position 으로 옮깁니다(속도 · 보간 이력 · 카메라 · 내비를 함께 옮기는 링크 길). */
        static void moveTo( GameObjectManager& manager, GameObject& object, const float3& position );
        /** @brief 새 세계의 참가자를 들기 전 자리와 세계로 돌려보냅니다. */
        static void sendBack( GameObjectManager& manager, GameObject& object, const DomainMember& member );

    private:
        PROPERTY( Category = "Domain", DisplayName = "Catalog", Tooltip = "Domain catalog (<DomainCatalog>)", Required )
        AssetRef<DomainCatalog> _catalogPath{};
        PROPERTY( Category = "Domain", DisplayName = "World Origin", Tooltip = "Where the first new world is placed (absolute, meters)" )
        float3 _worldOrigin{ 0.0f, 0.0f, 500.0f };
        PROPERTY( Category = "Domain", DisplayName = "World Spacing", Tooltip = "Distance between new worlds along X", Min = 1.0, Units = m )
        float32 _worldSpacing{ 200.0f };
        PROPERTY( Category = "Domain", DisplayName = "Max Depth", Tooltip = "Domains nested inside each other at most", Min = 1 )
        int32 _maxDepth{ 2 };
        PROPERTY( Category = "Domain", DisplayName = "Max Concurrent", Tooltip = "Domains open at the same time at most", Min = 1 )
        int32 _maxConcurrent{ 4 };

        PROPERTY( RuntimeState )
        DomainTree _tree{};
        PROPERTY( NoSave )
        vector<string> _listPreloadScene{}; ///< 미리 읽어 붙들 새 세계 씬(`DomainDef::_bPreload`). 플레이를 시작할 때 카탈로그에서 모은다
        PROPERTY( NoSave )
        vector<uint32> _listAdvanceSerial{}; ///< `advance` 가 도는 영역 번호(프레임 그릇)
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listLeaving{}; ///< `keepInside` 가 훑은 뒤에 뺄 참가자(프레임 그릇)
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listNestedMember{}; ///< 더 깊은 새 세계에 든 참가자(정렬, 프레임 그릇)
        PROPERTY( NoSave )
        float32                       _pendingDelta{ 0.0f }; ///< 이번 틱의 게임 시간. 틱 뒤 작업이 시한을 흘린다
        SharedAssetRef<DomainCatalog> _pCatalog;
    };

    DomainDirectorComponent::DomainDirectorComponent( GameObject& owner )
        : Component{ owner }
        , _pCatalog{}
    {
    }

    DomainDirectorComponent::~DomainDirectorComponent() = default;

    void DomainDirectorComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _pCatalog = SharedAssetCache<DomainCatalog>::load( _catalogPath );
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
        SceneSubsystem* const pScenes = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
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

        Scene* const      pScene = game::ActiveSceneUtil::findActiveScene();
        SubLevelPlacement placement;
        placement._position = _worldOrigin + float3{ static_cast<float32>( domain._slot ) * _worldSpacing, 0.0f, 0.0f };
        domain._center      = placement._position;
        const bool bAdded   = pScene != nullptr && pScene->getObjectManager() == pManager &&
                              pManager->getSubsystem<SceneSubLevelSubsystem>().addSubLevel( *pScene, makeSubLevelName( *opened ).c_str(), pDef->_scene.get(), placement );
        if ( bAdded == false )
            _tree.remove( *opened ); // 까닭은 하위 레벨 서비스가 남겼다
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
        const bool    bFound = manager.getSubsystem<SceneSubLevelSubsystem>().tryGetSubLevelState( makeSubLevelName( domain._serial ).c_str(), state );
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
                if ( subLevels.tryGetSubLevelState( name.c_str(), state ) && state != SubLevelState::Removing )
                    (void)subLevels.removeSubLevel( name.c_str() ); // 방금 찾은 이름이다
            }
            _tree.remove( closing );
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

#include "DomainDirectorComponent.cpp.gen.inl"
