/**
 * @file MeshModifierEditorSubsystem.cpp
 * @brief 메시 모디파이어 편집 세션을 구현합니다 — 대상 읽기, 되돌리기, CPU 미리보기, 사이드카 저장, 베이크, 씬 입력.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/MeshModifierEditorSubsystem.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Scene/DevSceneIterationAccess.h"

#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Common/Workspace/Undo/EditorDocument.h"
#include "Editor/Common/Workspace/Undo/EditorUndoHistorySubsystem.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshCache.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/MeshModifierHandle.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/DeformableModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierGPUProgram.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierParamEdit.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"
#include "Game/Framework/Runtime/World/Spline/SplinePath.h"

namespace sw::editor
{
    namespace
    {
        struct MeshModifierEditorSubsystemInternal
        {
            static GameObject* findObjectByName( string_view name )
            {
                GameObjectManager* pManager = getActiveObjectManager();
                if ( pManager == nullptr || name.empty() )
                    return nullptr;
                return pManager->findGameObjectByName( hashed_string( name ) );
            }

            static float4x4 getWorldMatrix( const GameObject& object )
            {
                const SceneComponent* pScene = object.getComponent<SceneComponent>();
                return pScene != nullptr ? pScene->getWorldMatrix() : float4x4{};
            }

            /**
             * @brief 읽은 메시를 삼각형 목록(모서리마다 정점 · 스킨, 인덱스 0..n-1)으로 풉니다. 모디파이어 스택은 삼각형 목록을 받는다(`MeshModifierMesh` — 면 노멀이 삼각형마다다).
             * @details 모프 타깃은 베이크가 버리고(경고) 구간은 싣지 않으므로 풀지 않는다. 읽기가 번호 범위를 봤다.
             */
            static void expandToTriangleList( MeshAssetData& inoutData )
            {
                vector<MeshVertex>     listVertex;
                vector<MeshSkinVertex> listSkin;
                listVertex.reserve( inoutData._listIndex.size() );
                for ( const uint32 index : inoutData._listIndex )
                {
                    listVertex.push_back( inoutData._listVertex[index] );
                    if ( inoutData._listSkinVertex.empty() == false )
                        listSkin.push_back( inoutData._listSkinVertex[index] );
                }
                inoutData._listIndex      = Mesh::makeTriangleListIndices( static_cast<uint32>( listVertex.size() ) );
                inoutData._listVertex     = std::move( listVertex );
                inoutData._listSkinVertex = std::move( listSkin );
            }

            /** @brief 원본 정점 @p listSource 에 스택 결과 @p mesh 의 위치 · 법선 · UV · 색을 덮은 정점을 만듭니다(베이크와 CPU 미리보기가 같이 쓴다). */
            static vector<MeshVertex> makeVertices( const vector<MeshVertex>& listSource, const MeshModifierMesh& mesh )
            {
                vector<MeshVertex> listVertex = listSource;
                for ( size_t index = 0; index < listVertex.size(); ++index )
                {
                    MeshVertex& vertex = listVertex[index];
                    vertex.setPosition( mesh._listPosition[index] );
                    vertex.setNormal( mesh._listNormal[index] );
                    vertex.setUV( mesh._listUV[index] );
                    vertex.setColor( mesh._listColor[index] );
                }
                return listVertex;
            }
        };

        /** @brief 켜진 모디파이어(묶음 안 포함) 중 정점 색을 칠하는 것이 있으면 true 입니다. */
        bool hasColorPainter( const MeshModifierStack& stack )
        {
            for ( int32 index = 0; index < stack.getModifierCount(); ++index )
            {
                const MeshModifier* pModifier = stack.findModifier( index );
                if ( pModifier == nullptr || pModifier->isEnabled() == false )
                    continue;
                const MeshModifierStack* pChild = pModifier->getGPUChildStack();
                if ( pModifier->isVertexColorModifier() )
                    return true;
                if ( pChild != nullptr && hasColorPainter( *pChild ) )
                    return true;
            }
            return false;
        }

        /** @brief 원본 정점에 스택 결과의 색만 덮은 정점입니다(GPU 가 위치 · 법선을 바꾸므로 나머지는 원본 그대로). */
        vector<MeshVertex> makeColoredVertices( const vector<MeshVertex>& listSource, const MeshModifierMesh& mesh )
        {
            vector<MeshVertex> listVertex = listSource;
            for ( size_t index = 0; index < listVertex.size() && index < mesh._listColor.size(); ++index )
            {
                listVertex[index].setColor( mesh._listColor[index] );
            }
            return listVertex;
        }

        /** @brief 시나리오(`meshmodifiers.scenario.xml`)가 읽는 감시 값입니다. 세션이 없거나 대상이 없으면 값을 내지 않습니다. */
        struct MeshModifierEditorSubsystemWatches
        {
            static editor::MeshModifierEditorSubsystem* findSession()
            {
                editor::MeshModifierEditorSubsystem* pSession = editor::findSubsystem<editor::MeshModifierEditorSubsystem>();
                return pSession != nullptr && pSession->hasTarget() ? pSession : nullptr;
            }

            static editor::MeshModifier* findSelected()
            {
                editor::MeshModifierEditorSubsystem* pSession = findSession();
                return pSession != nullptr ? pSession->getStack().findModifier( pSession->getSelectedIndex() ) : nullptr;
            }

            /** @brief 고른 모디파이어의 첫 @p kind 매개변수 값입니다. 없으면 nullptr 입니다. */
            static const editor::MeshModifierParamValue* findSelectedParam( editor::MeshModifierParamKind kind )
            {
                const editor::MeshModifier* pModifier = findSelected();
                if ( pModifier == nullptr )
                    return nullptr;
                for ( uint32 index = 0; index < pModifier->getParamCount(); ++index )
                {
                    if ( pModifier->getParamDefs()[index]._kind == kind )
                        return &pModifier->getParamValue( index );
                }
                return nullptr;
            }

            [[nodiscard]] static bool readModifierCount( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierEditorSubsystem* pSession = findSession();
                outValue                                            = pSession != nullptr ? static_cast<float64>( pSession->getStack().getModifierCount() ) : 0.0;
                return true;
            }

            [[nodiscard]] static bool readGPUPreviewActive( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierEditorSubsystem* pSession = findSession();
                outValue                                            = pSession != nullptr && pSession->isGPUPreviewActive() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 고른 모디파이어의 기즈모 중심이 원본 상자 가운데(맞추기 직후 자리)에서 떨어진 거리입니다 — 손잡이를 끈 뒤 0 보다 커야 한다. */
            [[nodiscard]] static bool readSelectedCenterOffset( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierEditorSubsystem* pSession  = findSession();
                const editor::MeshModifier*                pModifier = findSelected();
                if ( pModifier == nullptr )
                    return false;
                outValue = static_cast<float64>( ( pModifier->getGizmo()._center - pSession->getSourceBounds().getCenter() ).getLength() );
                return true;
            }

            /** @brief 고른 모디파이어의 첫 매개변수 값(스칼라)입니다. 패널 입력이 값에 닿았는지 본다. */
            [[nodiscard]] static bool readSelectedFirstParam( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifier* pModifier = findSelected();
                if ( pModifier == nullptr || pModifier->getParamCount() == 0 )
                    return false;
                outValue = static_cast<float64>( pModifier->getFloat( 0 ) );
                return true;
            }

            [[nodiscard]] static bool readNestedCount( const GameObjectManager*, float64& outValue )
            {
                editor::MeshModifier*             pModifier   = findSelected();
                const editor::DeformableModifier* pDeformable = pModifier != nullptr ? pModifier->asDeformable() : nullptr;
                if ( pDeformable == nullptr )
                    return false;
                outValue = static_cast<float64>( pDeformable->getStack().getModifierCount() );
                return true;
            }

            [[nodiscard]] static bool readCurveListKeyCount( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierParamValue* pValue = findSelectedParam( editor::MeshModifierParamKind::CurveList );
                if ( pValue == nullptr )
                    return false;
                size_t keyCount = 0;
                for ( const FloatCurve& curve : pValue->_listCurve )
                {
                    keyCount += curve._listKey.size();
                }
                outValue = static_cast<float64>( keyCount );
                return true;
            }

            [[nodiscard]] static bool readCurveListItemCount( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierParamValue* pValue = findSelectedParam( editor::MeshModifierParamKind::CurveList );
                if ( pValue == nullptr )
                    return false;
                outValue = static_cast<float64>( pValue->_listCurve.size() );
                return true;
            }

            /** @brief 이름이 들어간(비지 않은) 참조 목록 항목 수입니다. */
            [[nodiscard]] static bool readReferenceListCount( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierParamValue* pValue = findSelectedParam( editor::MeshModifierParamKind::ReferenceList );
                if ( pValue == nullptr )
                    return false;
                size_t count = 0;
                for ( const string& text : pValue->_listText )
                {
                    count += text.empty() ? 0u : 1u;
                }
                outValue = static_cast<float64>( count );
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    MeshModifierEditorSubsystem* MeshModifierEditorSubsystem::find()
    {
        return findSubsystem<MeshModifierEditorSubsystem>();
    }

    expected<void> MeshModifierEditorSubsystem::setTargetFromSelection()
    {
        return setTarget( editor::getMainSceneSelection().getPrimaryObject() );
    }

    void MeshModifierEditorSubsystem::collectReferenceCandidates( const utf8* pRequiredComponentHint, vector<string>& outListName, bool& outAnyMatch ) const
    {
        outListName.clear();
        outAnyMatch                  = false;
        GameObjectManager*  pManager = getActiveObjectManager();
        vector<GameObject*> listObject;
        if ( pManager != nullptr )
            pManager->getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );
        for ( const GameObject* pObject : listObject )
        {
            if ( pObject != nullptr && MeshModifierParamEdit::matchesComponentHint( *pObject, pRequiredComponentHint ) )
            {
                outAnyMatch = true;
                break;
            }
        }
        for ( const GameObject* pObject : listObject )
        {
            if ( pObject == nullptr )
                continue;
            if ( outAnyMatch && MeshModifierParamEdit::matchesComponentHint( *pObject, pRequiredComponentHint ) == false )
                continue;
            const utf8* pName = pObject->getName().c_str();
            if ( pName == nullptr || pName[0] == '\0' )
                continue; // 참조는 이름으로 찾으므로 이름 없는 오브젝트는 고를 수 없다
            outListName.emplace_back( pName );
        }
    }

    bool MeshModifierEditorSubsystem::tryPickSelectedReference( const utf8* pRequiredComponentHint, string& outName ) const
    {
        const GameObject* pObject = editor::getMainSceneSelection().getPrimaryObject();
        if ( pObject == nullptr )
        {
            SW_LOG_WARNING_ID( "MeshModifiersPanel.SelectObjectSceneFirst", "Select an object in the scene first" );
            return false;
        }
        if ( MeshModifierParamEdit::matchesComponentHint( *pObject, pRequiredComponentHint ) == false )
        {
            SW_LOG_WARNING_ID( "MeshModifiersPanel.ObjectNoComponent", "Object %# has no %# component", pObject->getName().c_str(), pRequiredComponentHint );
            return false;
        }
        outName = pObject->getName().c_str();
        return true;
    }

    MeshModifierEditorSubsystem::MeshModifierEditorSubsystem()
        : _stack{}
        , _gpuPreviewMesh{}
        , _bGPUPreviewColored{ SW_FALSE }
        , _bShadedPreview{ SW_TRUE }
        , _bPreviewDirty{ SW_TRUE }
        , _bStagePreviewDirty{ SW_TRUE }
        , _bInputBoundsDirty{ SW_TRUE }
        , _bPreviewSegmentDirty{ SW_TRUE }
        , _bStageSegmentDirty{ SW_TRUE }
        , _bMirrorEditing{ SW_FALSE }
        , _bPreviewPlaying{ SW_FALSE }
        , _cpuPreviewMesh{}
        , _originalMesh{}
        , _listGPUProgram{}
        , _gpuBlockingIndex{ constant::invalid_index::kInt32 }
        , _previewMesh{}
        , _stagePreviewMesh{}
        , _prefixMesh{}
        , _listPrefixInputBounds{}
        , _listPrefixInputWeight{}
        , _listPreviewSegment{}
        , _previewSegmentMeshToWorld{}
        , _listStageSegment{}
        , _stageSegmentMeshToWorld{}
        , _listPreviewInputBounds{}
        , _listPreviewInputWeight{}
        , _prefixKey{}
        , _prefixMeshToWorld{}
        , _prefixTime{ 0.0f }
        , _prefixEnd{ -1 }
        , _sourceData{}
        , _listSourcePosition{}
        , _pDocument{ make_unique<EditorDocument>( EditorUndoHistorySubsystem::makeConfiguredLimit( getEditorToolDefaults() ) ) }
        , _history{ _pDocument->getStack() }
        , _readWidgetInteraction{}
        , _savedStackText{ string{} }
        , _meshPath{}
        , _sourceBounds{ AABB::empty() }
        , _target{}
        , _textureSampler{ editor::getSubsystem<AssetPaths>() } // 표본은 작업 스레드에서 돈다 — 경로 상태는 만드는 여기(에디터 스레드)서 찾아 넘긴다
        , _modifierInputs{ *this }
        , _previewTime{ 0.0f }
        , _selectedIndex{}
        , _inputBounds{ AABB::empty() }
        , _stagePreviewIndex{ constant::invalid_index::kInt32 }
        , _selectedControlPoint{}
        , _pointOwnerID{}
        , _mirrorAxis{ 0 }
    {
        _history.bind( SW_DELEGATE_LAMBDA( Delegate<string()>, [this]()
        {
            const expected<string> text = _stack.makeJSONText( -1 );
            if ( text.has_value() )
                return *text;
            // 스냅샷 형식이 글이라 실패를 실을 칸이 없다 — 빈 글은 `applyStackText` 가 거절해 이 단계의 되돌리기 · 다시 하기가 적용되지 않는다고 알린다
            SW_LOG_ERROR_ID( "MeshModifierEditorSubsystem.UndoSnapshotNotWritable", "Mesh modifier undo snapshot could not be written as JSON: %# - undoing this edit will be refused", text.error() );
            return string{};
        } ),
                       SW_DELEGATE_LAMBDA( Delegate<bool( const string& )>, [this]( const string& text )
        { return applyStackText( text ); } ),
                       SW_DELEGATE_METHOD( EditSnapshotHistory<string>::InteractionDelegate, &MeshModifierEditorSubsystem::readEditInteraction, this ) );
    }

    MeshModifierEditorSubsystem::~MeshModifierEditorSubsystem() = default;

    CommandStack& MeshModifierEditorSubsystem::getUndoStack()
    {
        return _pDocument->getStack();
    }

    expected<void> MeshModifierEditorSubsystem::setTarget( GameObject* pObject )
    {
        if ( isStackUnsaved() )
            return unexpected( Error{ ErrorKind::AlreadyExists, "the mesh modifier stack has unsaved edits - save or revert it before picking another mesh", _meshPath } );
        if ( pObject == nullptr )
        {
            clearTarget();
            return unexpected( Error{ ErrorKind::InvalidArgument, "no object to modify" } );
        }
        const MeshComponent* pMesh = pObject->getComponent<MeshComponent>();
        if ( pMesh == nullptr || MeshAssetFormat::isMeshAssetPath( pMesh->getMeshID() ) == false )
        {
            clearTarget();
            return unexpected( Error{ ErrorKind::Unsupported, "the object has no mesh component with a .mesh asset" } );
        }
        MeshAssetData sourceData;
        if ( MeshAssetFormat::loadFromAsset( AssetID{ pMesh->getMeshID() }, sourceData ) == false )
        {
            clearTarget();
            return unexpected( Error{ ErrorKind::ExternalFailure, "mesh modifier target could not be read", pMesh->getMeshID().c_str() } );
        }
        return setTargetData( pObject->getHandle(), pMesh->getMeshID().c_str(), std::move( sourceData ) );
    }

    expected<void> MeshModifierEditorSubsystem::setTargetData( GameObjectHandle target, string_view meshPath, MeshAssetData sourceData )
    {
        if ( isStackUnsaved() )
            return unexpected( Error{ ErrorKind::AlreadyExists, "the mesh modifier stack has unsaved edits - save or revert it before picking another mesh", _meshPath } );
        clearTarget();
        _sourceData = std::move( sourceData );
        MeshModifierEditorSubsystemInternal::expandToTriangleList( _sourceData );
        _meshPath = string( meshPath );
        _target   = target;

        _listSourcePosition.reserve( _sourceData._listVertex.size() );
        for ( const MeshVertex& vertex : _sourceData._listVertex )
        {
            _listSourcePosition.push_back( vertex.getPosition() );
        }
        _sourceBounds                = AABB::fromPoints( _listSourcePosition );
        const expected<bool> sidecar = loadSidecar(); // 사이드카가 없으면 빈 스택으로 시작한다
        if ( sidecar.has_value() == false )
        {
            clearTarget();
            return unexpected( sidecar.error() );
        }
        _savedStackText = _stack.makeJSONText( -1 ); // 사이드카가 없으면 빈 스택이 저장된 상태다(못 만들면 오류 값 - 저장되지 않은 것으로 본다)
        if ( _savedStackText.has_value() )
            _pDocument->markSaved();
        else
            _pDocument->markUnsaved();
        markDirty();
        return {};
    }

    bool MeshModifierEditorSubsystem::isStackUnsaved() const
    {
        // 저장 글을 못 만들었으면(잘못된 UTF-8) 저장되지 않은 것으로 본다 - 저장을 시도하면 이유가 남는다.
        return hasTarget() && ( _pDocument->isUnsaved() || _savedStackText.has_value() == false );
    }

    expected<string> MeshModifierEditorSubsystem::tryMakeSidecarText() const
    {
        if ( hasTarget() == false )
            return unexpected( Error{ ErrorKind::NotFound, "no mesh is picked" } );
        return _stack.makeJSONText();
    }

    bool MeshModifierEditorSubsystem::restoreSidecarText( string_view text )
    {
        MeshModifierStack restored;
        if ( hasTarget() == false || restored.readJSONText( text ) == false )
            return false;
        applyEdit( [this, &restored]()
        {
            _stack = std::move( restored );
            _selectedIndex.select( MathUtil::min( _selectedIndex.get(), _stack.getModifierCount() - 1 ) );
        } );
        return true;
    }

    void MeshModifierEditorSubsystem::revertStackToSaved()
    {
        if ( hasTarget() == false || isStackUnsaved() == false )
            return;
        bool bRestored = false;
        applyEdit( [this, &bRestored]()
        {
            bRestored = _savedStackText.has_value() && _stack.readJSONText( *_savedStackText );
            _selectedIndex.select( MathUtil::min( _selectedIndex.get(), _stack.getModifierCount() - 1 ) );
        } );
        if ( bRestored == false )
            SW_LOG_ERROR_ID( "MeshModifierEditorSubsystem.MeshModifierStackCould", "Mesh modifier stack of %# could not be restored to its saved state - undo brings the edits back", _meshPath.c_str() );
        else if ( _history.isHolding() == false )
            _pDocument->markSaved(); // 되돌리기 단계를 남겼지만 내용은 저장한 사이드카와 같다
    }

    void MeshModifierEditorSubsystem::shutdownSubsystem()
    {
        restoreOriginalMesh();
        _gpuPreviewMesh = nullptr;
    }

    void MeshModifierEditorSubsystem::resetToFreshEditor()
    {
        clearTarget();
        _history.clear();
    }

    void MeshModifierEditorSubsystem::clearTarget()
    {
        restoreOriginalMesh(); // 옛 대상이 살아 있으면 원래 메시로 - 대상이 바뀌면 미리보기 메시도 새로 만든다
        _gpuPreviewMesh   = nullptr;
        _gpuBlockingIndex = constant::invalid_index::kInt32;
        _stack.clear();
        _previewMesh          = MeshModifierMesh{};
        _stagePreviewMesh     = MeshModifierMesh{};
        _prefixMesh           = MeshModifierMesh{};
        _bPreviewSegmentDirty = SW_TRUE;
        _bStageSegmentDirty   = SW_TRUE;
        _listPrefixInputBounds.clear();
        _listPrefixInputWeight.clear();
        _prefixKey.clear();
        _prefixEnd  = -1; // 다음 refreshPreview 가 앞부분 캐시를 새로 건다
        _sourceData = MeshAssetData{};
        _listSourcePosition.clear();
        _meshPath.clear();
        _sourceBounds = AABB::empty();
        _target       = GameObjectHandle{};
        _selectedIndex.clear();
        _stagePreviewIndex = constant::invalid_index::kInt32;
        _inputBounds       = AABB::empty();
        _selectedControlPoint.clear();
        _history.clear();
        _savedStackText = string{};
        _pDocument->markSaved();
        markDirty();
        _bStagePreviewDirty = SW_TRUE;
        _bInputBoundsDirty  = SW_TRUE;
    }

    GameObject* MeshModifierEditorSubsystem::findTarget() const
    {
        return _target.isValid() ? findGameObject( _target ) : nullptr;
    }

    void MeshModifierEditorSubsystem::runEdit( const Delegate<void()>& edit )
    {
        (void)_history.getEditRecorder().edit( "Edit", [&edit]()
        {
            edit();
            return true;
        } );
        markDirty();
    }

    EditInteraction MeshModifierEditorSubsystem::readEditInteraction() const
    {
        if ( MeshModifierHandleCommand::isDragging() )
            return EditInteraction::Continuous;
        return _readWidgetInteraction.isBound() ? _readWidgetInteraction() : EditInteraction::Commit;
    }

    bool MeshModifierEditorSubsystem::applyStackText( const string& text )
    {
        if ( _stack.readJSONText( text ) == false ) // 스스로 만든 글이라 드물다. 실패하면 앞 스택 그대로다
            return false;
        _selectedIndex.select( MathUtil::min( _selectedIndex.get(), _stack.getModifierCount() - 1 ) );
        markDirty();
        return true;
    }

    void MeshModifierEditorSubsystem::refreshPreview()
    {
        if ( _bPreviewDirty == false || hasTarget() == false )
            return;
        _bPreviewDirty      = SW_FALSE;
        _bStagePreviewDirty = SW_TRUE; // 단계 미리보기도 같은 스택 상태를 따라간다
        // 구간 이름이 미리보기 비용의 측정 질문(MeshModifierPreviewCost MM2)이 읽는 자리다: 스택 적용(CPU) → 셰이딩 미리보기 갱신(GPU 프로그램 또는 CPU 결과 메시).
        SW_PROFILE_SCOPE( "Editor.MeshModifiers.Refresh" );
        MeshModifierEvaluation evaluation = makeEvaluation();
        updatePrefixCache( evaluation, true );
        // 고른 모디파이어 앞까지는 캐시를 이어 쓰고 그 뒤만 다시 건다 - 끌기 · 입력 중에는 보통 고른 것만 바뀐다
        _previewMesh                                   = _prefixMesh;
        _listPreviewInputBounds                        = _listPrefixInputBounds; // 복사 대입이라 멤버가 쥔 저장 공간을 다시 쓴다
        _listPreviewInputWeight                        = _listPrefixInputWeight;
        const vector<AABB>&            listInputBounds = _listPreviewInputBounds;
        const vector<vector<float32>>& listInputWeight = _listPreviewInputWeight;
        evaluation._pListInputBounds                   = &_listPreviewInputBounds; // GPU 프로그램이 싣는 입력 상자 - 이 적용에서 공짜로 모은다
        evaluation._pListInputWeight                   = &_listPreviewInputWeight; // 모디파이어별 입력 가중치(정점별 세기 표) - 같은 적용에서 모은다
        {
            SW_PROFILE_SCOPE( "Editor.MeshModifiers.Apply" );
            _stack.applyRange( _previewMesh, evaluation, _prefixEnd, _stack.getModifierCount() );
            _stack.finishApply( _previewMesh );
        }
        _bPreviewSegmentDirty = SW_TRUE;
        updateShadedPreview( evaluation, listInputBounds, listInputWeight );
    }

    MeshModifierEvaluation MeshModifierEditorSubsystem::makeEvaluation() const
    {
        MeshModifierEvaluation evaluation{};
        evaluation._meshToWorld  = computeMeshToWorld();
        evaluation._pInputs      = &_modifierInputs;
        evaluation._time         = _previewTime;
        evaluation._pTaskManager = editor::findSubsystem<TaskSubsystem>(); // 변형 적용(미리보기 · 베이크)을 병렬로 돌린다
        // 나눠 걸어도 스택 입력은 원본 위치다(`MeshModifierStack::apply` 가 복사해 넘기는 것과 같은 값)
        if ( _stack.needsStackInputPosition() )
            evaluation._pListStackInputPosition = &_listSourcePosition;
        return evaluation;
    }

    void MeshModifierEditorSubsystem::updatePrefixCache( const MeshModifierEvaluation& evaluation, bool bStackChanged )
    {
        const int32 prefixEnd = MathUtil::clamp( _selectedIndex.get(), 0, _stack.getModifierCount() );
        if ( bStackChanged == false && prefixEnd == _prefixEnd )
            return;
        // 앞부분의 결과는 앞부분 모디파이어 상태(저장 글) · 시간 · 메시 변환으로 정해진다. 셋이 같으면 다시 걸지 않는다
        // 열쇠를 못 만들면(잘못된 UTF-8) 같다고 보지 않고 매번 다시 건다.
        expected<string> key   = _stack.makePrefixJSONText( prefixEnd );
        const bool       bSame = key.has_value() && prefixEnd == _prefixEnd && *key == _prefixKey && evaluation._time == _prefixTime && evaluation._meshToWorld == _prefixMeshToWorld;
        if ( bSame )
            return;
        _prefixEnd         = prefixEnd;
        _prefixKey         = key.has_value() ? std::move( *key ) : string{};
        _prefixTime        = evaluation._time;
        _prefixMeshToWorld = evaluation._meshToWorld;
        makeSourceMesh( _prefixMesh );
        _listPrefixInputBounds.clear();
        _listPrefixInputWeight.clear();
        MeshModifierEvaluation prefixEvaluation = evaluation;
        prefixEvaluation._pListInputBounds      = &_listPrefixInputBounds;
        prefixEvaluation._pListInputWeight      = &_listPrefixInputWeight;
        _stack.applyRange( _prefixMesh, prefixEvaluation, 0, prefixEnd );
        _bInputBoundsDirty  = SW_TRUE;
        _bStagePreviewDirty = SW_TRUE;
    }

    void MeshModifierEditorSubsystem::setShadedPreviewEnabled( bool bEnabled )
    {
        if ( _bShadedPreview == bEnabled )
            return;
        _bShadedPreview = bEnabled;
        _bPreviewDirty  = SW_TRUE; // 다음 refreshPreview 가 끼우거나 되돌린다
        if ( bEnabled == false )
            restoreOriginalMesh();
    }

    void MeshModifierEditorSubsystem::updateShadedPreview( const MeshModifierEvaluation& evaluation, const vector<AABB>& listInputBounds,
                                                           const vector<vector<float32>>& listInputWeight )
    {
        (void)MeshModifierGPUProgram::canMake( _stack, &_gpuBlockingIndex );
        GameObject*    pObject   = findTarget();
        MeshComponent* pMeshComp = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        if ( _bShadedPreview == false || pMeshComp == nullptr )
        {
            restoreOriginalMesh();
            return;
        }
        // 텍스처를 읽는 모디파이어가 있으면 프로그램이 정점 UV 표를 싣는다(원본 UV 와 같다 - UV 를 바꾸는 모디파이어는 GPU 로 못 옮기는 쪽이다)
        const vector<float2>* pListUV = _previewMesh.hasUV() ? &_previewMesh._listUV : nullptr;
        if ( MeshModifierGPUProgram::make( _stack, evaluation, listInputBounds, &listInputWeight, static_cast<uint32>( _previewMesh._listPosition.size() ), pListUV, _listGPUProgram ) )
        {
            // 정점 색을 칠하는 모디파이어(Paint 색 대상)가 있으면 GPU 메시의 정점 스트림 색을 CPU 결과로 덮는다 - 모프 풀은 위치 · 법선 · 탄젠트만 바꾸고 색은 정점 스트림에서 읽는다.
            // 그리는 중인 메시를 제자리에서 고치지 않고 새 메시로 갈아 끼운다(렌더 스냅샷이 옛 메시를 쥔다). 색을 안 칠하는 스택이 되면 원본 색의 새 메시로 한 번 되돌린다.
            const bool bPaintsColor  = hasColorPainter( _stack );
            const bool bColorChanges = bPaintsColor || _bGPUPreviewColored;
            if ( _gpuPreviewMesh == nullptr || bColorChanges )
            {
                shared_ptr<Mesh> fresh = Mesh::create( MeshCPUAccess::Keep );
                // 원본을 삼각형 목록으로 풀어 두었다(`expandToTriangleList`) — 정점 수가 같으므로 인덱스가 그대로 맞는다.
                (void)fresh->setGeometry( bPaintsColor ? makeColoredVertices( _sourceData._listVertex, _previewMesh ) : _sourceData._listVertex, vector<uint32>( _sourceData._listIndex ) );
                fresh->setGPUMorphEnabled( true );
                // mountPreviewMesh 가 옛 GPU 메시를 "우리 것" 으로 알아보도록 잠시 CPU 칸에 둔다
                _cpuPreviewMesh     = std::move( _gpuPreviewMesh );
                _gpuPreviewMesh     = std::move( fresh );
                _bGPUPreviewColored = bPaintsColor;
            }
            _gpuPreviewMesh->setGPUDeformProgram( _listGPUProgram );
            mountPreviewMesh( *pMeshComp, _gpuPreviewMesh );
            _cpuPreviewMesh = nullptr;
            return;
        }
        // GPU 표에 없는 모디파이어가 있다 - 방금 건 CPU 결과를 정점으로 올린다. 그리는 중인 메시를 고치지 않고 새 메시로 바꿔 끼운다
        // (렌더 스냅샷이 옛 메시를 쥐고 있어 제자리 갱신은 안전하지 않다 - 그래서 비용은 새 메시 만들기 + 탄젠트 + 정점 풀 재업로드다: MeshModifierPreviewCost MM3 결정)
        SW_PROFILE_SCOPE( "Editor.MeshModifiers.CPUMesh" );
        SW_PROFILE_COUNT( "Editor.MeshModifiers.CPUMeshVertices", static_cast<uint32>( _previewMesh._listPosition.size() ) );
        shared_ptr<Mesh> cpuMesh = Mesh::create( MeshCPUAccess::Keep );
        (void)cpuMesh->setGeometry( MeshModifierEditorSubsystemInternal::makeVertices( _sourceData._listVertex, _previewMesh ), vector<uint32>( _sourceData._listIndex ) );
        mountPreviewMesh( *pMeshComp, cpuMesh );
        _cpuPreviewMesh = std::move( cpuMesh );
    }

    void MeshModifierEditorSubsystem::mountPreviewMesh( MeshComponent& meshComponent, const shared_ptr<Mesh>& mesh )
    {
        const shared_ptr<Mesh>& current      = meshComponent.getMesh();
        const bool              bOursMounted = current != nullptr && ( current == _gpuPreviewMesh || current == _cpuPreviewMesh );
        if ( current == mesh )
            return;
        if ( bOursMounted == false )
            _originalMesh = current; // 처음 끼우거나, 그사이 누가 다른 메시를 걸었다
        meshComponent.setMesh( mesh );
    }

    void MeshModifierEditorSubsystem::restoreOriginalMesh()
    {
        if ( _originalMesh == nullptr )
            return;
        GameObject*    pObject   = findTarget();
        MeshComponent* pMeshComp = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        // 그사이 누가 다른 메시를 걸었으면(메시 id 변경 · 되돌리기) 그쪽을 존중한다
        const bool bOursMounted = pMeshComp != nullptr && ( pMeshComp->getMesh() == _gpuPreviewMesh || pMeshComp->getMesh() == _cpuPreviewMesh );
        if ( bOursMounted )
            pMeshComp->setMesh( _originalMesh );
        _originalMesh   = nullptr;
        _cpuPreviewMesh = nullptr;
    }

    const vector<float3>& MeshModifierEditorSubsystem::acquirePreviewSegments()
    {
        const float4x4 meshToWorld = computeMeshToWorld();
        if ( _bPreviewSegmentDirty || ( meshToWorld == _previewSegmentMeshToWorld ) == false )
        {
            _bPreviewSegmentDirty      = SW_FALSE;
            _previewSegmentMeshToWorld = meshToWorld;
            makeSegments( _previewMesh, meshToWorld, _listPreviewSegment );
        }
        return _listPreviewSegment;
    }

    const vector<float3>& MeshModifierEditorSubsystem::acquireStagePreviewSegments()
    {
        refreshPreview();
        const int32 lastIndex       = _selectedIndex.get();
        const bool  bNoNextModifier = hasTarget() == false || lastIndex < 0 || lastIndex + 1 >= _stack.getModifierCount();
        if ( bNoNextModifier )
        {
            _listStageSegment.clear();
            _bStageSegmentDirty = SW_TRUE;
            return _listStageSegment;
        }
        const MeshModifierEvaluation evaluation = makeEvaluation();
        updatePrefixCache( evaluation, false ); // 고른 번호만 바뀌었으면 앞부분 캐시를 그 번호로 옮긴다
        if ( _bStagePreviewDirty || _stagePreviewIndex != lastIndex )
        {
            _bStagePreviewDirty = SW_FALSE;
            _stagePreviewIndex  = lastIndex;
            // 앞부분 캐시(고른 것 앞까지)에 고른 모디파이어 하나만 더 건다. 법선 재계산은 위치에 영향이 없어 건너뛴다(선만 그린다)
            _stagePreviewMesh = _prefixMesh;
            _stack.applyRange( _stagePreviewMesh, evaluation, lastIndex, lastIndex + 1 );
            _bStageSegmentDirty = SW_TRUE;
        }
        if ( _bStageSegmentDirty || ( evaluation._meshToWorld == _stageSegmentMeshToWorld ) == false )
        {
            _bStageSegmentDirty      = SW_FALSE;
            _stageSegmentMeshToWorld = evaluation._meshToWorld;
            makeSegments( _stagePreviewMesh, evaluation._meshToWorld, _listStageSegment );
        }
        return _listStageSegment;
    }

    const AABB& MeshModifierEditorSubsystem::getSelectedModifierInputBounds()
    {
        refreshPreview();
        const int32 selectedIndex       = _selectedIndex.get();
        const bool  bNoPreviousModifier = hasTarget() == false || selectedIndex <= 0 || selectedIndex >= _stack.getModifierCount();
        if ( bNoPreviousModifier )
            return _sourceBounds; // 첫 모디파이어의 입력은 원본 그대로다
        // 고른 모디파이어의 입력 = 앞부분 캐시(앞 모디파이어까지 건 결과). 캐시가 다시 걸렸을 때만 상자를 다시 센다
        updatePrefixCache( makeEvaluation(), false );
        if ( _bInputBoundsDirty )
        {
            _bInputBoundsDirty = SW_FALSE;
            _inputBounds       = AABB::fromPoints( _prefixMesh._listPosition );
        }
        return _inputBounds.isValid() ? _inputBounds : _sourceBounds;
    }

    void MeshModifierEditorSubsystem::makeSegments( const MeshModifierMesh& mesh, const float4x4& meshToWorld, vector<float3>& outListSegmentPoint )
    {
        outListSegmentPoint.clear();
        const size_t triangleCount = mesh._listPosition.size() / 3;
        if ( triangleCount == 0 )
            return;
        const size_t stride = ( triangleCount + kMaxPreviewTriangleCount - 1 ) / kMaxPreviewTriangleCount;
        outListSegmentPoint.reserve( ( triangleCount / stride + 1 ) * 6 );
        for ( size_t triangle = 0; triangle < triangleCount; triangle += stride )
        {
            const float3 pointA = float3::transform( mesh._listPosition[triangle * 3], meshToWorld );
            const float3 pointB = float3::transform( mesh._listPosition[triangle * 3 + 1], meshToWorld );
            const float3 pointC = float3::transform( mesh._listPosition[triangle * 3 + 2], meshToWorld );
            outListSegmentPoint.push_back( pointA );
            outListSegmentPoint.push_back( pointB );
            outListSegmentPoint.push_back( pointB );
            outListSegmentPoint.push_back( pointC );
            outListSegmentPoint.push_back( pointC );
            outListSegmentPoint.push_back( pointA );
        }
    }

    float4x4 MeshModifierEditorSubsystem::computeMeshToWorld() const
    {
        const GameObject* pObject = findTarget();
        if ( pObject == nullptr )
            return float4x4{};
        const MeshComponent* pMesh = pObject->getComponent<MeshComponent>();
        return pMesh != nullptr ? pMesh->getWorldMatrix() : float4x4{};
    }

    optional<DiskPath> MeshModifierEditorSubsystem::findSidecarPath() const
    {
        if ( hasTarget() == false )
            return nullopt;
        // 곁 파일은 아직 없을 수 있다 — 메시 파일(상대 키면 읽기가 고른 그 파일) 곁에 쓴다.
        const auto meshPath = editor::getSubsystem<AssetPaths>().toDiskPath( _meshPath );
        if ( meshPath.has_value() == false )
            return nullopt; // 이유는 toDiskPath 가 남겼다
        return FileUtil::toDiskPath( MeshModifierStack::makeSidecarPath( meshPath->str() ) );
    }

    bool MeshModifierEditorSubsystem::saveSidecar( AssetWriter& writer )
    {
        const optional<DiskPath> path = findSidecarPath();
        if ( path.has_value() == false )
            return false;
        const AssetWriteResult written = writer.saveAsset( *path, _stack );
        if ( written == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "MeshModifierEditorSubsystem.FailedWriteMeshModifier", "Failed to write mesh modifier stack %#", path->c_str() );
            return false;
        }
        _savedStackText = _stack.makeJSONText( -1 );
        _pDocument->markSaved();
        SW_LOG_INFO_ID( "MeshModifierEditorSubsystem.MeshModifierStackSaved", "Mesh modifier stack saved to %#", path->c_str() );
        return true;
    }

    expected<bool> MeshModifierEditorSubsystem::loadSidecar()
    {
        if ( hasTarget() == false )
            return false;
        const auto path = editor::getSubsystem<AssetPaths>().findLooseFile( MeshModifierStack::makeSidecarPath( _meshPath ) );
        if ( path.has_value() == false )
            return false;
        // 기준은 읽은 뒤에 잡는다 — 읽지 못한 문서를 기준으로 두면 밖에서 바뀜 검사가 그 문서를 덮는 저장을 막지 않는다.
        if ( _stack.loadFromFile( *path ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the mesh modifier stack file could not be read - fix or remove it before editing this mesh", path->str() } );
        _pDocument->getWriter().capture( *path );
        _savedStackText = _stack.makeJSONText( -1 );
        _pDocument->markSaved();
        _selectedIndex.select( _stack.getModifierCount() > 0 ? 0 : ListSelection::kNone );
        markDirty();
        return true;
    }

    bool MeshModifierEditorSubsystem::reloadSidecar()
    {
        expected<bool> loaded = false;
        applyEdit( [this, &loaded]()
        { loaded = loadSidecar(); } );
        if ( loaded.has_value() == false )
            SW_LOG_WARNING_ID( "MeshModifierEditorSubsystem.MeshModifierStackCould2", "Mesh modifier stack %# could not be read", loaded.error().detail() );
        const bool bLoaded = loaded.has_value() && *loaded;
        if ( bLoaded && _history.isHolding() == false )
            _pDocument->markSaved(); // 읽기가 저장 지점을 둔 뒤 단계가 올라갔다 — 읽은 스택이 저장 지점이다
        return bLoaded;
    }

    bool MeshModifierEditorSubsystem::bake( string* pOutPath ) const
    {
        if ( hasTarget() == false || _sourceData._listVertex.empty() )
            return false;
        MeshModifierMesh mesh{};
        makeSourceMesh( mesh );
        _stack.apply( mesh, makeEvaluation() ); // 스택 입력 위치는 원본 위치라 `makeSourceMesh` 의 위치와 같다

        MeshAssetData baked{};
        baked._listVertex     = MeshModifierEditorSubsystemInternal::makeVertices( _sourceData._listVertex, mesh );
        baked._listIndex      = _sourceData._listIndex;
        baked._listSkinVertex = _sourceData._listSkinVertex;
        baked._skinBinding    = _sourceData._skinBinding;
        if ( _sourceData._listMorphTarget.empty() == false )
            SW_LOG_WARNING_ID( "MeshModifierEditorSubsystem.MeshMorphTargetsThey", "Mesh '%#' has %# morph targets - they are dropped from the baked mesh", _meshPath.c_str(), _sourceData._listMorphTarget.size() );

        // 구운 메시도 원본 메시 파일 곁이다
        const optional<DiskPath> path = editor::getSubsystem<AssetPaths>().toDiskPath( _meshPath ).transform( []( const DiskPath& meshPath )
        { return DiskPath{ FileUtil::toDiskPath( MeshModifierStack::makeBakedMeshPath( meshPath.str() ) ) }; } );
        AssetWriter              writer; // 구운 메시는 연 문서가 아니다 — 읽기 전용만 본다
        const AssetWriteResult   saved = path.has_value() ? writer.save( *path, [&baked]( const AbsolutePath& writable )
          { return MeshAssetFormat::saveToFile( writable, baked ); } )
                                                          : AssetWriteResult::Failed;
        if ( saved == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( saved == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "MeshModifierEditorSubsystem.FailedWriteBakedMesh", "Failed to write the baked mesh of '%#'", _meshPath.c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "MeshModifierEditorSubsystem.BakedMeshWritten", "Baked mesh written to %#", path->c_str() );
        if ( pOutPath != nullptr )
            *pOutPath = editor::getSubsystem<AssetPaths>().toAssetID( *path );
        return true;
    }

    int32 MeshModifierEditorSubsystem::getSelectedControlPoint() const
    {
        const MeshModifier* pSelected  = _stack.findModifier( _selectedIndex.get() );
        const bool          bSameOwner = pSelected != nullptr && _pointOwnerID.isValid() && pSelected->getInstanceID() == _pointOwnerID;
        return bSameOwner ? _selectedControlPoint.get() : ListSelection::kNone;
    }

    void MeshModifierEditorSubsystem::setSelectedControlPoint( int32 index )
    {
        _selectedControlPoint.select( index );
        const MeshModifier* pSelected = _stack.findModifier( _selectedIndex.get() );
        _pointOwnerID                 = pSelected != nullptr ? pSelected->getInstanceID() : IdentityToken{};
    }

    void MeshModifierEditorSubsystem::setPreviewTime( float32 time )
    {
        if ( MathUtil::isFinite( time ) == false || time == _previewTime )
            return;
        _previewTime   = time;
        _bPreviewDirty = SW_TRUE;
    }

    void MeshModifierEditorSubsystem::advancePreviewTime( float32 deltaSeconds )
    {
        const bool bValidDelta = MathUtil::isFinite( deltaSeconds ) && deltaSeconds > 0.0f;
        const bool bAdvance    = _bPreviewPlaying && hasTarget() && bValidDelta;
        if ( bAdvance == false )
            return;
        // 시간 칸의 범위 [0, kMaxPreviewTimeSeconds] 안에서 되감아 돈다
        setPreviewTime( MathUtil::fmod( _previewTime + deltaSeconds, kMaxPreviewTimeSeconds.toSecondsFloat32() ) );
    }

    bool MeshModifierEditorSubsystem::tryGetWorldMatrix( string_view reference, float4x4& outMatrix ) const
    {
        const GameObject* pObject = MeshModifierEditorSubsystemInternal::findObjectByName( reference );
        if ( pObject == nullptr )
            return false;
        outMatrix = MeshModifierEditorSubsystemInternal::getWorldMatrix( *pObject );
        return true;
    }

    bool MeshModifierEditorSubsystem::tryGetCurveLength( string_view reference, float32& outLength ) const
    {
        const GameObject*      pObject = MeshModifierEditorSubsystemInternal::findObjectByName( reference );
        const SplineComponent* pSpline = pObject != nullptr ? pObject->getComponent<SplineComponent>() : nullptr;
        if ( pSpline == nullptr || pSpline->getLocalPath().isValid() == false )
            return false;
        outLength = pSpline->getLocalPath().getLength(); // 오브젝트 스케일은 반영하지 않는다(편집 미리보기 근사)
        return true;
    }

    bool MeshModifierEditorSubsystem::trySampleCurve( string_view reference, float32 fraction, float3& outPosition, float3& outTangent ) const
    {
        const GameObject*      pObject = MeshModifierEditorSubsystemInternal::findObjectByName( reference );
        const SplineComponent* pSpline = pObject != nullptr ? pObject->getComponent<SplineComponent>() : nullptr;
        if ( pSpline == nullptr || pSpline->getLocalPath().isValid() == false )
            return false;
        // 에디터에서는 월드 경로가 얼려 있지 않을 수 있어 로컬 경로를 오브젝트 월드 변환으로 옮긴다
        const SplineSample sample = pSpline->getLocalPath().sampleAtFraction( MathUtil::saturate( fraction ) );
        const float4x4     world  = MeshModifierEditorSubsystemInternal::getWorldMatrix( *pObject );
        outPosition               = float3::transform( sample._position, world );
        outTangent                = ( float3::transformVector( sample._tangent, world ) ).normalizeOr( sample._tangent, MathUtil::kEpsilon );
        return true;
    }

    bool MeshModifierEditorSubsystem::tryGetMeshTriangles( string_view reference, vector<float3>& outListPosition ) const
    {
        outListPosition.clear();
        const GameObject*    pObject = MeshModifierEditorSubsystemInternal::findObjectByName( reference );
        const MeshComponent* pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr || MeshAssetFormat::isMeshAssetPath( pMesh->getMeshID() ) == false )
            return false;
        // 평가마다 파일을 읽지 않고 엔진 메시 캐시의 공유 메시를 CPU 정점을 쥔 채로 받는다 - 처음 한 번만 파일을 다시 읽고, 파일이 바뀌면 핫 리로드가 같은 메시를 고친다
        const shared_ptr<Mesh> pShared = MeshCache::acquire( pMesh->getMeshID(), MeshCPUAccess::Keep );
        if ( pShared == nullptr )
            return false;
        const vector<MeshVertex>& listVertex = pShared->getCPUView().getVertices();
        const float4x4            world      = pMesh->getWorldMatrix();
        outListPosition.reserve( pShared->getIndices().size() );
        for ( const uint32 index : pShared->getIndices() ) // 삼각형 꼭짓점마다 한 점(셋씩) — 메시를 만들 때 번호 범위를 봤다
        {
            outListPosition.push_back( float3::transform( listVertex[index].getPosition(), world ) );
        }
        return true;
    }

    bool MeshModifierEditorSubsystem::trySampleTexture( string_view assetPath, const float2& uv, float4& outColor ) const
    {
        // CPU 표본기가 이미지를 읽어 캐시한다(파일 시간으로 갱신하므로 여기서 캐시를 비우지 않는다). 못 읽으면 false 라 모디파이어가 항등이 된다
        return _textureSampler.trySample( assetPath, uv, outColor );
    }

    void MeshModifierEditorSubsystem::makeSourceMesh( MeshModifierMesh& outMesh ) const
    {
        const size_t count = _sourceData._listVertex.size();
        outMesh._listPosition.resize( count );
        outMesh._listNormal.resize( count );
        outMesh._listUV.resize( count );
        outMesh._listColor.resize( count );
        outMesh._listWeight.clear();
        for ( size_t index = 0; index < count; ++index )
        {
            const MeshVertex& vertex     = _sourceData._listVertex[index];
            outMesh._listPosition[index] = vertex.getPosition();
            outMesh._listNormal[index]   = vertex.getNormal();
            outMesh._listUV[index]       = float2{ vertex._arrUV[0], vertex._arrUV[1] };
            outMesh._listColor[index]    = float4{ vertex._arrColor[0], vertex._arrColor[1], vertex._arrColor[2], vertex._arrColor[3] };
        }
    }

    SW_EDITOR_SUBSYSTEM( MeshModifierEditorSubsystem, 9400 );

    SW_AUTOMATION_WATCH( meshModifierCount, "MeshModifiers.ModifierCount", "Modifiers in the mesh modifier stack (0 without a target)",
                         &MeshModifierEditorSubsystemWatches::readModifierCount, Simulation );
    SW_AUTOMATION_WATCH( meshModifierGPUPreview, "MeshModifiers.GPUPreviewActive", "1 when the target mesh is drawn by the GPU modifier program",
                         &MeshModifierEditorSubsystemWatches::readGPUPreviewActive, Render );
    SW_AUTOMATION_WATCH( meshModifierCenterOffset, "MeshModifiers.SelectedCenterOffset", "Distance of the selected modifier's gizmo center from the source bounds center",
                         &MeshModifierEditorSubsystemWatches::readSelectedCenterOffset, Simulation );
    SW_AUTOMATION_WATCH( meshModifierFirstParam, "MeshModifiers.SelectedFirstParam", "First (scalar) parameter of the selected modifier",
                         &MeshModifierEditorSubsystemWatches::readSelectedFirstParam, Simulation );
    SW_AUTOMATION_WATCH( meshModifierNestedCount, "MeshModifiers.NestedCount", "Nested modifiers of the selected Deformable", &MeshModifierEditorSubsystemWatches::readNestedCount, Simulation );
    SW_AUTOMATION_WATCH( meshModifierCurveListItems, "MeshModifiers.CurveListItemCount", "Items of the selected modifier's first curve list",
                         &MeshModifierEditorSubsystemWatches::readCurveListItemCount, Simulation );
    SW_AUTOMATION_WATCH( meshModifierCurveListKeys, "MeshModifiers.CurveListKeyCount", "Keys over all items of the selected modifier's first curve list",
                         &MeshModifierEditorSubsystemWatches::readCurveListKeyCount, Simulation );
    SW_AUTOMATION_WATCH( meshModifierReferenceList, "MeshModifiers.ReferenceListCount", "Named items of the selected modifier's first reference list",
                         &MeshModifierEditorSubsystemWatches::readReferenceListCount, Simulation );
} // namespace sw::editor
