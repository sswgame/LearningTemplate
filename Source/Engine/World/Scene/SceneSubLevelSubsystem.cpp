#include "pch.h"

#include "Engine/World/Scene/SceneSubLevelSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Scene/ISceneLoadListener.h"
#include "Engine/World/Scene/ScenePreloadList.h"

namespace sw
{
    // 짓는 일은 파괴를 처리한 뒤(`DestroyPost`)다 — 스트리밍 셀 · 데이터 레이어와 같은 자리다. 만든 오브젝트는 다음 프레임 병합에서 틱에 든다.
    // 앵커를 세울 때 자리 · 회전을 놓으므로(`beginBuild`) Transform 도 쓰기다.
    SW_SCENE_SUBSYSTEM( SceneSubLevelSubsystem, DestroyPost, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ) )

    SceneSubLevelSubsystem::SceneSubLevelSubsystem( GameObjectManager& manager )
        : _pScene{ nullptr }
        , _pManager{ &manager }
        , _readTaskGroup{}
        , _listSubLevel{}
        , _listHeldSubLevel{}
        , _contentSerial{ 0 }
    {
    }

    SceneSubLevelSubsystem::~SceneSubLevelSubsystem()
    {
        // 빼거나 씬을 내려 놓은 읽기도 태스크 그룹에 남아 있을 수 있다 — 낸 적이 있으면 기다린다(이미 끝났으면 바로 돌아온다).
        TaskSubsystem* const pTaskManager = _readTaskGroup.isValid() ? engine::EngineScopeUtil::findSubsystem<TaskSubsystem>() : nullptr;
        if ( pTaskManager != nullptr )
            pTaskManager->waitTaskGroup( _readTaskGroup, "SceneSubLevelSubsystem" );
    }

    uint64 SceneSubLevelSubsystem::computeAnchorFileID( string_view name )
    {
        // 씬 인스턴스 범위와 같은 섞기 — 작은 파일 id 와 겹치지 않는 넓은 값이다. 대소문자를 가린다(이름이 곧 정체다).
        return SceneDocument::computeInstanceIDScope( Hash::compute( name.data(), name.size(), TextCase::Exact ) );
    }

    void SceneSubLevelSubsystem::makeMemberNodes( const SceneDocument& doc, string_view name, const uint64 anchorFileID, vector<SceneDocument::GameObjectNode>& outListNode )
    {
        outListNode = doc._listGameObjectNode;
        rebaseMembers( outListNode, name, anchorFileID );
    }

    void SceneSubLevelSubsystem::rebaseMembers( vector<SceneDocument::GameObjectNode>& inoutListNode, string_view name, const uint64 anchorFileID )
    {
        const uint64 scope = SceneDocument::computeInstanceIDScope( anchorFileID );
        for ( SceneDocument::GameObjectNode& member : inoutListNode )
        {
            SceneDocument::rebaseMember( member, anchorFileID, name );
            member._cookedStateIDScope ^= scope; // 쿠킹된 바이너리 상태의 참조(쿠킹본 안에서 이미 평평한 id → 이 하위 레벨의 id)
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
        SubLevel& subLevel = addSubLevel( name, scenePath, placement, {} );
        subLevel._start    = start;
        if ( takeHeldState( subLevel ) == false )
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

    void SceneSubLevelSubsystem::discardHeldState( string_view name )
    {
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            if ( pSubLevel->_name == name && pSubLevel->_state == SubLevelState::Removing )
                pSubLevel->_bHold = false; // 내리기 전이다 — 다음 갱신이 상태를 뜨지 않는다
        }
        (void)VectorUtil::removeIf( _listHeldSubLevel, [name]( const HeldSubLevel& held )
        { return held._name == name; } );
    }

    bool SceneSubLevelSubsystem::stashSubLevel( string_view name, const float32 timeScale, const bool bSaveHeld )
    {
        SubLevel* const pSubLevel = findSubLevel( name );
        const bool      bFailed   = pSubLevel != nullptr && pSubLevel->_state == SubLevelState::Failed;
        if ( removeSubLevel( name ) == false || pSubLevel == nullptr ) // 없는 이름은 `removeSubLevel` 이 알리고 거절했다
            return false;
        pSubLevel->_bHold     = bFailed == false;
        pSubLevel->_timeScale = timeScale;
        pSubLevel->_bSaveHeld = bSaveHeld;
        return true;
    }

    bool SceneSubLevelSubsystem::takeHeldState( SubLevel& subLevel )
    {
        HeldSubLevel* const pHeld = VectorUtil::findBy<&HeldSubLevel::_name>( _listHeldSubLevel, subLevel._name );
        if ( pHeld == nullptr )
            return false;
        const bool bSamePosition = ( pHeld->_placement._position - subLevel._placement._position ).getLengthSquared() <= MathUtil::kEpsilon;
        const bool bSameRotation = ( pHeld->_placement._rotation - subLevel._placement._rotation ).getLengthSquared() <= MathUtil::kEpsilon;
        const bool bSame         = pHeld->_scenePath == subLevel._scenePath && bSamePosition && bSameRotation;
        // 셀이 있으면 격자 설정 · 색인을 문서에서 다시 읽어야 해, 상태만 옮기고 읽기를 잇는다
        const bool bNeedsRead = bSame && pHeld->_bHasCells;
        if ( bSame )
        {
            subLevel._listNode  = std::move( pHeld->_listNode );
            subLevel._heldSince = pHeld->_heldSince;
            subLevel._timeScale = pHeld->_timeScale;
        }
        if ( bNeedsRead )
        {
            const Duration away  = _pScene->getWorldTime() - pHeld->_heldSince;
            subLevel._cellState  = std::move( pHeld->_cells );
            subLevel._bKeepNodes = true;
            for ( SceneStreamingSubsystem::SavedCell& cell : subLevel._cellState._listCell )
            {
                if ( cell._bContentHeld )
                {
                    cell._awayTime = cell._awayTime + away;
                    cell._bLoaded  = false;
                }
            }
        }
        else if ( bSame )
        {
            subLevel._state = SubLevelState::Queued;
            subLevel._pRead.reset();
            SW_DEV_CALL( _sceneLoad, onSubLevelLoadStarted( *this, subLevel._name ) );
        }
        // 같은 이름을 다른 씬 · 자리에 더하면 떠 둔 상태는 쓸 곳이 없다
        (void)VectorUtil::removeIf( _listHeldSubLevel, [&subLevel]( const HeldSubLevel& held )
        { return held._name == subLevel._name; } );
        return bSame && bNeedsRead == false;
    }

    void SceneSubLevelSubsystem::stashState( SubLevel& subLevel )
    {
        HeldSubLevel held{};
        held._name      = subLevel._name;
        held._scenePath = subLevel._scenePath;
        held._placement = subLevel._placement;
        held._timeScale = subLevel._timeScale;
        held._bSaveHeld = subLevel._bSaveHeld;
        held._bHasCells = subLevel._listCell.empty() == false || subLevel._cellState._listCell.empty() == false || subLevel._bKeepNodes;
        if ( held._bHasCells && captureCells( subLevel, held._cells ) == false )
            held._cells = {}; // 까닭은 뜨는 쪽이 남겼다 — 셀은 문서 상태로 다시 선다
        const bool bBuilt = subLevel._pBuild == nullptr && subLevel._listObjectID.empty() == false;
        if ( bBuilt )
        {
            _pScene->captureNodesForUnload( subLevel._listObjectID, held._listNode );
            held._heldSince = _pScene->getWorldTime();
        }
        else if ( subLevel._heldSince.has_value() ) // 떠 둔 상태로 짓기 전이다 — 그 상태와 뜬 때를 그대로 든다
        {
            subLevel._pBuild.reset(); // 배치가 `_listNode` 를 가리킨다
            held._listNode  = std::move( subLevel._listNode );
            held._heldSince = *subLevel._heldSince;
        }
        else
        {
            return; // 문서 그대로라 다시 읽으면 된다
        }
        (void)VectorUtil::removeIf( _listHeldSubLevel, [&held]( const HeldSubLevel& other )
        { return other._name == held._name; } );
        _listHeldSubLevel.push_back( std::move( held ) );
    }

    void SceneSubLevelSubsystem::releaseObject( const uint64 anchorObjectID, const uint64 objectID )
    {
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            if ( pSubLevel->_anchorObjectID == anchorObjectID )
                (void)VectorUtil::removeValue( pSubLevel->_listObjectID, objectID );
        }
    }

    void SceneSubLevelSubsystem::endScene()
    {
        // 오브젝트는 씬이 모두 지운다 — 짓기 진행만 놓는다.
        clearSubLevels();
        _pScene = nullptr;
    }

    void SceneSubLevelSubsystem::onSceneCleared()
    {
        // 매니저가 오브젝트를 비웠다(세이브 복원) — 남길 오브젝트가 없다. 세이브에 실린 하위 레벨은 복원이 다시 세운다(`applySaveState`).
        clearSubLevels();
        ++_contentSerial;
    }

    void SceneSubLevelSubsystem::onModuleUnloading( string_view /*moduleName*/ )
    {
        // 셀과 같다 — 형식을 가리지 않고 짓던 것을 모두 버린다
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            pSubLevel->_preload.release();
            if ( pSubLevel->_state != SubLevelState::Building )
                continue;
            pSubLevel->_pBuild.reset(); // 배치를 잇지 않는다 — 지은 오브젝트는 아래에서 지운다
            unloadSubLevel( *pSubLevel );
            pSubLevel->_state = SubLevelState::Queued; // 읽은 노드는 남았다 — 다음 갱신이 앵커부터 다시 짓는다
        }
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

    SceneSubLevelSubsystem::SubLevel& SceneSubLevelSubsystem::addSubLevel( string_view name, string_view scenePath, const Placement& placement, vector<SceneDocument::GameObjectNode> listNode )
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
        SW_DEV_CALL( _sceneLoad, onSubLevelLoadStarted( *this, subLevel._name ) );
        subLevel._state                   = SubLevelState::Loading;
        subLevel._pRead                   = sw::make_shared<DocumentRead>();
        TaskArgs             args         = TaskArgs::make( subLevel._pRead, subLevel._name, subLevel._scenePath, subLevel._anchorFileID );
        TaskSubsystem* const pTaskManager = engine::EngineScopeUtil::findSubsystem<TaskSubsystem>();
        if ( pTaskManager == nullptr )
        {
            readDocumentJob( args );
            return;
        }
        (void)pTaskManager->launchBackground( _readTaskGroup, "SubLevelRead", SW_DELEGATE_FUNCTION( TaskArgsDelegate, SceneSubLevelSubsystem::readDocumentJob ), std::move( args ) );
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
        // 데이터 레이어를 쓰는 씬은 받지 않는다(레이어 상태를 들 곳이 없다). 셀은 하위 레벨마다의 격자가 든다(`addCellGrid`).
        if ( bUsable && doc.usesDataLayers() )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.SceneNotAddable", "Sub-level '%#': scene '%#' uses data layers - add it as a scene of its own instead", name, scenePath );
            bUsable = false;
        }
        if ( bUsable )
        {
            DocumentContent& content = pRead->getValueToFill();
            makeMemberNodes( doc, name, anchorFileID, content._listNode );
            content._listCell     = std::move( doc._listStreamingCell );
            content._settings     = doc._sceneSettings;
            content._contentPath  = doc._sourcePath;
            const string listPath = ScenePreloadList::makeListPath( scenePath );
            const bool   bHasList = listPath.empty() == false && AssetIO::hasAsset( AssetID{ listPath } );
            if ( bHasList == false && SceneContentPreload::isEnabled() )
                SceneContentPreload::collectNodeAssetPaths( content._listNode, content._listPreloadAsset ); // 쿠킹 전 소스 씬이다
            else if ( bHasList && ScenePreloadList::read( AssetID{ listPath }, content._listPreloadAsset ) == false )
                content._listPreloadAsset.clear(); // 읽지 못한 이유는 읽기가 남겼다. 짓기는 그대로 간다
        }
        pRead->publish( bUsable ? AsyncLoadState::Ready : AsyncLoadState::Failed );
    }

    void SceneSubLevelSubsystem::collectDocument( SubLevel& subLevel )
    {
        const AsyncLoadState state = subLevel._pRead->getState();
        if ( state == AsyncLoadState::Pending )
            return;
        DocumentContent& content = subLevel._pRead->getValue();
        if ( subLevel._bKeepNodes == false )
            subLevel._listNode = std::move( content._listNode );
        subLevel._listCell         = std::move( content._listCell );
        subLevel._cellSettings     = content._settings;
        subLevel._contentPath      = std::move( content._contentPath );
        subLevel._listPreloadAsset = std::move( content._listPreloadAsset );
        subLevel._state            = state == AsyncLoadState::Ready ? SubLevelState::Queued : SubLevelState::Failed; // 까닭은 읽은 쪽이 남겼다
        const bool bRotated        = subLevel._placement._rotation.getLengthSquared() > MathUtil::kEpsilon;
        if ( bRotated && subLevel._listCell.empty() == false )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.CellsRotated", "Sub-level '%#': scene '%#' streams cells and cannot be placed with a rotation - it is not added", subLevel._name, subLevel._scenePath );
            subLevel._state = SubLevelState::Failed;
        }
        subLevel._pRead.reset();
    }

    void SceneSubLevelSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        if ( _pScene == nullptr )
            return;

        // 1. 빼기 — 목록에서 지운다(짓는 중이면 짓기 진행도 함께 놓는다).
        // 내리는 동안 목록은 그대로 두고(내리기가 목록을 읽을 수 있다) 다 내린 뒤 한 번에 뺀다.
        for ( size_t index = _listSubLevel.size(); index > 0; --index )
        {
            SubLevel& subLevel = *_listSubLevel[index - 1];
            if ( subLevel._state != SubLevelState::Removing )
                continue;
            if ( subLevel._bHold )
                stashState( subLevel );
            subLevel._pBuild.reset();
            unloadSubLevel( subLevel );
        }
        VectorUtil::removeIf( _listSubLevel, []( const unique_ptr<SubLevel>& pSubLevel )
        { return pSubLevel->_state == SubLevelState::Removing; } );

        // 2. 짓기 — 더한 순서대로, 셀과 같은 시간 예산. 결정적 실행은 읽기를 그 프레임에 기다리고 예산(`FrameTimeBudget`)도 무제한이라 다 짓는다.
        FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( _pScene->getSceneSettings()._addToWorldBudgetMicroseconds );
        instantiateSubLevels( budget, DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() );
    }

    void SceneSubLevelSubsystem::instantiateRestoredSubLevels()
    {
        if ( _pScene == nullptr )
            return;
        FrameTimeBudget unlimited{};
        instantiateSubLevels( unlimited, true ); // 예산이 없어 한 번에 끝난다
        SceneStreamingSubsystem& streaming = _pManager->getSubsystem<SceneStreamingSubsystem>();
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            if ( SceneStreamingSubsystem::Grid* const pGrid = streaming.findSubLevelGrid( pSubLevel->_name ) )
                pGrid->instantiateRestoredCells();
        }
    }

    void SceneSubLevelSubsystem::addCellGrid( SubLevel& subLevel )
    {
        if ( subLevel._listCell.empty() )
            return;
        SceneStreamingSubsystem& streaming = _pManager->getSubsystem<SceneStreamingSubsystem>();
        // shortcut: 셀의 따라잡기 배속은 떠 둔 적이 있는 세계만 안다(처음 연 세계는 1). 링크가 연 배속 세계의 셀에 따라잡는 컴포넌트가 생기면 세계 시계의 배속을 넘긴다
        SceneStreamingSubsystem::SubLevelDesc desc{ subLevel._name, subLevel._contentPath, subLevel._cellSettings, subLevel._listCell, subLevel._placement._position, subLevel._timeScale, subLevel._anchorFileID, subLevel._anchorObjectID };
        if ( streaming.addSubLevel( *_pScene, std::move( desc ) ) == false )
            return; // 까닭은 격자가 남겼다
        streaming.findSubLevelGrid( subLevel._name )->applySaveState( std::move( subLevel._cellState ) );
        subLevel._cellState = {};
    }

    bool SceneSubLevelSubsystem::captureCells( const SubLevel& subLevel, SceneStreamingSubsystem::SaveState& outState ) const
    {
        const SceneStreamingSubsystem::Grid* const pGrid = _pManager->getSubsystem<SceneStreamingSubsystem>().findSubLevelGrid( subLevel._name );
        // 빼고 바로 다시 더한 같은 이름의 새것은 격자가 아직 없다
        if ( pGrid == nullptr || subLevel._state == SubLevelState::Loading )
        {
            outState = subLevel._cellState;
            return true;
        }
        return pGrid->captureSaveState( outState );
    }

    void SceneSubLevelSubsystem::instantiateSubLevels( FrameTimeBudget& budget, const bool bWaitRead )
    {
        budget.start();
        bool bProgressed{ false };
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            SubLevel& subLevel = *pSubLevel;
            if ( subLevel._state == SubLevelState::Loading && takeHeldState( subLevel ) == false )
            {
                if ( bWaitRead && _readTaskGroup.isValid() )
                    engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitTaskGroup( _readTaskGroup, "SceneSubLevelSubsystem (wait for document read)" );
                collectDocument( subLevel );
            }
            // 짓기 허락을 기다리는 동안에도 읽는다 — 허락한 프레임에 바로 짓는다.
            const bool bReadyToBuild = subLevel._state == SubLevelState::Queued && ( bWaitRead || subLevel._preload.update( subLevel._listNode, subLevel._listPreloadAsset ) );
            if ( bReadyToBuild && subLevel._start == SubLevelBuildStart::WhenRead )
                beginBuild( subLevel );
            if ( subLevel._state != SubLevelState::Building )
                continue;
            if ( bProgressed && budget.isExhausted() )
                break;
            const ActionResult result = _pScene->continueCellBuild( *subLevel._pBuild, budget, bProgressed == false, subLevel._listObjectID );
            bProgressed               = true;
            if ( result == ActionResult::Running )
                break;
            subLevel._pBuild.reset();
            includeAnchorObject( subLevel );
            if ( result == ActionResult::Succeeded )
            {
                subLevel._state = SubLevelState::Loaded;
                ++_contentSerial;
                SW_DEV_CALL( _sceneLoad, onSubLevelLoaded( *this, subLevel._name ) );
                if ( subLevel._anchorObjectID == 0 )
                    subLevel._anchorObjectID = _pScene->findObjectIDByFileID( subLevel._anchorFileID ); // 떠 둔 상태로 지었다 — 앵커가 그 안에 있었다
                addMembership( subLevel );
                if ( subLevel._heldSince.has_value() )
                {
                    const Duration away = _pScene->getWorldTime() - *subLevel._heldSince;
                    subLevel._heldSince.reset();
                    _pScene->catchUpObjects( subLevel._listObjectID, GameSeconds{ away.toSecondsFloat32() * subLevel._timeScale } );
                }
                addCellGrid( subLevel );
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
        _pScene->removeLiveNodes( subLevel._listNode, subLevel._anchorFileID );
        bool bAnchorInNodes{ false };
        for ( const SceneDocument::GameObjectNode& node : subLevel._listNode )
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
            pRoot->setZeroOriginPosition( subLevel._placement._position );
            pRoot->setLocalRotation( subLevel._placement._rotation );
            pAnchor->setAlwaysLoaded( true );                  // 스트리밍 셀이 런타임 스폰으로 삼키지 않는다 — 하위 레벨은 자기 단위로 오르내린다
            subLevel._anchorObjectID = pAnchor->getObjectID(); // 목록에는 짓기 뒤에 든다 — 셀 짓기는 목록을 "이 셀이 지은 것" 으로 보고 참조 대상에서 빼, 멤버가 앵커를 찾지 못한다
        }
        // 소속 표에는 지금 든다 — 짓는 중에 찍은 세이브가 앵커를 늘 올라 있는 오브젝트로 실으면, 복원한 하위 레벨이 앵커의 파일 id 를 얻지 못해 서지 않는다.
        addMembership( subLevel );
        subLevel._pBuild = _pScene->beginCellBuild( subLevel._listNode );
        subLevel._state  = SubLevelState::Building;
    }

    void SceneSubLevelSubsystem::includeAnchorObject( SubLevel& subLevel )
    {
        const bool bListed = VectorUtil::contains( subLevel._listObjectID, subLevel._anchorObjectID );
        if ( subLevel._anchorObjectID != 0 && bListed == false )
            subLevel._listObjectID.insert( subLevel._listObjectID.begin(), subLevel._anchorObjectID );
    }

    void SceneSubLevelSubsystem::unloadSubLevel( SubLevel& subLevel )
    {
        // 셀 오브젝트는 앵커의 자손이지만 묶음이 따로라 먼저 내린다
        _pManager->getSubsystem<SceneStreamingSubsystem>().removeSubLevel( subLevel._name );
        includeAnchorObject( subLevel ); // 짓는 중에 빼도 앵커가 남지 않게
        if ( _pScene != nullptr )
        {
            _pScene->getPartMembership().erase( subLevel._listObjectID );
            _pScene->unloadCell( subLevel._listObjectID );
        }
        subLevel._listObjectID.clear();
        subLevel._anchorObjectID = 0;
        ++_contentSerial;
    }

    void SceneSubLevelSubsystem::addMembership( const SubLevel& subLevel )
    {
        const Scene::Part part{ subLevel._anchorObjectID, 0, Scene::PartType::SubLevel };
        if ( subLevel._anchorObjectID != 0 )
            _pScene->getPartMembership().set( subLevel._anchorObjectID, part );
        _pScene->getPartMembership().set( subLevel._listObjectID, part );
    }

    void SceneSubLevelSubsystem::clearSubLevels()
    {
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            includeAnchorObject( *pSubLevel ); // 짓는 중이면 앵커가 목록에 없다
            _pScene->getPartMembership().erase( pSubLevel->_listObjectID );
        }
        _listSubLevel.clear();
        _listHeldSubLevel.clear();
        SW_DEV_CALL( _sceneLoad, onSubLevelsCleared( *this ) );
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

    bool SceneSubLevelSubsystem::tryGetSubLevelState( string_view name, SubLevelState& outState ) const
    {
        const SubLevel* const pSubLevel = findSubLevel( name );
        if ( pSubLevel == nullptr )
            return false;
        outState = pSubLevel->_state;
        return true;
    }

    string_view SceneSubLevelSubsystem::findSubLevelName( const uint64 objectID ) const
    {
        const optional<uint64> anchorID = findAnchorObjectID( objectID );
        if ( anchorID.has_value() == false )
            return string_view{};
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            if ( pSubLevel->_anchorObjectID == *anchorID )
                return pSubLevel->_name;
        }
        return string_view{};
    }

    void SceneSubLevelSubsystem::collectSubLevelNames( vector<string>& outListName ) const
    {
        outListName.clear();
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            outListName.push_back( pSubLevel->_name );
        }
    }

    bool SceneSubLevelSubsystem::isObjectInSubLevel( string_view name, uint64 objectID ) const
    {
        const SubLevel* const pSubLevel = findSubLevel( name );
        return pSubLevel != nullptr && pSubLevel->_anchorObjectID != 0 && findAnchorObjectID( objectID ) == pSubLevel->_anchorObjectID;
    }

    optional<uint64> SceneSubLevelSubsystem::findAnchorObjectID( uint64 objectID ) const
    {
        // 멤버에 붙은 자식(중첩 프리팹 부품 · 게임이 붙인 것)은 하위 레벨과 함께 선다.
        const Scene::Part* const pPart = _pScene != nullptr ? _pScene->getPartMembership().findInChain( _pManager->findGameObjectByID( objectID ), Scene::PartType::SubLevel ) : nullptr;
        return pPart != nullptr ? optional<uint64>{ pPart->_anchorObjectID } : nullopt;
    }

    void SceneSubLevelSubsystem::SavedSubLevel::serializeState( StateIO& io )
    {
        // 씬은 GUID 로 적는다 — 세이브가 남은 뒤 씬을 옮겨도 풀린다.
        string sceneReference = io.isWriting() ? AssetIndex::makeIndexedReferenceText( _scenePath ) : string{};
        io.value( _name );
        io.value( sceneReference );
        io.value( _placement._position );
        io.value( _placement._rotation );
        // NaN 자리는 앵커를 NaN 에 세워 멤버의 월드 자리 · 셀 판정 · 물리가 모두 뒤틀린다. 깨진 세이브로 보고 쓰지 않는다.
        if ( io.validate( _name.empty() == false && _placement.isFinite() ) == false )
            return;
        SceneDocument::serializeSavedNodes( io, _listNode, "save game (sub-levels)", computeAnchorFileID( _name ) );
        io.flag( _bRead );
        io.flag( _bHeld );
        io.value( _awayTime );
        io.value( _timeScale );
        io.flag( _bHasCells );
        io.flag( _bSaveHeld );
        _cells.serializeCells( io );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 씬을 지우거나 옮긴 패치 뒤의 세이브다. 그 하위 레벨만 빼고 나머지는 복원한다(언리얼도 없는 레벨은 그 레벨만 못 올린다) — 빈 경로가 그 표시다.
        expected<AssetReferenceTarget> scene = AssetIndex::readReferenceText( sceneReference );
        if ( scene.has_value() == false )
        {
            SW_LOG_ERROR_ID( "SceneSubLevels.SaveSceneMissing", "Save game sub-level '%#' names scene '%#' that is not in the content - that sub-level is not restored", _name, sceneReference );
            _scenePath.clear();
            return;
        }
        _scenePath = std::move( scene->_path );
    }

    void SceneSubLevelSubsystem::SaveState::serializeState( StateIO& io )
    {
        io.list( _listSubLevel, sizeof( uint32 ) * 3, [&io]( SavedSubLevel& subLevel )
        { io.value( subLevel ); } );
        io.end();
    }

    bool SceneSubLevelSubsystem::captureSaveState( SaveState& outState, const SerializePurpose purpose ) const
    {
        SaveState& state    = outState;
        state               = SaveState{};
        const bool bAllHeld = purpose != SerializePurpose::SaveGame; // 세이브에 싣지 않기로 떠 둔 것도 같은 실행의 스냅숏에는 싣는다
        for ( const unique_ptr<SubLevel>& pSubLevel : _listSubLevel )
        {
            // 빼는 중이라도 상태를 떠 둘 것(다 지었거나 떠 둔 상태로 짓던 것)은 싣는다
            const bool bStanding = pSubLevel->_pBuild == nullptr && pSubLevel->_listObjectID.empty() == false;
            const bool bHolding  = pSubLevel->_state == SubLevelState::Removing && pSubLevel->_bHold && ( bAllHeld || pSubLevel->_bSaveHeld ) && ( bStanding || pSubLevel->_heldSince.has_value() );
            const bool bSaved    = pSubLevel->_state != SubLevelState::Failed && ( pSubLevel->_state != SubLevelState::Removing || bHolding );
            if ( bSaved == false )
                continue;
            SavedSubLevel& saved = state._listSubLevel.emplace_back();
            saved._name          = pSubLevel->_name;
            saved._scenePath     = pSubLevel->_scenePath;
            saved._placement     = pSubLevel->_placement;
            saved._bRead         = pSubLevel->_state != SubLevelState::Loading || pSubLevel->_bKeepNodes; // 읽는 중이면 지을 씬 오브젝트가 아직 없다 — 복원이 문서를 다시 읽는다
            saved._bHasCells     = pSubLevel->_listCell.empty() == false || pSubLevel->_cellState._listCell.empty() == false || pSubLevel->_bKeepNodes;
            if ( saved._bHasCells && captureCells( *pSubLevel, saved._cells ) == false )
            {
                state = SaveState{};
                return false;
            }
            saved._bHeld     = bHolding;
            saved._bSaveHeld = pSubLevel->_bSaveHeld;
            saved._timeScale = pSubLevel->_timeScale;
            if ( pSubLevel->_heldSince.has_value() && _pScene != nullptr )
                saved._awayTime = _pScene->getWorldTime() - *pSubLevel->_heldSince;
            // 다 지었으면 지금 떠서(앵커 포함 — 앵커가 옮겨졌을 수 있다), 짓는 중이면 아직 지을 내용 그대로다(앵커는 다시 세울 때 만든다).
            const bool bBuilt = pSubLevel->_state == SubLevelState::Loaded || ( bHolding && bStanding );
            if ( bBuilt && _pScene != nullptr )
            {
                if ( _pScene->captureCellNodes( pSubLevel->_listObjectID, saved._listNode ) == false )
                {
                    state = SaveState{};
                    return false;
                }
            }
            else
            {
                saved._listNode = pSubLevel->_listNode;
            }
        }
        for ( const HeldSubLevel& held : _listHeldSubLevel )
        {
            if ( bAllHeld == false && held._bSaveHeld == false )
                continue;
            SavedSubLevel& saved                   = state._listSubLevel.emplace_back();
            static_cast<SubLevelContent&>( saved ) = static_cast<const SubLevelContent&>( held ); // 공용 칸만 옮긴다(`_heldSince` 는 `_awayTime` 이 된다)
            saved._bRead                           = true;
            saved._bHeld                           = true;
            if ( _pScene != nullptr )
                saved._awayTime = _pScene->getWorldTime() - held._heldSince;
        }
        return true;
    }

    bool SceneSubLevelSubsystem::readSaveState( const uint8* pData, const size_t size, SaveState& outState )
    {
        if ( StateIO::readBytes( pData, size, outState ) )
        {
            (void)VectorUtil::removeIf( outState._listSubLevel, []( const SavedSubLevel& saved )
            { return saved._scenePath.empty(); } );
            return true;
        }
        if ( pData == nullptr )
            return false;
        SW_LOG_ERROR_ID( "SceneSubLevels.SaveCorrupted", "Save game sub-levels could not be read - the save is not used" );
        return false;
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
        clearSubLevels();
        _pScene = &scene;
        for ( SavedSubLevel& saved : state._listSubLevel )
        {
            if ( saved._bHeld )
            {
                scene.recordWideFileID( computeAnchorFileID( saved._name ) );
                scene.recordHeldFileIDs( saved._listNode );
                const Duration heldSince = scene.getWorldTime() - saved._awayTime;
                _listHeldSubLevel.push_back( HeldSubLevel{ std::move( saved ), heldSince } );
                continue;
            }
            if ( findSubLevel( saved._name ) != nullptr )
            {
                SW_LOG_ERROR_ID( "SceneSubLevels.SaveNameTwice", "The save carries sub-level '%#' twice - the later one is not restored", saved._name );
                continue;
            }
            SubLevel& subLevel  = addSubLevel( saved._name, saved._scenePath, saved._placement, std::move( saved._listNode ) );
            subLevel._timeScale = saved._timeScale;
            if ( saved._awayTime > Duration{} )
                subLevel._heldSince = scene.getWorldTime() - saved._awayTime;
            scene.recordWideFileID( subLevel._anchorFileID );
            scene.recordHeldFileIDs( subLevel._listNode ); // 떠 두며 준 파일 id(중첩 부품 · 붙은 자손) — 짓기 전에 새 id 와 겹치지 않게
            subLevel._cellState  = std::move( saved._cells );
            subLevel._bKeepNodes = saved._bRead && saved._bHasCells;
            if ( saved._bRead == false || saved._bHasCells )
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
            state._listSubLevel.push_back( SubLevelSnapshot::Entry{ pSubLevel->_name, pSubLevel->_scenePath, pSubLevel->_placement, pSubLevel->_anchorObjectID, pSubLevel->_listObjectID } );
        }
        return state;
    }

    void SceneSubLevelSubsystem::restoreState( Scene& scene, State state )
    {
        // 앞뒤로 하위 레벨이 없으면 오르내린 것이 없다 — 번호를 올리면 플레이를 멈출 때마다 내비메시가 되돌린 씬을 플레이 때의 경계와 견준다.
        const bool bChanged = _listSubLevel.empty() == false || state._listSubLevel.empty() == false;
        _pManager->getSubsystem<SceneStreamingSubsystem>().clearSubLevelGrids();
        clearSubLevels(); // 떠 둔 상태는 캡처가 싣지 않는다 — 플레이 중에 생긴 것이 다음 플레이로 넘어가지 않는다
        _pScene = state._listSubLevel.empty() ? nullptr : &scene;
        for ( SubLevelSnapshot::Entry& captured : state._listSubLevel )
        {
            SubLevel& subLevel       = addSubLevel( captured._name, captured._scenePath, captured._placement, {} );
            subLevel._anchorObjectID = captured._anchorObjectID;
            subLevel._listObjectID   = std::move( captured._listObjectID );
            subLevel._state          = SubLevelState::Loaded;
            addMembership( subLevel );
        }
        if ( bChanged )
            ++_contentSerial;
    }
} // namespace sw
