#include "pch.h"

#include "Editor/Common/Widgets/PropertyGrid/Model/SceneObjectReferencePickerState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Scene/DevSceneIterationAccess.h"

#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneObjectReference.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct SceneObjectReferencePickerStateInternal
        {
            static string formatValue( const SceneObjectReference& value, const PropertyInfo& prop )
            {
                // 참조는 값 자체라 값 주소 쪽 변환으로 쓴다(객체 주소 쪽은 오프셋을 한 번 더 더한다).
                return ValueSerializer::formatValueText( ValueAddress{ &value }, prop._typeName, SerializeContext::getDefault( SerializePurpose::Authoring ) );
            }

            /** @brief 참조가 가리키는 로드된 씬입니다. 없으면 nullptr 입니다. */
            static const Scene* findTargetScene( const SceneSubsystem& sceneManager, const SceneObjectReference& value )
            {
                for ( const unique_ptr<Scene>& scene : sceneManager.getLoadedScenes() )
                {
                    if ( scene != nullptr && value.isTargetScene( *scene ) )
                        return scene.get();
                }
                return nullptr;
            }

            /** @brief 참조를 만들 수 있는 씬(오브젝트 관리자가 있고 저장한 적 있어 경로가 있다)이면 true 입니다. */
            static bool canReferenceInto( const Scene& scene ) { return scene.getObjectManager() != nullptr && scene.getSourcePath().empty() == false; }

            /** @brief 오브젝트 @p objectID 가 사는, 참조를 만들 수 있는 올라온 씬입니다. 없으면 nullptr 입니다. */
            static Scene* findObjectScene( uint64 objectID )
            {
                for ( const unique_ptr<Scene>& scene : editor::getSubsystem<SceneSubsystem>().getLoadedScenes() )
                {
                    const bool bSceneHasObject = scene != nullptr && canReferenceInto( *scene ) && scene->getObjectManager()->findGameObjectByID( objectID ) != nullptr;
                    if ( bSceneHasObject )
                        return scene.get();
                }
                return nullptr;
            }

            /** @brief 행 @p rowID 의 참조 값과 그 프로퍼티(@p outpProp)입니다. 행이 없거나 참조 칸이 아니면 nullptr 입니다. */
            static const SceneObjectReference* findRowReference( const PropertyGridViewModel& model, uint32 rowID, const PropertyInfo*& outpProp )
            {
                MutableObjectAddress instance{ nullptr };
                if ( model.findRowValue( rowID, instance, outpProp ) == false )
                    return nullptr;
                return outpProp->getValuePointer<SceneObjectReference>( instance.get() );
            }
        };
    } // namespace

    SceneObjectReferencePickerState::SceneObjectReferencePickerState()
        : _preview{}
        , _currentText{}
        , _noneText{}
        , _listScene{}
        , _bWarn{ SW_FALSE }
    {
    }

    bool SceneObjectReferencePickerState::gatherPreview( const PropertyGridViewModel& model, uint32 rowID, SceneObjectReferencePickerState& outChoices )
    {
        using Internal                     = SceneObjectReferencePickerStateInternal;
        const PropertyInfo*         pProp  = nullptr;
        const SceneObjectReference* pValue = Internal::findRowReference( model, rowID, pProp );
        if ( pValue == nullptr )
            return false;
        const PropertyInfo&   prop         = *pProp;
        const SceneSubsystem& sceneManager = editor::getSubsystem<SceneSubsystem>();

        uint64                                  resolvedID{ 0 };
        const SceneObjectResolveResult          state = SceneObjectReference::resolve( sceneManager, *pValue, resolvedID );
        fixed_string<constant::buffer::kMax512> preview;
        switch ( state )
        {
            case SceneObjectResolveResult::Unset:
            {
                preview.assignFormat( "(none)" );
                break;
            }
            case SceneObjectResolveResult::SceneNotLoaded:
            {
                preview.assignFormatTruncated( "(scene not loaded) %# #%#", pValue->_targetScene.path(), pValue->_fileID );
                break;
            }
            case SceneObjectResolveResult::ObjectMissing:
            {
                preview.assignFormatTruncated( "(missing) %# #%#", pValue->_targetScene.path(), pValue->_fileID );
                break;
            }
            case SceneObjectResolveResult::ObjectNotLoaded:
            {
                preview.assignFormatTruncated( "(not loaded) %# #%#", pValue->_targetScene.path(), pValue->_fileID );
                break;
            }
            case SceneObjectResolveResult::Resolved:
            {
                const GameObject* pObject = editor::findObjectInScene( Internal::findTargetScene( sceneManager, *pValue ), resolvedID );
                preview.assignFormatTruncated( "%# / %#", PathText::getFileNamePart( pValue->_targetScene.path() ), pObject != nullptr ? pObject->getName().c_str() : "?" );
                break;
            }
        }
        outChoices._preview = preview.c_str();
        outChoices._bWarn   = state == SceneObjectResolveResult::ObjectMissing ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool SceneObjectReferencePickerState::gatherValueTexts( const PropertyGridViewModel& model, uint32 rowID, SceneObjectReferencePickerState& outChoices )
    {
        using Internal                     = SceneObjectReferencePickerStateInternal;
        const PropertyInfo*         pProp  = nullptr;
        const SceneObjectReference* pValue = Internal::findRowReference( model, rowID, pProp );
        if ( pValue == nullptr )
            return false;
        outChoices._currentText = Internal::formatValue( *pValue, *pProp );
        outChoices._noneText    = Internal::formatValue( SceneObjectReference{}, *pProp );
        return true;
    }

    void SceneObjectReferencePickerState::gatherScenes( const PropertyGridViewModel& model, uint32 rowID, SceneObjectReferencePickerState& inoutChoices )
    {
        inoutChoices._listScene.clear();
        const PropertyInfo*         pProp  = nullptr;
        const SceneObjectReference* pValue = SceneObjectReferencePickerStateInternal::findRowReference( model, rowID, pProp );
        if ( pValue == nullptr )
            return;
        for ( const unique_ptr<Scene>& scene : editor::getSubsystem<SceneSubsystem>().getLoadedScenes() )
        {
            if ( scene == nullptr || scene->getObjectManager() == nullptr )
                continue;
            inoutChoices._listScene.push_back( SceneObjectReferenceScene{} );
            collectSceneChoices( *scene, *pValue, inoutChoices._listScene.back() );
        }
    }

    void SceneObjectReferencePickerState::collectSceneChoices( const Scene& scene, const SceneObjectReference& current, SceneObjectReferenceScene& outRow )
    {
        outRow = SceneObjectReferenceScene{};
        // 경로가 없는 씬(저장한 적 없음)은 참조를 만들 수 없다 — 제목을 비워 두면 그리는 쪽이 이유를 보인다.
        if ( SceneObjectReferencePickerStateInternal::canReferenceInto( scene ) == false )
            return;
        outRow._title = PathText::getFileNamePart( scene.getSourcePath() );
        uint64 currentID{ 0 };
        if ( SceneObjectReference::resolveInScene( scene, current, currentID ) == SceneObjectResolveResult::Resolved )
            outRow._currentObjectID = currentID;
        scene.getObjectManager()->forEachGameObject( DevSceneIterationAccess::getKey(), [&outRow]( GameObject* pObject )
        { outRow._listChoice.push_back( SceneObjectReferenceChoice{ string( pObject->getName().c_str() ), pObject->getObjectID() } ); } );
        VectorUtil::sort( outRow._listChoice, []( const SceneObjectReferenceChoice& lhs, const SceneObjectReferenceChoice& rhs )
        { return lhs._label < rhs._label; } );
    }

    bool SceneObjectReferencePickerState::canReferenceObject( uint64 objectID )
    {
        return SceneObjectReferencePickerStateInternal::findObjectScene( objectID ) != nullptr;
    }

    bool SceneObjectReferencePickerState::makeObjectValueText( const PropertyGridViewModel& model, uint32 rowID, uint64 objectID, string& outValueText )
    {
        using Internal              = SceneObjectReferencePickerStateInternal;
        const PropertyInfo*  pProp  = nullptr;
        Scene*               pScene = Internal::findObjectScene( objectID ); // 참조를 만들면 파일 id 를 새로 줄 수 있다
        SceneObjectReference candidate{};
        const bool           bReferenceMade = pScene != nullptr && Internal::findRowReference( model, rowID, pProp ) != nullptr && SceneObjectReference::makeReference( *pScene, objectID, candidate );
        if ( bReferenceMade == false )
            return false;
        outValueText = Internal::formatValue( candidate, *pProp );
        return true;
    }
} // namespace sw::editor
