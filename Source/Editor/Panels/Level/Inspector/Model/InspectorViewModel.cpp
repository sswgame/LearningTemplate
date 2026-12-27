#include "pch.h"

#include "Editor/Panels/Level/Inspector/Model/InspectorViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/Diagnostics/EditorGlobalVariableCommands.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Commands/Scene/EditorGameObjectCommands.h"
#include "Editor/Common/Commands/Scene/EditorInspectorCommands.h"
#include "Editor/Common/Commands/Scene/EditorMultiEditGroup.h"
#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/Commands/Scene/EditorSceneFileCommands.h"
#include "Editor/Common/Commands/Scene/EditorTransformCommands.h"
#include "Editor/Common/ScopedEditorProfile.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridObjectEdit.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"
#include "Editor/Common/Workspace/Undo/EditorUndoHistorySubsystem.h"
#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"
#include "Editor/Panels/Level/Inspector/Model/InspectorComponentEditModel.h"
#include "Editor/Panels/Level/Inspector/Model/InspectorMultiSelection.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    /** @brief 다중 선택의 공통 컴포넌트입니다. 명령 헤더의 형식이라 ViewModel 헤더에 두지 않는다. */
    struct InspectorViewModel::MultiSelectionComponents
    {
        vector<unordered_map<const PropertyInfo*, InspectorMixedScan>> _listMixedScan; ///< 공통 컴포넌트마다(`_listCommon` 과 같은 차례) 프로퍼티의 혼합 판정

        vector<GameObject*>                  _listObject;          ///< 살아 있는 선택(주 선택이 앞)
        vector<EditorMultiEditGroup>         _listCommon;          ///< 공통 컴포넌트
        optional<uint64>                     _selectionRevision;   ///< 마지막으로 모은 선택의 차례(`EditorSelectionSubsystem::getRevision`). 없으면 아직 모으지 않았다
        uint64                               _structureGeneration; ///< 마지막으로 모은 오브젝트 구조 세대(`GameObjectManager::getStructureGeneration`)
        uint64                               _historyGeneration;   ///< 마지막으로 본 되돌리기 내역 세대 — 되돌리기 · 다시 하기가 바꾼 값을 바로 다시 견준다
        InspectorMixedScan                   _activeScan;          ///< 활성 칸의 혼합 판정
        InspectorMultiSelection::ActiveState _activeState;         ///< 활성 칸
        uint32                               _mixedCallCount;      ///< 이번 gather 뒤 `updateMixed` 를 부른 수
        uint32                               _mixedValuesPerStep;  ///< 이번 프레임의 `updateMixed` 하나가 견줄 값 수
        uint8                                _bShown : 1;          ///< 이번 gather 가 여럿을 보인다 — 아니면 명령은 하나의 대상에 간다

        MultiSelectionComponents()
            : _listMixedScan{}
            , _listObject{}
            , _listCommon{}
            , _selectionRevision{}
            , _structureGeneration{ 0 }
            , _historyGeneration{ 0 }
            , _activeScan{}
            , _activeState{}
            , _mixedCallCount{ 0 }
            , _mixedValuesPerStep{ 0 }
            , _bShown{ SW_FALSE }
        {
        }

        /**
         * @brief 선택 · 씬 구조가 바뀌었을 때만 다시 모읍니다 — 선택 수 × 컴포넌트 수라 매 프레임 모으면 큰 선택(Ctrl+A)에서 프레임마다 든다
         *        (언리얼 디테일 패널은 `SetObjects` 때, 유니티 인스펙터는 선택이 바뀔 때 한 번 모은다). 컴포넌트 붙이기 · 떼기 · 파괴는 구조 세대가 올린다.
         *        값의 혼합 판정은 프레임당 비교 수를 선택 수 · 프로퍼티 수와 무관하게 묶는다(`InspectorMixedScan`).
         */
        void refresh( const EditorSelectionSubsystem& selection )
        {
            const GameObjectManager*                pManager            = Scene::findObjectManager( selection.getScene() );
            const uint64                            structureGeneration = pManager != nullptr ? pManager->getStructureGeneration() : 0;
            const EditorUndoHistorySubsystem* const pHistory            = editor::findSubsystem<EditorUndoHistorySubsystem>();
            const uint64                            historyGeneration   = pHistory != nullptr ? pHistory->getSnapshot()._generation : 0;
            const bool                              bChanged            = _selectionRevision != selection.getRevision() || _structureGeneration != structureGeneration;
            if ( bChanged )
            {
                _selectionRevision   = selection.getRevision();
                _structureGeneration = structureGeneration;
                selection.getSelectedObjects( _listObject );
                _listCommon.clear();
                if ( _listObject.size() > 1 )
                    EditorMultiEditGroup::collectCommonComponents( _listObject, _listCommon );
            }
            if ( bChanged || _historyGeneration != historyGeneration )
            {
                _historyGeneration = historyGeneration;
                _listMixedScan.clear();
                _listMixedScan.resize( _listCommon.size() );
                _activeScan.reset();
            }
            _activeState        = _activeScan.updateActiveState( _listObject );
            _mixedValuesPerStep = InspectorMixedScan::computeValuesPerStep( _mixedCallCount ); // 지난 프레임에 부른 수로 나눈다
            _mixedCallCount     = 0;
        }

        /** @brief 공통 컴포넌트 @p index 의 @p prop 이 혼합이면 true 입니다. */
        bool updateMixed( size_t index, const PropertyInfo& prop )
        {
            SW_EDITOR_PROFILE_SCOPE( "GT.Editor.inspector.mixed" );
            ++_mixedCallCount;
            return _listMixedScan[index][&prop].updateMixedValues( prop, _listCommon[index]._listComponent, _mixedValuesPerStep );
        }
    };

    namespace
    {
        struct InspectorViewModelInternal
        {
            static Component* findTargetComponent( const EditorCommandTarget& target )
            {
                GameObject* pOwner = nullptr;
                return EditorGameObjectCommands::findTargetComponent( target, pOwner );
            }

            static GameObject* findMainObject( uint64 objectID )
            {
                return objectID != 0 ? PropertyGridViewModel::findGameObject( EditorPropertyGridScope::MainScene, objectID ) : nullptr;
            }

            /** @brief 본 씬의 오브젝트 @p objectID 를 게임 단계에서 다시 찾아 @p edit 를 부릅니다. 그 사이 사라졌으면 아무것도 하지 않습니다. */
            template <typename TEdit>
            static void requestObjectEdit( uint64 objectID, const TEdit& edit )
            {
                getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [objectID, edit]( EditorTransaction& transaction )
                {
                    GameObject* pObject = findMainObject( objectID );
                    if ( pObject != nullptr )
                        edit( transaction, *pObject );
                } );
            }

            /** @brief 컴포넌트 @p component 의 카드입니다. 단일 · 미리보기 · 다중 선택(주 선택의 것)이 같은 카드를 쓴다. */
            static InspectorComponentCard makeComponentCard( const Component& component, uint64 scrollToComponentID )
            {
                InspectorComponentCard card;
                card._componentID     = component.getComponentID();
                card._title           = component.getComponentName().empty() == false ? component.getComponentName().c_str() : "Component";
                const TypeInfo* pType = component.getTypeInfo();
                card._typeName        = pType != nullptr ? pType->_name : hashed_string();
                card._typeDisplayName = pType != nullptr ? pType->getDisplayName() : "";
                card._bSelfActive     = component.isActiveSelf() ? SW_TRUE : SW_FALSE;
                card._bAccent         = isA<SceneComponent>( &component ) ? SW_TRUE : SW_FALSE;
                card._bScrollTo       = scrollToComponentID != 0 && scrollToComponentID == card._componentID ? SW_TRUE : SW_FALSE;
                return card;
            }

            /** @brief 오브젝트의 컴포넌트 카드를 채웁니다. 스크롤 요청은 그 컴포넌트 카드에 표시한다. */
            static void gatherComponentCards( const GameObject& object, uint64 scrollToComponentID, vector<InspectorComponentCard>& outListCard )
            {
                outListCard.clear();
                for ( Component* pComp : object.getComponents() )
                {
                    if ( pComp != nullptr )
                        outListCard.push_back( makeComponentCard( *pComp, scrollToComponentID ) );
                }
            }
        };
    } // namespace

    InspectorComponentCard::InspectorComponentCard()
        : _componentID{ 0 }
        , _title{}
        , _typeName{}
        , _typeDisplayName{}
        , _bSelfActive{ SW_FALSE }
        , _bAccent{ SW_FALSE }
        , _bScrollTo{ SW_FALSE }
    {
    }

    InspectorCardPolicy::InspectorCardPolicy()
        : _scope{ EditorPropertyGridScope::None }
        , _bMultiEdit{ SW_FALSE }
    {
    }

    InspectorCardPolicy InspectorCardPolicy::forContent( InspectorContent content )
    {
        InspectorCardPolicy rules;
        switch ( content )
        {
            case InspectorContent::Single:
            {
                rules._scope = EditorPropertyGridScope::MainScene;
                break;
            }
            case InspectorContent::Multi:
            {
                rules._scope      = EditorPropertyGridScope::MainScene;
                rules._bMultiEdit = SW_TRUE;
                break;
            }
            case InspectorContent::Preview:
            {
                rules._scope = EditorPropertyGridScope::FocusedPreview;
                break;
            }
            case InspectorContent::NothingSelected:
            case InspectorContent::NoActiveScene:
            case InspectorContent::SelectionGone:
            case InspectorContent::PreviewEmpty:
            case InspectorContent::ImportParams:
            {
                break;
            }
        }
        return rules;
    }

    InspectorDataLayerRow::InspectorDataLayerRow()
        : _name{}
        , _bOn{ SW_FALSE }
    {
    }

    InspectorViewState::InspectorViewState()
        : _content{ InspectorContent::NothingSelected }
        , _objectID{ 0 }
        , _lockedObjectID{ 0 }
        , _objectName{}
        , _parentName{}
        , _listTag{}
        , _prefabPath{}
        , _outerName{}
        , _outerPrefabPath{}
        , _instanceLabel{}
        , _listDataLayer{}
        , _listComponent{}
        , _listFavorite{}
        , _previewSceneName{}
        , _selectedCount{ 0 }
        , _unsharedCount{ 0 }
        , _bSceneEditsAllowed{ SW_TRUE }
        , _bActive{ SW_FALSE }
        , _bActiveMixed{ SW_FALSE }
        , _bHasParent{ SW_FALSE }
        , _bHasOuter{ SW_FALSE }
        , _bInstanceRelated{ SW_FALSE }
        , _bHasObjectType{ SW_FALSE }
    {
    }

    InspectorViewModel::InspectorViewModel()
        : _favorites{ PropertyGridFavorites::kPropertyFileName }
        , _actionFavorites{ PropertyGridFavorites::kActionFileName }
        , _importParams{}
        , _pMultiEdit{ make_unique<MultiSelectionComponents>() }
        , _presetFiles{}
        , _lockedObjectID{ 0 }
        , _shownObjectID{ 0 }
        , _currentMultiComponent{ kNoMultiComponent }
        , _shownScope{ EditorPropertyGridScope::None }
        , _bFavoritesLoaded{ SW_FALSE }
    {
    }

    InspectorViewModel::~InspectorViewModel() = default;

    void InspectorViewModel::gather( InspectorViewState& outState )
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.inspector.gather" );
        using Internal = InspectorViewModelInternal;
        // 저장 파일은 처음 그릴 때 읽는다. 패널을 만들 때는 에디터 상태 폴더가 아직 정해지지 않았을 수 있다.
        if ( _bFavoritesLoaded == SW_FALSE )
        {
            (void)_favorites.loadFromFile( _favorites.getFilePath() );             // 없으면 빈 집합이다(처음 실행)
            (void)_actionFavorites.loadFromFile( _actionFavorites.getFilePath() ); // 위와 같다
            _bFavoritesLoaded = SW_TRUE;
        }
        outState._lockedObjectID     = _lockedObjectID;
        outState._bSceneEditsAllowed = EditorPlaySessionSubsystem::getUIState().allowsSceneEdits() ? SW_TRUE : SW_FALSE;
        outState._listComponent.clear();
        outState._listFavorite.clear();
        outState._listDataLayer.clear();
        outState._listTag.clear();
        _pMultiEdit->_bShown = SW_FALSE;
        _shownObjectID       = 0;
        _shownScope          = EditorPropertyGridScope::None;

        // 미리보기 창의 선택을 겨누면 그 창 씬의 오브젝트를 보인다. 잠금은 메인 선택의 오브젝트에만 쓴다.
        const EditorSelectionSubsystem* pFocusedSelection = editor::EditorFocusUtil::getFocusedSelection();
        const bool                      bPreviewFocused   = pFocusedSelection != nullptr && pFocusedSelection->isPreviewScope();
        if ( _lockedObjectID == 0 && bPreviewFocused )
        {
            const Scene* pPreviewScene = pFocusedSelection->getScene();
            outState._previewSceneName = pPreviewScene != nullptr ? pPreviewScene->getName().c_str() : "?";
            GameObject* pObject        = pFocusedSelection->getPrimaryObject();
            if ( pObject == nullptr )
            {
                outState._content = InspectorContent::PreviewEmpty;
                return;
            }
            outState._content    = InspectorContent::Preview;
            outState._objectID   = pObject->getObjectID();
            outState._objectName = pObject->getName().c_str();
            _shownObjectID       = outState._objectID;
            _shownScope          = EditorPropertyGridScope::FocusedPreview;
            Internal::gatherComponentCards( *pObject, 0, outState._listComponent );
            return;
        }

        EditorWorkspaceSubsystem& workspace = editor::getSubsystem<EditorWorkspaceSubsystem>();
        _pMultiEdit->refresh( editor::EditorFocusUtil::getMainSceneSelection() );
        if ( _pMultiEdit->_listObject.size() > 1 && _lockedObjectID == 0 )
        {
            _pMultiEdit->_bShown                  = SW_TRUE;
            const vector<GameObject*>& listObject = _pMultiEdit->_listObject;
            GameObject*                pPrimary   = listObject[0];
            outState._content                     = InspectorContent::Multi;
            outState._selectedCount               = static_cast<uint32>( listObject.size() );
            outState._objectID                    = pPrimary->getObjectID();
            outState._objectName                  = pPrimary->getName().c_str();
            _shownObjectID                        = outState._objectID;
            _shownScope                           = EditorPropertyGridScope::MainScene;
            // 활성은 모든 선택에 적용한다. 값이 섞여 있으면 혼합으로 표시하고, 체크는 주 선택의 값을 따른다.
            outState._bActive      = _pMultiEdit->_activeState._bActive ? SW_TRUE : SW_FALSE;
            outState._bActiveMixed = _pMultiEdit->_activeState._bMixed ? SW_TRUE : SW_FALSE;
            for ( const EditorMultiEditGroup& common : _pMultiEdit->_listCommon )
            {
                outState._listComponent.push_back( Internal::makeComponentCard( *common._listComponent[0], 0 ) );
            }
            outState._unsharedCount = static_cast<uint32>( InspectorMultiSelection::countUnsharedComponents( *pPrimary, _pMultiEdit->_listCommon ) );
            // 다중 선택의 즐겨찾기는 주 선택 오브젝트 기준이다.
        }
        else
        {
            const uint64 shownObjectID = _lockedObjectID != 0 ? _lockedObjectID : workspace.getSelectedObjectID();
            if ( shownObjectID == 0 )
            {
                // 오브젝트가 없고 고른 에셋이 임포트 원본이면 그 임포트 설정을 보인다(유니티 · 언리얼의 에셋 인스펙터 자리).
                const string_view primaryAsset = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryAsset();
                const bool        bImport      = primaryAsset.empty() == false && _importParams.refresh( primaryAsset );
                outState._content              = bImport ? InspectorContent::ImportParams : InspectorContent::NothingSelected;
                return;
            }
            Scene* pScene = editor::EditorSceneUtil::getActiveScene();
            if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            {
                outState._content = InspectorContent::NoActiveScene;
                return;
            }
            GameObject* pObject = pScene->getObjectManager()->findGameObjectByID( shownObjectID );
            if ( pObject == nullptr )
            {
                outState._content = InspectorContent::SelectionGone;
                if ( _lockedObjectID != 0 )
                    _lockedObjectID = 0; // 잠근 오브젝트가 사라졌으므로 선택을 따라가는 상태로 돌아간다
                else
                    workspace.clearSelection();
                return;
            }
            outState._content         = InspectorContent::Single;
            outState._objectID        = shownObjectID;
            outState._objectName      = pObject->getName().c_str();
            outState._bActive         = pObject->isActiveSelf() ? SW_TRUE : SW_FALSE;
            outState._bHasObjectType  = pObject->getTypeInfo() != nullptr ? SW_TRUE : SW_FALSE;
            const GameObject* pParent = pObject->getParent();
            outState._bHasParent      = pParent != nullptr ? SW_TRUE : SW_FALSE;
            outState._parentName      = pParent != nullptr ? pParent->getName().c_str() : "";
            InspectorComponentEditModel::collectTags( pObject->getTags(), outState._listTag );
            _shownObjectID = shownObjectID;
            _shownScope    = EditorPropertyGridScope::MainScene;

            // 프리팹 줄 — 중첩 부품이면 바깥 인스턴스의 프리팹에도 적용할 수 있다.
            outState._prefabPath      = string( workspace.findPrefabPath( pObject ) );
            const GameObject* pOuter  = outState._prefabPath.empty() ? nullptr : EditorInspectorCommands::findOuterInstance( pObject );
            outState._bHasOuter       = pOuter != nullptr ? SW_TRUE : SW_FALSE;
            outState._outerName       = pOuter != nullptr ? pOuter->getName().c_str() : "";
            outState._outerPrefabPath = pOuter != nullptr ? string( workspace.findPrefabPath( pOuter ) ) : string();

            // 씬 인스턴스 · 데이터 레이어 — 멤버의 레이어는 내부 씬의 씬 오브젝트와 앵커가 정하므로 여기서 고치지 않는다.
            const string_view instancePath   = pScene->getSceneInstancePath( shownObjectID );
            const uint64      anchorObjectID = pScene->findInstanceAnchorObjectID( shownObjectID );
            outState._bInstanceRelated       = instancePath.empty() == false || anchorObjectID != 0 ? SW_TRUE : SW_FALSE;
            const GameObject* pAnchor        = anchorObjectID != 0 ? pScene->getObjectManager()->findGameObjectByID( anchorObjectID ) : nullptr;
            outState._instanceLabel          = pAnchor != nullptr ? string( pAnchor->getName().c_str() ) : string( instancePath );
            if ( anchorObjectID == 0 )
            {
                const vector<string>* pGameObjectLayer = pScene->findGameObjectDataLayers( shownObjectID );
                // 레이어마다 오브젝트의 레이어 목록을 훑으면 레이어 수의 제곱이다 — 한 번 집합으로 만든다.
                unordered_set<string_view> uniqueObjectLayer;
                if ( pGameObjectLayer != nullptr )
                {
                    for ( const string& objectLayer : *pGameObjectLayer )
                    {
                        uniqueObjectLayer.insert( string_view{ objectLayer } );
                    }
                }
                for ( const SceneDataLayerDef& layer : pScene->getSceneSettings()._listDataLayer )
                {
                    InspectorDataLayerRow row;
                    row._name = layer._name;
                    row._bOn  = uniqueObjectLayer.find( string_view{ layer._name } ) != uniqueObjectLayer.end() ? SW_TRUE : SW_FALSE;
                    outState._listDataLayer.push_back( std::move( row ) );
                }
            }

            Internal::gatherComponentCards( *pObject, workspace.getScrollToComponentID(), outState._listComponent );
        }

        // 즐겨찾기 구역 — 그릴 것이 있는 대상만 모은다(주 선택 오브젝트 기준).
        GameObject* pShown = Internal::findMainObject( _shownObjectID );
        if ( pShown == nullptr || _favorites.isEmpty() )
            return;
        if ( pShown->getTypeInfo() != nullptr && _favorites.hasAnyForTypeOrBase( *pShown->getTypeInfo() ) )
            outState._listFavorite.push_back( EditorPropertyGridTarget::makeSceneTarget( EditorPropertyGridScope::MainScene, _shownObjectID, 0 ) );
        for ( const Component* pComp : pShown->getComponents() )
        {
            const bool bFavoriteComponent = pComp != nullptr && pComp->getTypeInfo() != nullptr && _favorites.hasAnyForTypeOrBase( *pComp->getTypeInfo() );
            if ( bFavoriteComponent )
                outState._listFavorite.push_back( EditorPropertyGridTarget::makeSceneTarget( EditorPropertyGridScope::MainScene, _shownObjectID, pComp->getComponentID() ) );
        }
    }

    void InspectorViewModel::toggleLock()
    {
        // 보기 상태 — 되돌리기에 남기지 않는다.
        _lockedObjectID = _lockedObjectID != 0 ? 0 : editor::getSubsystem<EditorWorkspaceSubsystem>().getSelectedObjectID();
    }

    void InspectorViewModel::clearScrollTo()
    {
        // 보기 상태 — 되돌리기에 남기지 않는다.
        editor::getSubsystem<EditorWorkspaceSubsystem>().setScrollToComponentID( 0 );
    }

    // 아래 씬 쓰기는 게임 스레드에 넘긴다(`EditorCommandSubsystem::requestSceneEdit`) — 이 UI 프레임 뒤 게임 단계가 거래 하나로 실행한다. 람다는 id · 값 사본만 붙잡는다.
    void InspectorViewModel::renameObject( uint64 objectID, string_view name )
    {
        if ( name.empty() )
            return;
        const hashed_string newName{ name };
        InspectorViewModelInternal::requestObjectEdit( objectID, [newName]( EditorTransaction& transaction, GameObject& object )
        {
            if ( object.getName().isEqual( newName, TextCase::Exact ) )
                return;
            PropertyGridObjectEdit::applyObjectEdit( transaction, &object, "Rename GameObject", [&object, newName]
            { object.setName( newName ); } );
        } );
    }

    void InspectorViewModel::setObjectActive( uint64 objectID, bool bActive )
    {
        InspectorViewModelInternal::requestObjectEdit( objectID, [bActive]( EditorTransaction& transaction, GameObject& object )
        {
            EditorSceneCommands::setActive( transaction, &object, bActive );
        } );
    }

    void InspectorViewModel::detachObjectFromParent( uint64 objectID )
    {
        InspectorViewModelInternal::requestObjectEdit( objectID, []( EditorTransaction& transaction, GameObject& object )
        {
            PropertyGridObjectEdit::applyObjectEdit( transaction, &object, "Unparent GameObject", [&object]
            { object.detachFromParent(); } );
        } );
    }

    void InspectorViewModel::setComponentActive( uint64 objectID, uint64 componentID, bool bActive )
    {
        const EditorPropertyGridScope scope = _shownScope;
        getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [scope, objectID, componentID, bActive]( EditorTransaction& transaction )
        {
            GameObject* pObject = PropertyGridViewModel::findGameObject( scope, objectID );
            Component*  pComp   = pObject != nullptr ? pObject->findComponentByID( componentID ) : nullptr;
            if ( pComp != nullptr )
            {
                PropertyGridObjectEdit::applyObjectEdit( transaction, pObject, "Toggle Component Active", [pComp, bActive]
                { pComp->setActive( bActive ); } );
            }
        } );
    }

    void InspectorViewModel::removeComponent( uint64 objectID, uint64 componentID )
    {
        const EditorPropertyGridScope scope = _shownScope;
        getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [scope, objectID, componentID]( EditorTransaction& /*transaction*/ )
        {
            GameObject* pObject = PropertyGridViewModel::findGameObject( scope, objectID );
            Component*  pComp   = pObject != nullptr ? pObject->findComponentByID( componentID ) : nullptr;
            if ( pComp != nullptr )
                EditorGameObjectCommands::removeComponent( pObject, pComp ); // 메뉴의 Remove Component 와 같은 한 곳
        } );
    }

    void InspectorViewModel::setMultiActive( bool bActive )
    {
        if ( _pMultiEdit->_bShown == SW_FALSE )
            return;
        vector<uint64> listObjectID;
        for ( const GameObject* pObject : _pMultiEdit->_listObject )
        {
            listObjectID.push_back( pObject->getObjectID() );
        }
        getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [listObjectID, bActive]( EditorTransaction& /*transaction*/ )
        {
            vector<GameObject*> listObject;
            for ( const uint64 objectID : listObjectID )
            {
                GameObject* pObject = InspectorViewModelInternal::findMainObject( objectID );
                if ( pObject != nullptr )
                    listObject.push_back( pObject );
            }
            InspectorMultiSelection::applyActive( listObject, bActive ); // 안쪽 거래는 바깥 거래에 합쳐지고 이름을 단다
        } );
    }

    void InspectorViewModel::applyToPrefab( uint64 objectID )
    {
        InspectorViewModelInternal::requestObjectEdit( objectID, []( EditorTransaction& /*transaction*/, GameObject& object )
        {
            (void)EditorInspectorCommands::applyToPrefab( &object, AssetID{ editor::getSubsystem<EditorWorkspaceSubsystem>().findPrefabPath( &object ) } ); // 실패는 프리팹 저장이 알린다
        } );
    }

    void InspectorViewModel::revertToPrefab( uint64 objectID )
    {
        InspectorViewModelInternal::requestObjectEdit( objectID, []( EditorTransaction& /*transaction*/, GameObject& object )
        {
            const string_view prefabPath = editor::getSubsystem<EditorWorkspaceSubsystem>().findPrefabPath( &object );
            if ( EditorInspectorCommands::revertToPrefab( &object, prefabPath ) == false )
                SW_LOG_WARNING_ID( "InspectorPanel.RevertPrefabFailed", "Revert to Prefab failed for '%#' (%#)", object.getName().c_str(), prefabPath );
        } );
    }

    void InspectorViewModel::unlinkPrefab( uint64 objectID )
    {
        InspectorViewModelInternal::requestObjectEdit( objectID, []( EditorTransaction& /*transaction*/, GameObject& object )
        {
            (void)EditorInspectorCommands::unlinkPrefab( &object ); // 거절 이유는 명령이 경고 로그로 남긴다. 부품이면 맨 바깥 인스턴스를 한 겹 푼다
        } );
    }

    void InspectorViewModel::applyToOuterPrefab( uint64 objectID )
    {
        InspectorViewModelInternal::requestObjectEdit( objectID, []( EditorTransaction& /*transaction*/, GameObject& object )
        {
            (void)EditorInspectorCommands::applyToOuterPrefab( &object ); // 실패는 프리팹 저장이 알린다
        } );
    }

    const utf8* InspectorViewModel::getPrefabActionTooltipKey( InspectorPrefabAction action )
    {
        switch ( action )
        {
            case InspectorPrefabAction::Apply:
                return SW_LOCKEYREF( "EditorInspector", "ApplyToPrefab" );
            case InspectorPrefabAction::Revert:
                return SW_LOCKEYREF( "EditorInspector", "RevertToPrefab" );
            case InspectorPrefabAction::Unlink:
                return SW_LOCKEYREF( "EditorInspector", "UnlinkPrefab" );
            case InspectorPrefabAction::ApplyToOuter:
                return SW_LOCKEYREF( "EditorInspector", "ApplyToOuterPrefab" );
            case InspectorPrefabAction::Count:
                break;
        }
        SW_ASSERT( false && "InspectorPrefabAction out of range" );
        return "";
    }

    void InspectorViewModel::applyInstanceOverrides()
    {
        // 인스턴스의 차이는 앵커의 `<Part>` 로 저장된다 — 내부 씬 파일은 그대로다.
        (void)EditorSceneFileCommands::saveActiveScene(); // 실패는 저장이 알린다
    }

    void InspectorViewModel::setDataLayer( uint64 objectID, string_view layerName, bool bOn )
    {
        const string name{ layerName };
        getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [objectID, name, bOn]( EditorTransaction& /*transaction*/ )
        {
            Scene* pScene = editor::EditorSceneUtil::getActiveScene();
            if ( pScene == nullptr )
                return;
            vector<string>        listLayer;
            const vector<string>* pGameObjectLayer = pScene->findGameObjectDataLayers( objectID );
            if ( pGameObjectLayer != nullptr )
            {
                for ( const string& gameObjectLayer : *pGameObjectLayer )
                {
                    if ( gameObjectLayer != name )
                        listLayer.push_back( gameObjectLayer );
                }
            }
            if ( bOn )
                listLayer.push_back( name );
            (void)pScene->setGameObjectDataLayers( objectID, listLayer ); // 앵커 멤버는 gather 가 줄을 비워 여기 오지 않는다
        } );
    }

    void InspectorViewModel::collectMultiEditTargets( vector<Component*>& outListComponent )
    {
        if ( _pMultiEdit->_bShown == SW_TRUE && _currentMultiComponent < _pMultiEdit->_listCommon.size() )
        {
            const vector<Component*>& listComponent = _pMultiEdit->_listCommon[_currentMultiComponent]._listComponent;
            outListComponent.insert( outListComponent.end(), listComponent.begin(), listComponent.end() );
            _pMultiEdit->_listMixedScan[_currentMultiComponent].clear(); // 편집이 닿는 때만 불린다 — 다음 판정은 전부 다시 견준다
        }
    }

    bool InspectorViewModel::isMultiEditMixed( const PropertyInfo& prop )
    {
        return _pMultiEdit->_bShown == SW_TRUE && _currentMultiComponent < _pMultiEdit->_listCommon.size() && _pMultiEdit->updateMixed( _currentMultiComponent, prop );
    }

    void InspectorViewModel::gatherPresets( const EditorCommandTarget& target, vector<InspectorPresetRow>& outListPreset )
    {
        outListPreset.clear();
        (void)_presetFiles.poll( []                                                                                                                                                               // 훑는 동안은 지난 목록을 보인다
        { return EditorFileCollectInput{ EditorGlobalVariableCommands::collectComponentPresetFolderPaths(), string{ EditorTransformCommands::kComponentPresetSuffix }, ScanDepth::TopOnly }; } ); // 게임이 싣는 팩마다의 프리셋
        Component* pComp = InspectorViewModelInternal::findTargetComponent( target );
        if ( pComp == nullptr )
            return;
        for ( const DiskPath& presetFile : _presetFiles.getFiles() )
        {
            string displayName = EditorTransformCommands::getComponentPresetName( pComp, presetFile.str() );
            if ( displayName.empty() == false )
                outListPreset.push_back( InspectorPresetRow{ presetFile, std::move( displayName ) } );
        }
    }

    bool InspectorViewModel::saveComponentPreset( const EditorCommandTarget& target, string_view presetName )
    {
        Component*             pComp = InspectorViewModelInternal::findTargetComponent( target );
        const AssetWriteResult saved = pComp != nullptr ? EditorTransformCommands::saveComponentPreset( pComp, string( presetName ).c_str() ) : AssetWriteResult::Failed;
        if ( saved == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( saved == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "InspectorPanel.CouldNotSaveComponent", "Could not save component preset '%#'", presetName );
            return false;
        }
        _presetFiles.markStale();
        return true;
    }

    void InspectorViewModel::loadComponentPreset( const EditorCommandTarget& target, const DiskPath& presetFile )
    {
        // 하위 메뉴(`inspector.component.presets`)가 고른 끝
        getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [target, presetFile]( EditorTransaction& transaction )
        {
            Component* pComp = InspectorViewModelInternal::findTargetComponent( target );
            if ( pComp == nullptr || EditorTransformCommands::loadComponentPreset( transaction, pComp, presetFile ) == false )
                SW_LOG_ERROR_ID( "InspectorPanel.CouldNotApplyComponent", "Could not apply component preset '%#'", presetFile.str() );
        } );
    }

    bool InspectorViewModel::hasTargetComponent( const EditorCommandTarget& target )
    {
        return InspectorViewModelInternal::findTargetComponent( target ) != nullptr;
    }

    const ComponentInspectorSet& InspectorViewModel::getInspectorsForType( const hashed_string& typeName )
    {
        static const ComponentInspectorSet kEmpty{};
        const TypeInfo*                    pType = editor::getSubsystem<TypeRegistry>().findType( typeName );
        if ( pType == nullptr )
            return kEmpty;
        return editor::getSubsystem<ComponentInspectorSubsystem>().getInspectorsForType( *pType );
    }

    bool InspectorViewModel::addComponent( const hashed_string& typeName )
    {
        if ( PropertyGridViewModel::findGameObject( _shownScope, _shownObjectID ) == nullptr )
            return false;
        // 더하기는 게임 스레드가 한다 — 여기서는 요청만 남긴다. 더하지 못한 이유는 그때 명령이 알린다.
        const EditorPropertyGridScope scope    = _shownScope;
        const uint64                  objectID = _shownObjectID;
        getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [scope, objectID, typeName]( EditorTransaction& transaction )
        {
            GameObject* pObject = PropertyGridViewModel::findGameObject( scope, objectID );
            if ( pObject != nullptr )
                (void)EditorSceneCommands::addComponent( transaction, pObject, typeName );
        } );
        return true;
    }
} // namespace sw::editor
