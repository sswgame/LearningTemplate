#include "pch.h"

#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSyncSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        struct EditorSelectionSubsystemInternal
        {
            /** @brief 선택 @p inoutSelection 에 @p listValue 를 모드 @p mode 로 적용합니다. 오브젝트 · 에셋 선택이 같은 접기를 쓴다(`UniqueList::apply`). */
            template <typename T>
            static void applySelection( UniqueList<T>& inoutSelection, const vector<T>& listValue, SelectionMode mode )
            {
                if ( mode == SelectionMode::Replace )
                {
                    inoutSelection.clear();
                    inoutSelection.reserve( listValue.size() );
                }
                inoutSelection.apply( listValue, [mode]( bool bSelected )
                { return mode == SelectionMode::Remove || ( mode == SelectionMode::Toggle && bSelected ); } );
            }
        };
    } // namespace

    void EditorSelectionSubsystem::selectObject( GameObject* pObject, SelectionMode mode )
    {
        if ( mode == SelectionMode::Replace )
        {
            pruneInvalid();
            const bool bOnlySelected = pObject != nullptr && _selectedObject.size() == 1 && _selectedObject.front() == pObject->getHandle();
            if ( bOnlySelected )
                return;
        }
        selectObjects( vector<GameObject*>{ pObject }, mode );
    }

    void EditorSelectionSubsystem::selectObjects( const vector<GameObject*>& listSelectedObject, SelectionMode mode )
    {
        // 빼기만 하는 고르기는 사라진 핸들과 상관없으므로 선택 전체를 풀지 않는다 — 되돌리기 · 삭제가 오브젝트마다 빼기를 부른다.
        if ( mode != SelectionMode::Remove )
            pruneInvalid();

        vector<GameObjectHandle> listHandle;
        listHandle.reserve( listSelectedObject.size() );
        for ( const GameObject* pObject : listSelectedObject )
        {
            if ( pObject != nullptr && pObject->getHandle().isValid() )
                listHandle.push_back( pObject->getHandle() );
        }
        EditorSelectionSubsystemInternal::applySelection( _selectedObject, listHandle, mode );
        notifyChanged();
    }

    bool EditorSelectionSubsystem::hasObject( const GameObject* pObject ) const
    {
        if ( pObject == nullptr )
            return false;
        return _selectedObject.contains( pObject->getHandle() );
    }

    GameObject* EditorSelectionSubsystem::getPrimaryObject() const
    {
        if ( _selectedObject.empty() )
            return nullptr;
        return findObject( _selectedObject.front() );
    }

    uint64 EditorSelectionSubsystem::getPrimaryObjectID() const
    {
        const GameObject* pPrimary = getPrimaryObject();
        return pPrimary != nullptr ? pPrimary->getObjectID() : 0;
    }

    void EditorSelectionSubsystem::getSelectedObjects( vector<GameObject*>& outListObject ) const
    {
        outListObject.clear();
        outListObject.reserve( _selectedObject.size() );
        GameObjectManager* pManager = findObjectManager();
        for ( const GameObjectHandle handle : _selectedObject )
        {
            GameObject* pObject = resolveIn( pManager, handle );
            if ( pObject != nullptr )
                outListObject.push_back( pObject );
        }
    }

    bool EditorSelectionSubsystem::hasLiveSelectedObject() const
    {
        GameObjectManager* pManager = findObjectManager();
        for ( const GameObjectHandle handle : _selectedObject )
        {
            if ( resolveIn( pManager, handle ) != nullptr )
                return true;
        }
        return false;
    }

    bool EditorSelectionSubsystem::hasParentedSelectedObject() const
    {
        GameObjectManager* pManager            = findObjectManager();
        const uint64       structureGeneration = pManager != nullptr ? pManager->getStructureGeneration() : 0;
        const bool         bSameAsLast         = structureGeneration == _parentedStructureGeneration && _revision == _parentedRevision;
        if ( structureGeneration != 0 && bSameAsLast )
            return _bHasParented == SW_TRUE;
        _parentedRevision            = _revision;
        _parentedStructureGeneration = structureGeneration;
        _bHasParented                = SW_FALSE;
        for ( const GameObjectHandle handle : _selectedObject )
        {
            const GameObject* pObject = resolveIn( pManager, handle );
            if ( pObject != nullptr && pObject->getParent() != nullptr )
            {
                _bHasParented = SW_TRUE;
                break;
            }
        }
        return _bHasParented == SW_TRUE;
    }

    const vector<GameObjectHandle>& EditorSelectionSubsystem::updateCandidates( StructureFilter hasParts ) const
    {
        size_t slot = 0;
        while ( slot < _listCandidates.size() && _listCandidates[slot]._hasParts != hasParts )
        {
            ++slot;
        }
        if ( slot == _listCandidates.size() )
            _listCandidates.push_back( Candidates{ hasParts } );
        Candidates&        candidates          = _listCandidates[slot];
        GameObjectManager* pManager            = findObjectManager();
        const uint64       structureGeneration = pManager != nullptr ? pManager->getStructureGeneration() : 0;
        const bool         bSameAsLast         = structureGeneration == candidates._structureGeneration && _revision == candidates._revision;
        if ( structureGeneration != 0 && bSameAsLast )
            return candidates._listHandle;
        candidates._revision            = _revision;
        candidates._structureGeneration = structureGeneration;
        candidates._listHandle.clear();
        for ( const GameObjectHandle handle : _selectedObject )
        {
            const GameObject* pObject = resolveIn( pManager, handle );
            if ( pObject != nullptr && hasParts( *pObject ) )
                candidates._listHandle.push_back( handle );
        }
        return candidates._listHandle;
    }

    void EditorSelectionSubsystem::getSelectedObjectIDs( vector<uint64>& outListID ) const
    {
        outListID.clear();
        outListID.reserve( _selectedObject.size() );
        GameObjectManager* pManager = findObjectManager();
        for ( const GameObjectHandle handle : _selectedObject )
        {
            const GameObject* pObject = resolveIn( pManager, handle );
            if ( pObject != nullptr )
                outListID.push_back( pObject->getObjectID() );
        }
    }

    void EditorSelectionSubsystem::getTopLevelObjects( vector<GameObject*>& outListObject ) const
    {
        GameObjectManager* pManager            = findObjectManager();
        const uint64       structureGeneration = pManager != nullptr ? pManager->getStructureGeneration() : 0;
        const bool         bSameAsLast         = structureGeneration == _topLevelStructureGeneration && _revision == _topLevelRevision;
        if ( structureGeneration != 0 && bSameAsLast )
        {
            outListObject.clear();
            outListObject.reserve( _listTopLevel.size() );
            for ( const GameObjectHandle handle : _listTopLevel )
            {
                GameObject* pObject = resolveIn( pManager, handle );
                if ( pObject != nullptr )
                    outListObject.push_back( pObject );
            }
            return;
        }
        vector<GameObject*> listSelected;
        getSelectedObjects( listSelected );
        outListObject                = filterTopLevel( listSelected );
        _topLevelRevision            = _revision;
        _topLevelStructureGeneration = structureGeneration;
        _listTopLevel.clear();
        _listTopLevel.reserve( outListObject.size() );
        for ( const GameObject* pObject : outListObject )
        {
            _listTopLevel.push_back( pObject->getHandle() );
        }
    }

    vector<GameObject*> EditorSelectionSubsystem::filterTopLevel( const vector<GameObject*>& listObject )
    {
        // 조상 확인을 해시 집합으로 한다. 오브젝트 × 깊이이며, 목록 전체를 조상마다 훑지 않는다(8000 개 선택이면 그쪽이 제곱이다).
        unordered_set<const GameObject*> uniquePicked;
        uniquePicked.reserve( listObject.size() );
        for ( const GameObject* pObject : listObject )
        {
            if ( pObject != nullptr )
                uniquePicked.insert( pObject );
        }
        vector<GameObject*> listRoot;
        listRoot.reserve( listObject.size() );
        for ( GameObject* pObject : listObject )
        {
            if ( pObject == nullptr )
                continue;
            bool bAncestorPicked = false;
            for ( const GameObject* pParent = pObject->getParent(); pParent != nullptr && bAncestorPicked == false; pParent = pParent->getParent() )
            {
                bAncestorPicked = ContainerUtil::contains( uniquePicked, pParent );
            }
            if ( bAncestorPicked == false )
                listRoot.push_back( pObject );
        }
        return listRoot;
    }

    void EditorSelectionSubsystem::selectAsset( string_view assetPath, SelectionMode mode )
    {
        const bool bOnlySelected = _selectedAsset.size() == 1 && _selectedAsset.front() == assetPath;
        if ( mode == SelectionMode::Replace && bOnlySelected )
            return;
        selectAssets( vector<string>{ string{ assetPath } }, mode );
    }

    void EditorSelectionSubsystem::selectAssets( const vector<string>& listAssetPath, SelectionMode mode )
    {
        // `selectObjects` 와 같은 접기다. 빈 경로는 고르지 않는다.
        vector<string> listPath;
        listPath.reserve( listAssetPath.size() );
        for ( const string& path : listAssetPath )
        {
            if ( path.empty() == false )
                listPath.push_back( path );
        }
        EditorSelectionSubsystemInternal::applySelection( _selectedAsset, listPath, mode );
        notifyChanged();
    }

    void EditorSelectionSubsystem::remapAssets( const unordered_map<string, string>& mapOldToNew )
    {
        if ( mapOldToNew.empty() || _selectedAsset.empty() )
            return;

        // 목록을 새 id 로 다시 쓰고 색인을 새로 만든다. 칸마다 색인을 고치면 A→B · B→C 처럼 이어 옮길 때 아직 안 바꾼 옛 B 와 겹쳐 보인다.
        bool               bChanged = false;
        UniqueList<string> remapped;
        remapped.reserve( _selectedAsset.size() );
        for ( string& selectedAsset : _selectedAsset.takeAll() )
        {
            const auto it = mapOldToNew.find( selectedAsset );
            if ( it != mapOldToNew.end() )
            {
                selectedAsset = it->second;
                bChanged      = true;
            }
            (void)remapped.add( selectedAsset ); // 두 id 가 한 새 id 로 모이면 앞 칸 하나만 남는다
        }
        _selectedAsset = std::move( remapped );
        if ( bChanged )
            notifyChanged();
    }

    bool EditorSelectionSubsystem::hasAsset( string_view assetPath ) const
    {
        return _selectedAsset.contains( assetPath );
    }

    string_view EditorSelectionSubsystem::getPrimaryAsset() const
    {
        if ( _selectedAsset.empty() )
            return {};
        return _selectedAsset.front();
    }

    void EditorSelectionSubsystem::clearObjectSelection()
    {
        if ( _selectedObject.empty() == false )
        {
            _selectedObject.clear();
            notifyChanged();
        }
    }

    void EditorSelectionSubsystem::clearAssetSelection()
    {
        if ( _selectedAsset.empty() == false )
        {
            _selectedAsset.clear();
            notifyChanged();
        }
    }

    void EditorSelectionSubsystem::clearAll()
    {
        const bool bHadObjects = _selectedObject.empty() == false;
        const bool bHadAssets  = _selectedAsset.empty() == false;

        _selectedObject.clear();
        _selectedAsset.clear();

        if ( bHadObjects || bHadAssets )
            notifyChanged();
    }

    void EditorSelectionSubsystem::pruneInvalid()
    {
        GameObjectManager* pManager    = findObjectManager();
        const size_t       removeCount = _selectedObject.removeIf( [pManager]( GameObjectHandle handle )
        { return resolveIn( pManager, handle ) == nullptr; } );
        if ( removeCount > 0 )
            notifyChanged();
    }

    EditorSelectionSubsystem::~EditorSelectionSubsystem()
    {
        if ( isPreviewScope() )
            unlinkPreviewScope();
    }

    void EditorSelectionSubsystem::linkPreviewScope( Scene& scene, CommandStack& stack )
    {
        _selectedObject.clear();
        _pPreviewScene       = &scene;
        _pPreviewStack       = &stack;
        _previewRegistration = editor::registerPreviewSelection( *this );
    }

    void EditorSelectionSubsystem::unlinkPreviewScope()
    {
        _previewRegistration.reset(); // 목록에서 빠지고, 대상 선택이었으면 메인으로 돌아온다(구독의 해제)
        _selectedObject.clear();
        _pPreviewScene = nullptr;
        _pPreviewStack = nullptr;
    }

    Scene* EditorSelectionSubsystem::getScene() const
    {
        return _pPreviewScene != nullptr ? _pPreviewScene : editor::getActiveScene();
    }

    GameObjectManager* EditorSelectionSubsystem::findObjectManager() const
    {
        return Scene::findObjectManager( getScene() );
    }

    GameObject* EditorSelectionSubsystem::findObject( GameObjectHandle handle ) const
    {
        return resolveIn( findObjectManager(), handle );
    }

    GameObject* EditorSelectionSubsystem::resolveIn( GameObjectManager* pManager, GameObjectHandle handle )
    {
        return ( pManager != nullptr && handle.isValid() ) ? pManager->resolveGameObject( handle ) : nullptr;
    }

    uint64 EditorSelectionSubsystem::makeSceneDigest() const
    {
        const GameObjectManager* pManager = Scene::findObjectManager( getScene() );
        if ( pManager == nullptr )
            return 0;
        return Hasher{}.add( _revision ).add( pManager->getStructureGeneration() ).add( pManager->getTransformHierarchy().getGeneration() ).finish();
    }

    void EditorSelectionSubsystem::notifyChanged()
    {
        ++_revision;
        // 바뀐 선택이 겨누는 선택이 된다 — 미리보기 창에서 고르면 그 창의 것, 메인에서 고르면 메인으로 돌아온다.
        editor::setFocusedSelection( isPreviewScope() ? this : nullptr );
        // 동기화 채널에 자기 문맥으로 알린다 — 선택은 옮기지 않고, 받는 쪽이 따를 문맥을 고른다(`EditorSelectionSyncSubsystem`).
        EditorSelectionSyncSubsystem* pSync = editor::findSubsystem<EditorSelectionSyncSubsystem>();
        if ( pSync != nullptr )
            pSync->onSelectionChanged( *this );
        if ( _onSelectionChanged.isBound() )
            _onSelectionChanged();
    }
} // namespace sw::editor
