#include "pch.h"

#include "Engine/Scene/SceneSubLevelSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/FrameTimeBudget.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/Serialization/Serializer/Archive.h"

namespace sw
{
    // 짓는 일은 파괴를 처리한 뒤(`DestroyPost`)다 — 스트리밍 셀 · 데이터 레이어와 같은 자리다. 만든 오브젝트는 다음 프레임 병합에서 틱에 든다.
    // 앵커를 세울 때 자리 · 회전을 놓으므로(`beginBuild`) Transform 도 쓰기다.
    SW_SCENE_SUBSYSTEM( SceneSubLevelSubsystem, DestroyPost, SceneFrameAccess::make( SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform }, SceneDataKindSet{}, SceneDataKindSet{} ) )

    /** @brief 워커가 채우는 읽기 결과입니다. 워커는 `_listNode` 를 채운 뒤 `_state` 를 release 로 올리고, 게임 스레드는 acquire 로 본 뒤에만 `_listNode` 를 가져간다. */
    struct SceneSubLevelSubsystem::DocumentRead
    {
        atomic<uint8>                          _state{ static_cast<uint8>( AsyncLoadState::Pending ) };
        vector<SceneDocument::SceneObjectNode> _listNode;
    };

    namespace
    {
        struct SceneSubLevelInternal
        {
            /** @brief 멤버 이름의 앞머리를 가르는 글자입니다(씬 인스턴스 `SceneDocument::expandSceneInstances` 와 같다). */
            static constexpr const utf8* kNameSeparator = "/";
        };
    } // namespace

    SceneSubLevelSubsystem::SceneSubLevelSubsystem( GameObjectManager& manager )
        : _pScene{ nullptr }
        , _pManager{ &manager }
        , _readStage{}
        , _listSubLevel{}
        , _mapObjectSubLevel{}
    {
    }

    SceneSubLevelSubsystem::~SceneSubLevelSubsystem()
    {
        // 빼거나 씬을 내려 놓은 읽기도 스테이지에 남아 있을 수 있다 — 낸 적이 있으면 기다린다(이미 끝났으면 바로 돌아온다).
        TaskSubsystem* const pTaskManager = _readStage.isValid() ? engine::findSubsystem<TaskSubsystem>() : nullptr;
        if ( pTaskManager != nullptr )
            pTaskManager->waitStage( _readStage, "SceneSubLevelSubsystem" );
    }

    uint64 SceneSubLevelSubsystem::computeAnchorFileID( string_view name )
    {
        // 씬 인스턴스 범위와 같은 섞기 — 작은 파일 id 와 겹치지 않는 넓은 값이다. 대소문자를 가린다(이름이 곧 정체다).
        return SceneDocument::computeInstanceIDScope( Hash::compute( name.data(), name.size(), TextCase::Exact ) );
    }

    void SceneSubLevelSubsystem::makeMemberNodes( const SceneDocument& doc, string_view name, const uint64 anchorFileID, vector<SceneDocument::SceneObjectNode>& outListNode )
    {
        outListNode                                    = doc._listSceneObjectNode;
        const uint64                             scope = SceneDocument::computeInstanceIDScope( anchorFileID );
        StringBuilder<constant::buffer::kMax256> memberName;
        for ( SceneDocument::SceneObjectNode& member : outListNode )
        {
            member._instanceAnchorFileID = member._instanceAnchorFileID == 0 ? anchorFileID : ( member._instanceAnchorFileID ^ scope );
            member._fileID ^= scope;
            member._idScope ^= scope;            // 글 상태의 참조(내부 id → 평평한 id)
            member._cookedStateIDScope ^= scope; // 쿠킹된 바이너리 상태의 참조(쿠킹본 안에서 이미 평평한 id → 이 하위 레벨의 id)
            memberName.clear();
            memberName.appendFormat( "%#%#%#", name, SceneSubLevelInternal::kNameSeparator, member._name );
            member._name = string( memberName.view() );
        }
    }

    bool SceneSubLevelSubsystem::addSubLevel( Scene& scene, string_view name, string_view scenePath, const Placement& placement, SubLevelBuildStart start )
    {
        if ( scene.getObjectManager() != _pManager )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.WrongScene", "Sub-level '%#' was added to a scene this service does not belong to - it is not added", name );
            return false;
        }
        if ( _pScene != nullptr && _pScene != &scene )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.SceneChanged", "Sub-level '%#' was added to scene '%#' while sub-levels of another scene remain - it is not added", name, scene.getName() );
            return false;
        }
        // 빼는 중인 하위 레벨은 이름을 놓았다. 같은 갱신에서 빼기가 짓기보다 먼저 돌아 앵커의 파일 id 가 겹치지 않는다(빼고 바로 다시 더하기).
        const SubLevel* const pSameName  = findSubLevel( name );
        const bool            bNameTaken = pSameName != nullptr && pSameName->_state != SubLevelState::Removing;
        if ( name.empty() || bNameTaken )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.NameTaken", "Sub-level name '%#' is empty or already used - it is not added", name );
            return false;
        }
        if ( placement.isFinite() == false )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.PlacementInvalid", "Sub-level '%#' has a position or rotation that is not finite - it is not added", name );
            return false;
        }
        _pScene            = &scene;
        SubLevel& subLevel = pushSubLevel( name, scenePath, placement, {} );
        subLevel._start    = start;
        requestDocument( subLevel );
        return true;
    }

    void SceneSubLevelSubsystem::releaseBuild( string_view name )
    {
        if ( SubLevel* const pSubLevel = findSubLevel( name ) )
            pSubLevel->_start = SubLevelBuildStart::WhenRead;
    }

    bool SceneSubLevelSubsystem::isBuildHeld( string_view name ) const
    {
        const SubLevel* const pSubLevel = findSubLevel( name );
        return pSubLevel != nullptr && pSubLevel->_start == SubLevelBuildStart::OnRelease;
    }

    optional<SceneSubLevelSubsystem::Placement> SceneSubLevelSubsystem::findPlacement( string_view name ) const
    {
        const SubLevel* const pSubLevel = findSubLevel( name );
        return pSubLevel != nullptr ? optional<Placement>{ pSubLevel->_placement } : nullopt;
    }

    bool SceneSubLevelSubsystem::removeSubLevel( string_view name )
    {
        SubLevel* pSubLevel = findSubLevel( name );
        if ( pSubLevel == nullptr || pSubLevel->_state == SubLevelState::Removing )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.NotFound", "There is no sub-level named '%#' to remove", name );
            return false;
        }
        pSubLevel->_state = SubLevelState::Removing;
        return true;
    }

    void SceneSubLevelSubsystem::releaseObject( const uint64 objectID )
    {
        if ( _mapObjectSubLevel.erase( objectID ) == 0 )
            return;
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            (void)VectorUtil::removeValue( pSubLevel->_listObjectID, objectID );
        }
    }

    void SceneSubLevelSubsystem::endScene()
    {
        // 오브젝트는 씬이 모두 지운다 — 짓기 진행만 놓는다.
        _listSubLevel.clear();
        _mapObjectSubLevel.clear();
        _pScene = nullptr;
    }

    void SceneSubLevelSubsystem::onSceneCleared()
    {
        // 매니저가 오브젝트를 비웠다(세이브 복원) — 남길 오브젝트가 없다. 세이브에 실린 하위 레벨은 복원이 다시 세운다(`applySaveState`).
        _listSubLevel.clear();
        _mapObjectSubLevel.clear();
    }

    void SceneSubLevelSubsystem::onModuleUnloading( string_view moduleName )
    {
        (void)moduleName; // 셀과 같다 — 형식을 가리지 않고 짓던 것을 모두 버린다
        bool bAbandoned = false;
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            if ( pSubLevel->_state != SubLevelState::Building )
                continue;
            pSubLevel->_pBuild.reset(); // 배치를 잇지 않는다 — 지은 오브젝트는 아래에서 지운다
            unloadSubLevel( *pSubLevel );
            pSubLevel->_state = SubLevelState::Queued; // 읽은 노드는 남았다 — 다음 갱신이 앵커부터 다시 짓는다
            bAbandoned        = true;
        }
        if ( bAbandoned )
            rebuildObjectMap();
    }

    SceneSubLevelSubsystem::SubLevel* SceneSubLevelSubsystem::findSubLevel( string_view name )
    {
        return const_cast<SubLevel*>( static_cast<const SceneSubLevelSubsystem*>( this )->findSubLevel( name ) );
    }

    const SceneSubLevelSubsystem::SubLevel* SceneSubLevelSubsystem::findSubLevel( string_view name ) const
    {
        // 빼고 바로 다시 더하면 같은 이름이 둘이다(빼는 중 · 새것). 이름으로 찾는 길은 모두 새것을 본다.
        const SubLevel* pRemoving = nullptr;
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            if ( pSubLevel->_name != name )
                continue;
            if ( pSubLevel->_state != SubLevelState::Removing )
                return pSubLevel.get();
            pRemoving = pSubLevel.get();
        }
        return pRemoving;
    }

    SceneSubLevelSubsystem::SubLevel& SceneSubLevelSubsystem::pushSubLevel( string_view name, string_view scenePath, const Placement& placement, vector<SceneDocument::SceneObjectNode> listNode )
    {
        unique_ptr<SubLevel> pSubLevel = make_unique<SubLevel>();
        pSubLevel->_name               = name;
        pSubLevel->_scenePath          = scenePath;
        pSubLevel->_placement          = placement;
        pSubLevel->_anchorFileID       = computeAnchorFileID( name );
        pSubLevel->_listNode           = std::move( listNode );
        _listSubLevel.push_back( std::move( pSubLevel ) );
        return *_listSubLevel.back();
    }

    void SceneSubLevelSubsystem::requestDocument( SubLevel& subLevel )
    {
        subLevel._state                   = SubLevelState::Loading;
        subLevel._pRead                   = sw::make_shared<DocumentRead>();
        TaskArgs             args         = MakeTaskArgs( subLevel._pRead, subLevel._name, subLevel._scenePath, subLevel._anchorFileID );
        TaskSubsystem* const pTaskManager = engine::findSubsystem<TaskSubsystem>();
        if ( pTaskManager == nullptr )
        {
            readDocumentJob( args );
            return;
        }
        TaskHandle task = pTaskManager->emplaceTask( "SubLevelRead", SW_DELEGATE_FUNCTION( TaskArgsDelegate, SceneSubLevelSubsystem::readDocumentJob ), std::move( args ) );
        pTaskManager->addToStage( _readStage, task, "SubLevelRead" ); // 제출 전에 넣는다
        task.submit();
    }

    void SceneSubLevelSubsystem::readDocumentJob( const TaskArgs& args )
    {
        const shared_ptr<DocumentRead> pRead        = args.get<shared_ptr<DocumentRead>>( 0 );
        const string                   name         = args.get<string>( 1 );
        const string                   scenePath    = args.get<string>( 2 );
        const uint64                   anchorFileID = args.get<uint64>( 3 );
        SceneDocument                  doc{};
        bool                           bUsable = doc.load( AssetID{ scenePath } );
        if ( bUsable == false )
            SW_LOG_ERROR_ID( "SceneSubLevels.SceneNotLoaded", "Sub-level '%#' could not load scene '%#' - it is not added", name, scenePath );
        // 하위 레벨은 한 묶음으로 오르내린다 — 안을 셀 · 레이어로 다시 나누는 씬은 받지 않는다(그 상태를 들 곳이 없다).
        bool bSplit = doc._sceneSettings._bStreaming || doc._listStreamingCell.empty() == false || doc._sceneSettings._listDataLayer.empty() == false;
        for ( const SceneDocument::SceneObjectNode& node : doc._listSceneObjectNode )
        {
            bSplit = bSplit || node._listDataLayer.empty() == false;
        }
        if ( bUsable && bSplit )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.SceneNotAddable", "Sub-level '%#': scene '%#' streams cells or uses data layers - add it as a scene of its own instead", name, scenePath );
            bUsable = false;
        }
        if ( bUsable )
            makeMemberNodes( doc, name, anchorFileID, pRead->_listNode );
        pRead->_state.store( static_cast<uint8>( bUsable ? AsyncLoadState::Ready : AsyncLoadState::Failed ), std::memory_order_release );
    }

    void SceneSubLevelSubsystem::collectDocument( SubLevel& subLevel )
    {
        const AsyncLoadState state = static_cast<AsyncLoadState>( subLevel._pRead->_state.load( std::memory_order_acquire ) );
        if ( state == AsyncLoadState::Pending )
            return;
        subLevel._listNode = std::move( subLevel._pRead->_listNode );
        subLevel._state    = state == AsyncLoadState::Ready ? SubLevelState::Queued : SubLevelState::Failed; // 까닭은 읽은 쪽이 남겼다
        subLevel._pRead.reset();
    }

    void SceneSubLevelSubsystem::update( GameSeconds deltaTime )
    {
        (void)deltaTime;
        if ( _pScene == nullptr )
            return;

        // 1. 빼기 — 목록에서 지운다(짓는 중이면 짓기 진행도 함께 놓는다).
        for ( size_t index = _listSubLevel.size(); index > 0; --index )
        {
            SubLevel& subLevel = *_listSubLevel[index - 1];
            if ( subLevel._state != SubLevelState::Removing )
                continue;
            subLevel._pBuild.reset();
            unloadSubLevel( subLevel );
            _listSubLevel.erase( _listSubLevel.begin() + static_cast<ptrdiff_t>( index - 1 ) );
        }

        // 2. 짓기 — 더한 순서대로, 셀과 같은 시간 예산. 결정적 실행은 읽기를 그 프레임에 기다리고 예산(`FrameTimeBudget`)도 무제한이라 다 짓는다.
        FrameTimeBudget budget = FrameTimeBudget::fromDuration( Duration::fromMicroseconds( static_cast<int64>( _pScene->getSceneSettings()._addToWorldBudgetMicroseconds ) ) );
        buildSubLevels( budget, FrameJobCompletion::current().shouldFinishThisFrame() );
    }

    void SceneSubLevelSubsystem::buildRestoredSubLevels()
    {
        if ( _pScene == nullptr )
            return;
        FrameTimeBudget unlimited{};
        buildSubLevels( unlimited, true ); // 예산이 없어 한 번에 끝난다
    }

    void SceneSubLevelSubsystem::buildSubLevels( FrameTimeBudget& budget, const bool bWaitRead )
    {
        budget.start();
        bool bProgressed{ false };
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            SubLevel& subLevel = *pSubLevel;
            if ( subLevel._state == SubLevelState::Loading )
            {
                if ( bWaitRead && _readStage.isValid() )
                    engine::getSubsystem<TaskSubsystem>().waitStage( _readStage, "SceneSubLevelSubsystem (wait for document read)" );
                collectDocument( subLevel );
            }
            if ( subLevel._state == SubLevelState::Queued && subLevel._start == SubLevelBuildStart::WhenRead )
                beginBuild( subLevel );
            if ( subLevel._state != SubLevelState::Building )
                continue;
            if ( bProgressed && budget.isExhausted() )
                break;
            const Scene::CellBuildResult result = _pScene->continueCellBuild( *subLevel._pBuild, budget, bProgressed == false, subLevel._listObjectID );
            bProgressed                         = true;
            if ( result == Scene::CellBuildResult::InProgress )
                break;
            subLevel._pBuild.reset();
            includeAnchorObject( subLevel );
            if ( result == Scene::CellBuildResult::Done )
            {
                subLevel._state = SubLevelState::Loaded;
                if ( subLevel._anchorObjectID == 0 )
                    subLevel._anchorObjectID = _pScene->findObjectIDByFileID( subLevel._anchorFileID ); // 떠 둔 상태로 지었다 — 앵커가 그 안에 있었다
                rebuildObjectMap();
                SW_LOG_INFO_ID( "SceneSubLevels.Loaded", "Sub-level '%#' (%#) is loaded with %# objects", subLevel._name, subLevel._scenePath, static_cast<uint32>( subLevel._listObjectID.size() ) );
                continue;
            }
            SW_LOG_ERROR_ID( "SceneSubLevels.BuildFailed", "Sub-level '%#' could not build scene '%#' - it stays unloaded", subLevel._name, subLevel._scenePath );
            unloadSubLevel( subLevel ); // 반쯤 지은 것을 남기지 않는다
            subLevel._state = SubLevelState::Failed;
        }
    }

    void SceneSubLevelSubsystem::beginBuild( SubLevel& subLevel )
    {
        // 떠 둔 상태(세이브)에는 앵커가 씬 오브젝트로 들어 있다 — 그때는 짓기가 앵커를 함께 세운다.
        _pScene->recordWideFileID( subLevel._anchorFileID ); // 떠 둔 상태의 앵커는 인스턴스 멤버가 아니라 짓기가 넓은 id 인 줄 모른다
        bool bAnchorInNodes{ false };
        for ( const SceneDocument::SceneObjectNode& node : subLevel._listNode )
        {
            bAnchorInNodes = bAnchorInNodes || node._fileID == subLevel._anchorFileID;
        }
        if ( bAnchorInNodes == false )
        {
            GameObject*     pAnchor = _pManager->createGameObject( hashed_string( subLevel._name.c_str() ) );
            SceneComponent* pRoot   = pAnchor != nullptr ? pAnchor->addComponent<SceneComponent>() : nullptr;
            if ( pRoot == nullptr || _pScene->assignFileID( pAnchor->getObjectID(), subLevel._anchorFileID ) == false )
            {
                SW_LOG_ERROR_ID( "SceneSubLevels.AnchorNotMade", "Sub-level '%#' could not place its anchor object (its file id is taken) - it stays unloaded", subLevel._name );
                if ( pAnchor != nullptr )
                    _pManager->destroyGameObject( pAnchor );
                subLevel._state = SubLevelState::Failed;
                return;
            }
            // 자리는 절대 좌표다 — 원점을 옮긴 월드에서는 그 원점 기준으로 놓는다(세이브 · 서버 · 다른 프로세스와 같은 자리).
            pRoot->setLocalPosition( _pManager->getWorldOrigin().toLocal( subLevel._placement._position ) );
            pRoot->setLocalRotation( subLevel._placement._rotation );
            pAnchor->setAlwaysLoaded( true );                  // 스트리밍 셀이 런타임 스폰으로 삼키지 않는다 — 하위 레벨은 자기 단위로 오르내린다
            subLevel._anchorObjectID = pAnchor->getObjectID(); // 목록에는 짓기 뒤에 든다 — 셀 짓기는 목록을 "이 셀이 지은 것" 으로 보고 참조 대상에서 빼, 멤버가 앵커를 찾지 못한다
        }
        // 소속 표에는 지금 든다 — 짓는 중에 찍은 세이브가 앵커를 늘 올라 있는 오브젝트로 실으면, 복원한 하위 레벨이 앵커의 파일 id 를 얻지 못해 서지 않는다.
        rebuildObjectMap();
        subLevel._pBuild = _pScene->beginCellBuild( subLevel._listNode );
        subLevel._state  = SubLevelState::Building;
    }

    void SceneSubLevelSubsystem::includeAnchorObject( SubLevel& subLevel )
    {
        const bool bListed = std::find( subLevel._listObjectID.begin(), subLevel._listObjectID.end(), subLevel._anchorObjectID ) != subLevel._listObjectID.end();
        if ( subLevel._anchorObjectID != 0 && bListed == false )
            subLevel._listObjectID.insert( subLevel._listObjectID.begin(), subLevel._anchorObjectID );
    }

    void SceneSubLevelSubsystem::unloadSubLevel( SubLevel& subLevel )
    {
        includeAnchorObject( subLevel ); // 짓는 중에 빼도 앵커가 남지 않게
        for ( const uint64 objectID : subLevel._listObjectID )
        {
            _mapObjectSubLevel.erase( objectID );
        }
        if ( _pScene != nullptr )
            _pScene->unloadCell( subLevel._listObjectID );
        subLevel._listObjectID.clear();
        subLevel._anchorObjectID = 0;
    }

    void SceneSubLevelSubsystem::rebuildObjectMap()
    {
        _mapObjectSubLevel.clear();
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            if ( pSubLevel->_anchorObjectID != 0 )
                _mapObjectSubLevel[pSubLevel->_anchorObjectID] = pSubLevel->_anchorObjectID;
            if ( pSubLevel->_state == SubLevelState::Building )
                continue; // 지은 멤버는 아직 숨어 있다(`stageGameObjects`) — 다 지으면 든다
            for ( const uint64 objectID : pSubLevel->_listObjectID )
            {
                _mapObjectSubLevel[objectID] = pSubLevel->_anchorObjectID;
            }
        }
    }

    uint32 SceneSubLevelSubsystem::getLoadedSubLevelCount() const
    {
        uint32 count{ 0 };
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            count += pSubLevel->_state == SubLevelState::Loaded ? 1u : 0u;
        }
        return count;
    }

    bool SceneSubLevelSubsystem::findSubLevelState( string_view name, SubLevelState& outState ) const
    {
        const SubLevel* const pSubLevel = findSubLevel( name );
        if ( pSubLevel == nullptr )
            return false;
        outState = pSubLevel->_state;
        return true;
    }

    void SceneSubLevelSubsystem::collectSubLevelNames( vector<string>& outListName ) const
    {
        outListName.clear();
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            outListName.push_back( pSubLevel->_name );
        }
    }

    bool SceneSubLevelSubsystem::isListedObject( const uint64 objectID ) const
    {
        return _mapObjectSubLevel.find( objectID ) != _mapObjectSubLevel.end();
    }

    bool SceneSubLevelSubsystem::isObjectInSubLevel( string_view name, uint64 objectID ) const
    {
        const SubLevel* const pSubLevel = findSubLevel( name );
        return pSubLevel != nullptr && pSubLevel->_anchorObjectID != 0 && findAnchorObjectID( objectID ) == pSubLevel->_anchorObjectID;
    }

    optional<uint64> SceneSubLevelSubsystem::findAnchorObjectID( uint64 objectID ) const
    {
        if ( _pScene == nullptr || _mapObjectSubLevel.empty() )
            return nullopt;
        // 멤버에 붙은 자식(중첩 프리팹 부품 · 게임이 붙인 것)은 하위 레벨과 함께 선다. 부모가 지워져도 남는 것(탑승자)은 조상의 몫이 아니다.
        for ( const GameObject* pObject = _pManager->findGameObjectByID( objectID ); pObject != nullptr; pObject = pObject->isKeptWhenParentDestroyed() ? nullptr : pObject->getParent() )
        {
            const auto itAnchor = _mapObjectSubLevel.find( pObject->getObjectID() );
            if ( itAnchor != _mapObjectSubLevel.end() )
                return itAnchor->second;
        }
        return nullopt;
    }

    void SceneSubLevelSubsystem::writeSaveState( vector<uint8>& outBytes ) const
    {
        Archive                 arch;
        vector<const SubLevel*> listSaved;
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            const bool bSaved = pSubLevel->_state != SubLevelState::Failed && pSubLevel->_state != SubLevelState::Removing;
            if ( bSaved )
                listSaved.push_back( pSubLevel.get() );
        }
        arch << static_cast<uint32>( listSaved.size() );
        for ( const SubLevel* pSubLevel : listSaved )
        {
            // 씬은 GUID 로 적는다 — 세이브가 남은 뒤 씬을 옮겨도 풀린다.
            const string sceneReference = AssetIndex::makeIndexedReferenceText( pSubLevel->_scenePath );
            arch << string_view( pSubLevel->_name ) << string_view( sceneReference ) << pSubLevel->_placement._position << pSubLevel->_placement._rotation;
            // 다 지었으면 지금 떠서(앵커 포함 — 앵커가 옮겨졌을 수 있다), 짓는 중이면 아직 지을 내용 그대로다(앵커는 다시 세울 때 만든다).
            vector<SceneDocument::SceneObjectNode> listCaptured;
            const bool                             bLoaded = pSubLevel->_state == SubLevelState::Loaded && _pScene != nullptr;
            if ( bLoaded )
                _pScene->captureCellNodes( pSubLevel->_listObjectID, listCaptured );
            vector<uint8> bytes;
            SceneDocument::writeSavedNodes( bLoaded ? listCaptured : pSubLevel->_listNode, bytes );
            arch.writeSection( bytes.data(), bytes.size() );
            arch << static_cast<uint8>( pSubLevel->_state != SubLevelState::Loading ? 1u : 0u ); // 읽는 중이면 지을 씬 오브젝트가 아직 없다 — 복원이 문서를 다시 읽는다
        }
        outBytes.assign( arch.getData(), arch.getData() + arch.getSize() );
    }

    bool SceneSubLevelSubsystem::readSaveState( const uint8* pData, const size_t size, SaveState& outState )
    {
        outState = SaveState{};
        if ( pData == nullptr )
            return false;
        Archive arch( pData, size );
        uint32  count{ 0 };
        count = arch.readCount( sizeof( uint32 ) * 3 );
        if ( arch.isError() )
            return false;
        outState._listSubLevel.reserve( count );
        for ( uint32 index = 0; index < count; ++index )
        {
            SavedSubLevel saved;
            string        sceneReference;
            arch >> saved._name >> sceneReference >> saved._placement._position >> saved._placement._rotation;
            vector<uint8> bytes;
            uint8         read{ 0 };
            const bool    bSection = arch.readSection( bytes );
            arch >> read;
            saved._bRead = read != 0;
            // NaN 자리는 앵커를 NaN 에 세워 멤버의 월드 자리 · 셀 판정 · 물리가 모두 뒤틀린다. 깨진 세이브로 보고 쓰지 않는다.
            const bool bHeadRead  = bSection && arch.isError() == false;
            const bool bHeadValid = bHeadRead && saved._name.empty() == false && saved._placement.isFinite();
            if ( bHeadValid == false || SceneDocument::readSavedNodes( bytes.data(), bytes.size(), saved._listNode, "save game (sub-levels)", computeAnchorFileID( saved._name ) ) == false )
            {
                SW_LOG_ERROR_ID( "SceneSubLevels.SaveCorrupted", "Save game sub-levels could not be read - the save is not used" );
                outState = SaveState{};
                return false;
            }
            // 씬을 지우거나 옮긴 패치 뒤의 세이브다. 그 하위 레벨만 빼고 나머지는 복원한다(언리얼도 없는 레벨은 그 레벨만 못 올린다).
            expected<AssetReferenceTarget> scene = AssetIndex::readReferenceText( sceneReference );
            if ( scene.has_value() == false )
            {
                SW_LOG_ERROR_ID( "SceneSubLevels.SaveSceneMissing", "Save game sub-level '%#' names scene '%#' that is not in the content - that sub-level is not restored", saved._name, sceneReference );
                continue;
            }
            saved._scenePath = std::move( scene->_path );
            outState._listSubLevel.push_back( std::move( saved ) );
        }
        return arch.isError() == false;
    }

    void SceneSubLevelSubsystem::applySaveState( Scene& scene, SaveState state )
    {
        if ( scene.getObjectManager() != _pManager )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.SaveWrongScene", "The save's sub-levels were applied to a scene this service does not belong to - they are not restored" );
            return;
        }
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            unloadSubLevel( *pSubLevel ); // 복원은 비운 매니저 위다 — 남은 오브젝트가 있으면 세이브의 상태로 갈아 끼운다
        }
        _listSubLevel.clear();
        _mapObjectSubLevel.clear();
        _pScene = &scene;
        for ( SavedSubLevel& saved : state._listSubLevel )
        {
            if ( findSubLevel( saved._name ) != nullptr )
            {
                SW_LOG_ERROR_ID( "SceneSubLevels.SaveNameTwice", "The save carries sub-level '%#' twice - the later one is not restored", saved._name );
                continue;
            }
            SubLevel& subLevel = pushSubLevel( saved._name, saved._scenePath, saved._placement, std::move( saved._listNode ) );
            scene.recordWideFileID( subLevel._anchorFileID );
            scene.recordHeldFileIDs( subLevel._listNode ); // 떠 두며 준 파일 id(중첩 부품 · 붙은 자손) — 짓기 전에 새 id 와 겹치지 않게
            if ( saved._bRead == false )
                requestDocument( subLevel );
        }
    }

    SceneSubLevelSubsystem::State SceneSubLevelSubsystem::captureState() const
    {
        State state{};
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            if ( pSubLevel->_state != SubLevelState::Loaded )
                continue;
            state._listSubLevel.push_back( CapturedSubLevel{ pSubLevel->_name, pSubLevel->_scenePath, pSubLevel->_placement, pSubLevel->_anchorObjectID, pSubLevel->_listObjectID } );
        }
        return state;
    }

    void SceneSubLevelSubsystem::restoreState( Scene& scene, State state )
    {
        _listSubLevel.clear();
        _pScene = state._listSubLevel.empty() ? nullptr : &scene;
        for ( CapturedSubLevel& captured : state._listSubLevel )
        {
            SubLevel& subLevel       = pushSubLevel( captured._name, captured._scenePath, captured._placement, {} );
            subLevel._anchorObjectID = captured._anchorObjectID;
            subLevel._listObjectID   = std::move( captured._listObjectID );
            subLevel._state          = SubLevelState::Loaded;
        }
        rebuildObjectMap();
    }
} // namespace sw
