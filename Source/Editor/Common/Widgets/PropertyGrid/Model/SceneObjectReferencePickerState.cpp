#include "pch.h"

#include "Editor/Common/Widgets/PropertyGrid/Model/SceneObjectReferencePickerState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/EditorSceneIterationAccess.h"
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
        using Internal = SceneObjectReferencePickerStateInternal;
        outChoices._listScene.clear();
        MutableObjectAddress instance{ nullptr };
        const PropertyInfo*  pProp = nullptr;
        if ( model.findRowValue( rowID, instance, pProp ) == false )
            return false;
        const PropertyInfo&         prop   = *pProp;
        const SceneObjectReference* pValue = prop.getValuePointer<SceneObjectReference>( instance.get() );
        if ( pValue == nullptr )
            return false;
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
        outChoices._preview     = preview.c_str();
        outChoices._currentText = Internal::formatValue( *pValue, prop );
        outChoices._noneText    = Internal::formatValue( SceneObjectReference{}, prop );
        outChoices._bWarn       = state == SceneObjectResolveResult::ObjectMissing ? SW_TRUE : SW_FALSE;
        return true;
    }

    void SceneObjectReferencePickerState::gatherScenes( const PropertyGridViewModel& model, uint32 rowID, SceneObjectReferencePickerState& inoutChoices )
    {
        using Internal = SceneObjectReferencePickerStateInternal;
        inoutChoices._listScene.clear();
        MutableObjectAddress instance{ nullptr };
        const PropertyInfo*  pProp = nullptr;
        if ( model.findRowValue( rowID, instance, pProp ) == false )
            return;
        const PropertyInfo&         prop   = *pProp;
        const SceneObjectReference* pValue = prop.getValuePointer<SceneObjectReference>( instance.get() );
        if ( pValue == nullptr )
            return;
        for ( const unique_ptr<Scene>& scene : editor::getSubsystem<SceneSubsystem>().getLoadedScenes() )
        {
            if ( scene == nullptr || scene->getObjectManager() == nullptr )
                continue;
            inoutChoices._listScene.push_back( SceneObjectReferenceScene{} );
            SceneObjectReferenceScene& sceneRow = inoutChoices._listScene.back();
            const string&              path     = scene->getSourcePath();
            // 경로가 없는 씬(저장한 적 없음)은 참조를 만들 수 없다 — 제목을 비워 두면 그리는 쪽이 이유를 보인다.
            if ( path.empty() )
                continue;
            sceneRow._title = PathText::getFileNamePart( path );
            // 콜백은 오브젝트 맵의 공유 잠금 안이라 이름과 번호만 모으고, 참조는 잠금 밖에서 만든다.
            vector<SceneObjectReferenceChoice> listCollected;
            scene->getObjectManager()->forEachGameObject( editor::EditorSceneIterationAccess::getKey(), [&listCollected]( GameObject* pObject )
            { listCollected.push_back( SceneObjectReferenceChoice{ string( pObject->getName().c_str() ), string(), pObject->getObjectID() } ); } );
            VectorUtil::sort( listCollected, []( const SceneObjectReferenceChoice& lhs, const SceneObjectReferenceChoice& rhs )
            { return lhs._label < rhs._label; } );
            for ( SceneObjectReferenceChoice& choice : listCollected )
            {
                SceneObjectReference candidate{};
                if ( SceneObjectReference::makeReference( *scene, choice._objectID, candidate ) == false )
                    continue;
                choice._valueText = Internal::formatValue( candidate, prop );
                sceneRow._listChoice.push_back( std::move( choice ) );
            }
        }
    }

    bool SceneObjectReferencePickerState::canReferenceObject( uint64 objectID )
    {
        for ( const unique_ptr<Scene>& scene : editor::getSubsystem<SceneSubsystem>().getLoadedScenes() )
        {
            // 경로가 없는 씬(저장한 적 없음)의 오브젝트는 참조를 만들 수 없다(`gatherScenes` 와 같은 판정).
            if ( scene != nullptr && scene->getObjectManager() != nullptr && scene->getSourcePath().empty() == false &&
                 scene->getObjectManager()->findGameObjectByID( objectID ) != nullptr )
                return true;
        }
        return false;
    }

    bool SceneObjectReferencePickerState::makeObjectValueText( const PropertyGridViewModel& model, uint32 rowID, uint64 objectID, string& outValueText )
    {
        using Internal = SceneObjectReferencePickerStateInternal;
        MutableObjectAddress instance{ nullptr };
        const PropertyInfo*  pProp = nullptr;
        if ( model.findRowValue( rowID, instance, pProp ) == false )
            return false;
        for ( const unique_ptr<Scene>& scene : editor::getSubsystem<SceneSubsystem>().getLoadedScenes() )
        {
            if ( scene == nullptr || scene->getObjectManager() == nullptr || scene->getSourcePath().empty() || scene->getObjectManager()->findGameObjectByID( objectID ) == nullptr )
                continue;
            SceneObjectReference candidate{};
            if ( SceneObjectReference::makeReference( *scene, objectID, candidate ) == false )
                return false;
            outValueText = Internal::formatValue( candidate, *pProp );
            return true;
        }
        return false;
    }
} // namespace sw::editor
