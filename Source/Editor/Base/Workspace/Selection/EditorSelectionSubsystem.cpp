#include "pch.h"

#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSyncSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 선택을 적용하는 동안 값 하나의 상태입니다. */
        struct TouchState
        {
            bool _bListed{ false };   ///< 목록에 칸이 있다(뺐어도 접기 전까지는 남아 있다)
            bool _bSelected{ false }; ///< 지금 선택돼 있다
        };

        /**
         * @brief 선택 @p inoutListSelection 에 @p listValue 를 모드 @p mode 로 적용합니다. 오브젝트 · 에셋 선택이 같은 접기를 쓴다.
         * @details 선택은 고른 차례(맨 앞이 주 선택)라 정렬하지 않는다. 겹침은 @p listValue 의 정렬 사본에서 이분 탐색으로 보고 뺀 것은 끝에 한 번 접는다
         *          — ( 선택 수 + 목록 길이 ) × log( 목록 길이 )다. 한 호출에서 뺐다가 다시 넣은 것은 원래 칸에 남는다.
         */
        template <typename T>
        void applySelectionMode( vector<T>& inoutListSelection, const vector<T>& listValue, SelectionMode mode )
        {
            const SelectionModeInfo& info = SelectionModeInfo::get( mode );
            if ( info.isUnorderedReplace() )
                inoutListSelection.clear();

            vector<T> listTouched = listValue;
            VectorUtil::sortUnique( listTouched );
            const auto findTouched = [&listTouched]( const T& value ) -> optional<size_t>
            {
                const auto it = std::lower_bound( listTouched.begin(), listTouched.end(), value );
                return it != listTouched.end() && *it == value ? optional<size_t>{ static_cast<size_t>( it - listTouched.begin() ) } : nullopt;
            };
            vector<TouchState> listState( listTouched.size() ); // `listTouched` 와 같은 번호
            for ( const T& selected : inoutListSelection )
            {
                const optional<size_t> index = findTouched( selected );
                if ( index.has_value() )
                    listState[*index] = TouchState{ true, true };
            }
            for ( const T& value : listValue )
            {
                TouchState& state = listState[*findTouched( value )];
                state._bSelected  = state._bSelected ? info._bRemove == false : info._bAdd;
                if ( state._bSelected && state._bListed == false )
                {
                    inoutListSelection.push_back( value );
                    state._bListed = true;
                }
            }
            (void)VectorUtil::removeIf( inoutListSelection, [&]( const T& selected )
            {
                const optional<size_t> index = findTouched( selected );
                return index.has_value() && listState[*index]._bSelected == false;
            } );
        }
    } // namespace

    void EditorSelectionSubsystem::resetToFreshEditor()
    {
        clearAll();
        clearScrollToComponent();
    }

    void EditorSelectionSubsystem::selectObject( GameObject* pObject, SelectionMode mode )
    {
        if ( mode == SelectionMode::Replace )
        {
            pruneInvalid();
            const bool bOnlySelected = pObject != nullptr && _listSelectedObject.size() == 1 && _listSelectedObject.front() == pObject->getHandle();
            if ( bOnlySelected )
            {
                clearSelectedComponent();
                return;
            }
        }
        selectObjects( vector<GameObject*>{ pObject }, mode );
    }

    void EditorSelectionSubsystem::selectObjects( const vector<GameObject*>& listSelectedObject, SelectionMode mode )
    {
        const GameObjectHandle previousPrimary = getPrimaryHandle();
        // 빼기만 하는 고르기는 사라진 핸들과 상관없으므로 선택 전체를 풀지 않는다 — 되돌리기 · 삭제가 오브젝트마다 빼기를 부른다.
        if ( SelectionModeInfo::get( mode )._bAdd )
            pruneInvalid();

        vector<GameObjectHandle> listHandle;
        listHandle.reserve( listSelectedObject.size() );
        for ( const GameObject* pObject : listSelectedObject )
        {
            if ( pObject != nullptr && pObject->getHandle().isValid() )
                listHandle.push_back( pObject->getHandle() );
        }
        applySelectionMode( _listSelectedObject, listHandle, mode );
        // 빼기는 주 선택이 남아 있으면 그 컴포넌트를 그대로 둔다 — 다른 오브젝트를 지웠다고 풀리지 않는다.
        if ( SelectionModeInfo::get( mode )._bAdd || getPrimaryHandle() != previousPrimary )
            clearSelectedComponent();
        notifyChanged();
    }

    void EditorSelectionSubsystem::selectComponent( GameObject* pObject, const Component* pComp )
    {
        selectObject( pObject, SelectionMode::Replace );
        _selectedComponentID = pComp != nullptr ? pComp->getComponentID() : 0;
        // 소유자가 다른 컴포넌트는 되찾을 수 없으니 키를 비운다.
        const bool bComponentBelongsToObject = pObject != nullptr && pComp != nullptr && &pComp->getOwner() == pObject;
        if ( bComponentBelongsToObject )
            _selectedComponentKey = ComponentStableKey::makeKey( pComp );
        _scrollToComponentID = _selectedComponentID;
    }

    void EditorSelectionSubsystem::clearSelectedComponent()
    {
        _selectedComponentID = 0;
        _selectedComponentKey.clear();
    }

    void EditorSelectionSubsystem::refreshAfterRestore()
    {
        // 오브젝트는 원래 id 로 돌아왔다 — 선택(핸들)은 그대로 맞고, 플레이 중에 생긴 것만 빠진다. 컴포넌트는 다시 만들어져 번호가 바뀌었을 수 있어 씬 파일과 같은 키로 다시 찾는다.
        pruneInvalid();
        GameObject* const      pPrimary = getPrimaryObject();
        const Component* const pResolved =
            ( pPrimary != nullptr && _selectedComponentKey.empty() == false ) ? ComponentStableKey::findComponent( pPrimary, _selectedComponentKey ) : nullptr;
        if ( pResolved != nullptr )
            _selectedComponentID = pResolved->getComponentID();
        else
            clearSelectedComponent();
    }

    bool EditorSelectionSubsystem::hasObject( const GameObject* pObject ) const
    {
        if ( pObject == nullptr )
            return false;
        if ( _sortedRevision != _revision )
        {
            _listSortedObject = _listSelectedObject;
            VectorUtil::sort( _listSortedObject );
            _sortedRevision = _revision;
        }
        return std::binary_search( _listSortedObject.begin(), _listSortedObject.end(), pObject->getHandle() );
    }

    GameObject* EditorSelectionSubsystem::getPrimaryObject() const
    {
        if ( _listSelectedObject.empty() )
            return nullptr;
        return findObject( _listSelectedObject.front() );
    }

    uint64 EditorSelectionSubsystem::getPrimaryObjectID() const
    {
        const GameObject* pPrimary = getPrimaryObject();
        return pPrimary != nullptr ? pPrimary->getObjectID() : 0;
    }

    void EditorSelectionSubsystem::getSelectedObjects( vector<GameObject*>& outListObject ) const
    {
        outListObject.clear();
        outListObject.reserve( _listSelectedObject.size() );
        GameObjectManager* pManager = findObjectManager();
        for ( const GameObjectHandle handle : _listSelectedObject )
        {
            GameObject* pObject = resolveIn( pManager, handle );
            if ( pObject != nullptr )
                outListObject.push_back( pObject );
        }
    }

    bool EditorSelectionSubsystem::hasLiveSelectedObject() const
    {
        GameObjectManager* pManager = findObjectManager();
        for ( const GameObjectHandle handle : _listSelectedObject )
        {
            if ( resolveIn( pManager, handle ) != nullptr )
                return true;
        }
        return false;
    }

    bool EditorSelectionSubsystem::AnswerKey::matchOrStore( uint64 revision, GameObjectManager* pManager )
    {
        const uint64 structureGeneration = pManager != nullptr ? pManager->getStructureGeneration() : 0;
        const bool   bSameAsLast         = structureGeneration == _structureGeneration && revision == _revision;
        if ( structureGeneration != 0 && bSameAsLast )
            return true;
        _revision            = revision;
        _structureGeneration = structureGeneration;
        return false;
    }

    bool EditorSelectionSubsystem::hasParentedSelectedObject() const
    {
        GameObjectManager* pManager = findObjectManager();
        if ( _parentedKey.matchOrStore( _revision, pManager ) )
            return _bHasParented == SW_TRUE;
        _bHasParented = SW_FALSE;
        for ( const GameObjectHandle handle : _listSelectedObject )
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
        Candidates&        candidates = _listCandidates[slot];
        GameObjectManager* pManager   = findObjectManager();
        if ( candidates._key.matchOrStore( _revision, pManager ) )
            return candidates._listHandle;
        candidates._listHandle.clear();
        for ( const GameObjectHandle handle : _listSelectedObject )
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
        outListID.reserve( _listSelectedObject.size() );
        GameObjectManager* pManager = findObjectManager();
        for ( const GameObjectHandle handle : _listSelectedObject )
        {
            const GameObject* pObject = resolveIn( pManager, handle );
            if ( pObject != nullptr )
                outListID.push_back( pObject->getObjectID() );
        }
    }

    void EditorSelectionSubsystem::getTopLevelObjects( vector<GameObject*>& outListObject ) const
    {
        GameObjectManager* pManager = findObjectManager();
        if ( _topLevelKey.matchOrStore( _revision, pManager ) )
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
        outListObject = filterTopLevel( listSelected );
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
        const bool bOnlySelected = _listSelectedAsset.size() == 1 && _listSelectedAsset.front() == assetPath;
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
        applySelectionMode( _listSelectedAsset, listPath, mode );
        notifyChanged();
    }

    void EditorSelectionSubsystem::remapAssets( const unordered_map<string, string>& mapOldToNew )
    {
        if ( mapOldToNew.empty() || _listSelectedAsset.empty() )
            return;

        // 모두 새 id 로 바꾼 뒤에 겹침을 본다. 칸마다 보면 A→B · B→C 처럼 이어 옮길 때 아직 안 바꾼 옛 B 와 겹쳐 보인다.
        bool bChanged = false;
        for ( string& selectedAsset : _listSelectedAsset )
        {
            const auto it = mapOldToNew.find( selectedAsset );
            if ( it != mapOldToNew.end() )
            {
                selectedAsset = it->second;
                bChanged      = true;
            }
        }
        if ( bChanged == false )
            return;
        (void)VectorUtil::removeRepeated<unordered_set<string>>( _listSelectedAsset ); // 두 id 가 한 새 id 로 모이면 앞 칸 하나만 남는다
        notifyChanged();
    }

    string_view EditorSelectionSubsystem::getPrimaryAsset() const
    {
        if ( _listSelectedAsset.empty() )
            return {};
        return _listSelectedAsset.front();
    }

    void EditorSelectionSubsystem::clearObjectSelection()
    {
        clearSelectedComponent();
        if ( _listSelectedObject.empty() == false )
        {
            _listSelectedObject.clear();
            notifyChanged();
        }
    }

    void EditorSelectionSubsystem::clearAll()
    {
        const bool bHadObjects = _listSelectedObject.empty() == false;
        const bool bHadAssets  = _listSelectedAsset.empty() == false;

        _listSelectedObject.clear();
        _listSelectedAsset.clear();
        clearSelectedComponent();

        if ( bHadObjects || bHadAssets )
            notifyChanged();
    }

    void EditorSelectionSubsystem::pruneInvalid()
    {
        const GameObjectHandle previousPrimary = getPrimaryHandle();
        GameObjectManager*     pManager        = findObjectManager();
        const size_t           removeCount     = VectorUtil::removeIf( _listSelectedObject, [pManager]( GameObjectHandle handle )
        { return resolveIn( pManager, handle ) == nullptr; } );
        if ( getPrimaryHandle() != previousPrimary )
            clearSelectedComponent();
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
        _listSelectedObject.clear();
        clearSelectedComponent();
        ++_revision; // 알리지는 않지만 지난 답(`hasObject` 의 정렬 사본 · 최상위 집합)은 버린다
        _pPreviewScene       = &scene;
        _pPreviewStack       = &stack;
        _previewRegistration = editor::EditorFocusUtil::registerPreviewSelection( *this );
    }

    void EditorSelectionSubsystem::unlinkPreviewScope()
    {
        _previewRegistration.reset(); // 목록에서 빠지고, 대상 선택이었으면 메인으로 돌아온다(구독의 해제)
        _listSelectedObject.clear();
        clearSelectedComponent();
        ++_revision; // `linkPreviewScope` 와 같다
        _pPreviewScene = nullptr;
        _pPreviewStack = nullptr;
    }

    Scene* EditorSelectionSubsystem::getScene() const
    {
        return _pPreviewScene != nullptr ? _pPreviewScene : editor::EditorSceneUtil::getActiveScene();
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
        return Hasher{}.add( _revision ).add( pManager->getStructureGeneration() ).add( getEditTransformGeneration() ).finish();
    }

    uint64 EditorSelectionSubsystem::getEditTransformGeneration() const
    {
        const GameObjectManager* pManager = Scene::findObjectManager( getScene() );
        // 뺄셈은 부호 없는 수라 씬이 바뀌어 세대가 작아져도 값이 하나로 정해진다 — 견주기만 하는 열쇠다.
        return pManager != nullptr ? pManager->getTransformHierarchy().getGeneration() - _excludedTransformWrites : 0;
    }

    void EditorSelectionSubsystem::notifyChanged()
    {
        ++_revision;
        // 바뀐 선택이 겨누는 선택이 된다 — 미리보기 창에서 고르면 그 창의 것, 메인에서 고르면 메인으로 돌아온다.
        editor::EditorFocusUtil::setFocusedSelection( isPreviewScope() ? this : nullptr );
        // 동기화 채널에 자기 문맥으로 알린다 — 선택은 옮기지 않고, 받는 쪽이 따를 문맥을 고른다(`EditorSelectionSyncSubsystem`).
        EditorSelectionSyncSubsystem* pSync = editor::EditorSubsystem::findSubsystem<EditorSelectionSyncSubsystem>();
        if ( pSync != nullptr )
            pSync->onSelectionChanged( *this );
        if ( _onSelectionChanged.isBound() )
            _onSelectionChanged();
    }

    SW_EDITOR_SUBSYSTEM( EditorSelectionSubsystem );
} // namespace sw::editor
