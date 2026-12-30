#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/GameObjectReferencePickerState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"

#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/GameObjectReference.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct GameObjectReferencePickerStateInternal
        {
            static string formatValue( const GameObjectReference& value, const PropertyInfo& prop )
            {
                // 참조는 값 자체라 값 주소 쪽 변환으로 쓴다(객체 주소 쪽은 오프셋을 한 번 더 더한다).
                return ValueSerializer::formatValueText( ValueAddress{ &value }, prop._typeName, SerializeContext::getDefault( SerializePurpose::Authoring ) );
            }

            /** @brief 참조가 가리키는 로드된 씬입니다. 없으면 nullptr 입니다. */
            static const Scene* findTargetScene( const SceneSubsystem& sceneManager, const GameObjectReference& value )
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
                for ( const unique_ptr<Scene>& scene : editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getLoadedScenes() )
                {
                    const bool bSceneHasObject = scene != nullptr && canReferenceInto( *scene ) && scene->getObjectManager()->findGameObjectByID( objectID ) != nullptr;
                    if ( bSceneHasObject )
                        return scene.get();
                }
                return nullptr;
            }

            /** @brief 행 @p rowID 의 참조 값과 그 프로퍼티(@p pOutProp)입니다. 행이 없거나 참조 칸이 아니면 nullptr 입니다. */
            static const GameObjectReference* findRowReference( const PropertyGridViewModel& model, uint32 rowID, const PropertyInfo*& pOutProp )
            {
                MutableObjectAddress instance{ nullptr };
                if ( model.tryGetRowValue( rowID, instance, pOutProp ) == false )
                    return nullptr;
                return pOutProp->getValuePointer<GameObjectReference>( instance.get() );
            }
        };
    } // namespace

    GameObjectReferencePickerState::GameObjectReferencePickerState()
        : _preview{}
        , _currentText{}
        , _noneText{}
        , _listScene{}
        , _bWarn{ SW_FALSE }
    {
    }

    bool GameObjectReferencePickerState::gatherPreview( const PropertyGridViewModel& model, uint32 rowID, GameObjectReferencePickerState& outChoices )
    {
        using Internal                    = GameObjectReferencePickerStateInternal;
        const PropertyInfo*        pProp  = nullptr;
        const GameObjectReference* pValue = Internal::findRowReference( model, rowID, pProp );
        if ( pValue == nullptr )
            return false;
        const SceneSubsystem& sceneManager = editor::EditorSubsystem::getSubsystem<SceneSubsystem>();

        uint64                                  resolvedID{ 0 };
        const GameObjectResolveResult           state = GameObjectReference::resolve( sceneManager, *pValue, resolvedID );
        fixed_string<constant::buffer::kMax512> preview;
        switch ( state )
        {
            case GameObjectResolveResult::Unset:
            {
                formatstring( preview, "(none)" );
                break;
            }
            case GameObjectResolveResult::SceneNotLoaded:
            {
                formatstring( preview, "(scene not loaded) %# #%#", pValue->_targetScene.path(), pValue->_fileID );
                break;
            }
            case GameObjectResolveResult::ObjectMissing:
            {
                formatstring( preview, "(missing) %# #%#", pValue->_targetScene.path(), pValue->_fileID );
                break;
            }
            case GameObjectResolveResult::ObjectNotLoaded:
            {
                formatstring( preview, "(not loaded) %# #%#", pValue->_targetScene.path(), pValue->_fileID );
                break;
            }
            case GameObjectResolveResult::Resolved:
            {
                const GameObject* pObject = editor::EditorSceneUtil::findObjectInScene( Internal::findTargetScene( sceneManager, *pValue ), resolvedID );
                formatstring( preview, "%# / %#", PathUtil::getFileNamePart( pValue->_targetScene.path() ), pObject != nullptr ? pObject->getName().c_str() : "?" );
                break;
            }
        }
        outChoices._preview = preview.c_str();
        outChoices._bWarn   = state == GameObjectResolveResult::ObjectMissing ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool GameObjectReferencePickerState::gatherValueTexts( const PropertyGridViewModel& model, uint32 rowID, GameObjectReferencePickerState& outChoices )
    {
        using Internal                    = GameObjectReferencePickerStateInternal;
        const PropertyInfo*        pProp  = nullptr;
        const GameObjectReference* pValue = Internal::findRowReference( model, rowID, pProp );
        if ( pValue == nullptr )
            return false;
        outChoices._currentText = Internal::formatValue( *pValue, *pProp );
        outChoices._noneText    = Internal::formatValue( GameObjectReference{}, *pProp );
        return true;
    }

    void GameObjectReferencePickerState::gatherScenes( const PropertyGridViewModel& model, uint32 rowID, GameObjectReferencePickerState& inoutChoices )
    {
        inoutChoices._listScene.clear();
        const PropertyInfo*        pProp  = nullptr;
        const GameObjectReference* pValue = GameObjectReferencePickerStateInternal::findRowReference( model, rowID, pProp );
        if ( pValue == nullptr )
            return;
        for ( const unique_ptr<Scene>& scene : editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getLoadedScenes() )
        {
            if ( scene == nullptr || scene->getObjectManager() == nullptr )
                continue;
            inoutChoices._listScene.push_back( GameObjectReferenceScene{} );
            collectSceneChoices( *scene, *pValue, inoutChoices._listScene.back() );
        }
    }

    void GameObjectReferencePickerState::collectSceneChoices( const Scene& scene, const GameObjectReference& current, GameObjectReferenceScene& outRow )
    {
        outRow = GameObjectReferenceScene{};
        // 경로가 없는 씬(저장한 적 없음)은 참조를 만들 수 없다 — 제목을 비워 두면 그리는 쪽이 이유를 보인다.
        if ( GameObjectReferencePickerStateInternal::canReferenceInto( scene ) == false )
            return;
        outRow._title = PathUtil::getFileNamePart( scene.getSourcePath() );
        uint64 currentID{ 0 };
        if ( GameObjectReference::resolveInScene( scene, current, currentID ) == GameObjectResolveResult::Resolved )
            outRow._currentObjectID = currentID;
        scene.getObjectManager()->forEachGameObject( DevSceneIterationAccess::getKey(), [&outRow]( GameObject* pObject )
        { outRow._listChoice.push_back( GameObjectReferenceScene::Choice{ string( pObject->getName().c_str() ), pObject->getObjectID() } ); } );
        VectorUtil::sort( outRow._listChoice, []( const GameObjectReferenceScene::Choice& lhs, const GameObjectReferenceScene::Choice& rhs )
        { return lhs._label < rhs._label; } );
    }

    bool GameObjectReferencePickerState::canReferenceObject( uint64 objectID )
    {
        return GameObjectReferencePickerStateInternal::findObjectScene( objectID ) != nullptr;
    }

    bool GameObjectReferencePickerState::tryMakeObjectValueText( const PropertyGridViewModel& model, uint32 rowID, uint64 objectID, string& outValueText )
    {
        using Internal             = GameObjectReferencePickerStateInternal;
        const PropertyInfo* pProp  = nullptr;
        Scene*              pScene = Internal::findObjectScene( objectID ); // 참조를 만들면 파일 id 를 새로 줄 수 있다
        GameObjectReference candidate{};
        const bool          bReferenceMade = pScene != nullptr && Internal::findRowReference( model, rowID, pProp ) != nullptr && GameObjectReference::tryMakeReference( *pScene, objectID, candidate );
        if ( bReferenceMade == false )
            return false;
        outValueText = Internal::formatValue( candidate, *pProp );
        return true;
    }
} // namespace sw::editor
