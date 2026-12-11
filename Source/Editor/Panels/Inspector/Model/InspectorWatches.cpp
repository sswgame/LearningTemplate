/**
 * @file InspectorWatches.cpp
 * @brief 인스펙터가 고치는 주 선택 오브젝트의 프로퍼티 · 컴포넌트 감시 값입니다 — `Editor.SelectedProperty*` · `Editor.SelectedCurveKeyCount` · `Editor.SelectedHandle` · `Editor.SelectedSceneReference` · `Editor.SelectedComponentCount`.
 * @details ImGui 없이 선택 오브젝트 · 컴포넌트 · 씬만 읽으므로 인스펙터 Model 에 둔다(MVVM — 모델을 읽는 코드는 Model 쪽, `docs/agents/EditorUI.md`).
 *          감시 값 레지스트리(`Engine/Automation/Watch`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridComponentChoice.h"
#include "Editor/Common/Workspace/EditorDefaultObjectSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Curve/FloatCurve.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneObjectReference.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 주 선택 오브젝트의 `-gv_editorWatchProperty`(`<컴포넌트 타입>.<프로퍼티>`) 값을 읽습니다. 수 · bool · 비트필드 깃발(0/1)을 읽습니다(`PropertyInfo::readObjectNumber`).
         * @details 선택이 없거나 그 컴포넌트나 프로퍼티가 없으면 값을 내지 않는다.
         */
        [[nodiscard]] bool tryGetSelectedProperty( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const bool bEditorActive = isWatchEditorActive( __func__ );
            if ( bEditorActive == false )
                return false;
            GameObject*  pObject         = editor::getMainSceneSelection().getPrimaryObject();
            const string watchedProperty = gv_editorWatchProperty.get();
            const size_t dot             = watchedProperty.find( '.' );
            if ( pObject == nullptr || dot == string::npos )
                return false;
            Component* pComponent = pObject->findComponentByTypeName( hashed_string( watchedProperty.substr( 0, dot ).c_str() ) );
            if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
                return false;
            const PropertyInfo* pProperty = pComponent->getTypeInfo()->findPropertyInHierarchy( hashed_string( watchedProperty.substr( dot + 1 ).c_str() ) );
            if ( pProperty == nullptr )
                return false;
            return pProperty->readObjectNumber( pProperty->resolveValueFacts( editor::getSubsystem<TypeRegistry>() )._builtinIndex, static_cast<const void*>( pComponent ), outValue );
        }

        /**
         * @brief 주 선택 오브젝트의 `-gv_editorWatchProperty` 가 그 컴포넌트 타입의 기본 인스턴스(CDO)와 다르면 1, 같으면 0 입니다. 타입을 가리지 않는다(에셋 칸 · 참조 칸 포함).
         * @details 인스펙터의 되돌리기 단추 · 휠클릭(R10)과 같은 판정(`EditorDefaultObjectSubsystem::isDefaultValue`)이라 끌어 놓기 · 붙여넣기 · 기본값 되돌리기 시나리오가 값 글을 적지 않고 본다.
         */
        [[nodiscard]] bool tryGetSelectedPropertyModified( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const bool bEditorActive = isWatchEditorActive( __func__ );
            if ( bEditorActive == false )
                return false;
            GameObject*  pObject         = editor::getMainSceneSelection().getPrimaryObject();
            const string watchedProperty = gv_editorWatchProperty.get();
            const size_t dot             = watchedProperty.find( '.' );
            if ( pObject == nullptr || dot == string::npos )
                return false;
            Component* pComponent = pObject->findComponentByTypeName( hashed_string( watchedProperty.substr( 0, dot ).c_str() ) );
            if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
                return false;
            const TypeInfo&     type      = *pComponent->getTypeInfo();
            const PropertyInfo* pProperty = type.findPropertyInHierarchy( hashed_string( watchedProperty.substr( dot + 1 ).c_str() ) );
            const Component*    pDefault  = editor::getSubsystem<EditorDefaultObjectSubsystem>().findDefault( type );
            if ( pProperty == nullptr || pDefault == nullptr )
                return false;
            outValue = EditorDefaultObjectSubsystem::isDefaultValue( *pProperty, ObjectAddress{ pComponent }, ObjectAddress{ pDefault } ) ? 0.0 : 1.0;
            return true;
        }

        /** @brief 선택한 오브젝트 모두의 `-gv_editorWatchProperty` 값의 합입니다. 다중 편집이 모든 오브젝트에 적용되었는지 확인하는 데 씁니다. 읽는 형식은 `Editor.SelectedProperty` 와 같습니다. */
        [[nodiscard]] bool tryGetSelectedPropertySum( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const bool   bEditorActive   = isWatchEditorActive( __func__ );
            const string watchedProperty = gv_editorWatchProperty.get();
            const size_t dot             = watchedProperty.find( '.' );
            if ( bEditorActive == false || dot == string::npos )
                return false;
            vector<GameObject*> listSelected;
            editor::getMainSceneSelection().getSelectedObjects( listSelected );
            const hashed_string typeName( watchedProperty.substr( 0, dot ).c_str() );
            const hashed_string propertyName( watchedProperty.substr( dot + 1 ).c_str() );
            const TypeRegistry& registry = editor::getSubsystem<TypeRegistry>();
            float64             sum{ 0.0 };
            for ( GameObject* pObject : listSelected )
            {
                Component* pComponent = pObject->findComponentByTypeName( typeName );
                if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
                    return false;
                const PropertyInfo* pProperty = pComponent->getTypeInfo()->findPropertyInHierarchy( propertyName );
                float64             value     = 0.0;
                if ( pProperty == nullptr || pProperty->readObjectNumber( pProperty->resolveValueFacts( registry )._builtinIndex, static_cast<const void*>( pComponent ), value ) == false )
                    return false;
                sum += value;
            }
            outValue = sum;
            return listSelected.empty() == false;
        }

        /** @brief 주 선택의 `-gv_editorWatchProperty` 커브(`FloatCurve`)의 키 수입니다. 커브가 아니면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetSelectedCurveKeyCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const bool   bEditorActive   = isWatchEditorActive( __func__ );
            const string watchedProperty = gv_editorWatchProperty.get();
            const size_t dot             = watchedProperty.find( '.' );
            if ( bEditorActive == false || dot == string::npos )
                return false;
            GameObject* pObject = editor::getMainSceneSelection().getPrimaryObject();
            if ( pObject == nullptr )
                return false;
            Component* pComponent = pObject->findComponentByTypeName( hashed_string( watchedProperty.substr( 0, dot ).c_str() ) );
            if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
                return false;
            const PropertyInfo* pProperty = pComponent->getTypeInfo()->findPropertyInHierarchy( hashed_string( watchedProperty.substr( dot + 1 ).c_str() ) );
            if ( pProperty == nullptr || pProperty->_typeName != hashed_string( "FloatCurve" ) )
                return false;
            outValue = static_cast<float64>( pProperty->getValuePointer<FloatCurve>( pComponent )->_listKey.size() );
            return true;
        }

        /** @brief 주 선택 오브젝트의 컴포넌트 수입니다. */
        [[nodiscard]] bool tryGetSelectedComponentCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const bool  bEditorActive = isWatchEditorActive( __func__ );
            GameObject* pObject       = bEditorActive ? editor::getMainSceneSelection().getPrimaryObject() : nullptr;
            if ( pObject == nullptr )
                return false;
            outValue = static_cast<float64>( pObject->getComponentCount() );
            return true;
        }

        /**
         * @brief 주 선택 오브젝트의 `-gv_editorWatchProperty`(`<컴포넌트 타입>.<프로퍼티>`) 컴포넌트 핸들이 가리키는 컴포넌트를 선택기와 같은 글(`<오브젝트> / <키>`)로 읽습니다.
         * @details 비어 있으면 `(none)` 입니다. 선택 · 컴포넌트 · 프로퍼티가 없거나 핸들 프로퍼티가 아니면 값을 내지 않는다.
         */
        [[nodiscard]] bool tryGetSelectedHandle( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
        {
            GameObject*  pObject         = editor::getMainSceneSelection().getPrimaryObject();
            const string watchedProperty = gv_editorWatchProperty.get();
            const size_t dot             = watchedProperty.find( '.' );
            const bool   bNoObject       = pObject == nullptr || pObject->getMutableManager() == nullptr;
            if ( bNoObject || dot == string::npos )
                return false;
            Component* pComponent = pObject->findComponentByTypeName( hashed_string( watchedProperty.substr( 0, dot ).c_str() ) );
            if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
                return false;
            const PropertyInfo* pProperty = pComponent->getTypeInfo()->findPropertyInHierarchy( hashed_string( watchedProperty.substr( dot + 1 ).c_str() ) );
            if ( pProperty == nullptr || pProperty->_handleTargetTypeName.empty() )
                return false;
            const ComponentHandle* pHandle = pProperty->getValuePointer<ComponentHandle>( pComponent );
            if ( pHandle == nullptr )
                return false;
            const Component* pTarget = pHandle->isValid() ? pObject->getMutableManager()->resolveComponent( *pHandle ) : nullptr;
            outValue.setText( pTarget != nullptr ? PropertyGridComponentChoice::makeLabel( *pTarget ) : string{ "(none)" } );
            return true;
        }

        /**
         * @brief 주 선택 오브젝트의 `-gv_editorWatchProperty`(`<컴포넌트 타입>.<프로퍼티>`) 씬 오브젝트 참조가 가리키는 오브젝트를 `<씬 파일> / <오브젝트 이름>` 으로 읽습니다.
         * @details 비어 있으면 `(none)`, 대상 씬이 올라와 있지 않으면 `(scene not loaded)`, 씬은 있는데 오브젝트가 없으면 `(missing)` 입니다.
         *          선택 · 컴포넌트 · 프로퍼티가 없거나 참조 프로퍼티가 아니면 값을 내지 않는다.
         */
        [[nodiscard]] bool tryGetSelectedSceneReference( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
        {
            GameObject*  pObject         = editor::getMainSceneSelection().getPrimaryObject();
            const string watchedProperty = gv_editorWatchProperty.get();
            const size_t dot             = watchedProperty.find( '.' );
            if ( pObject == nullptr || dot == string::npos )
                return false;
            Component* pComponent = pObject->findComponentByTypeName( hashed_string( watchedProperty.substr( 0, dot ).c_str() ) );
            if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
                return false;
            const PropertyInfo* pProperty = pComponent->getTypeInfo()->findPropertyInHierarchy( hashed_string( watchedProperty.substr( dot + 1 ).c_str() ) );
            if ( pProperty == nullptr || SceneObjectReference::isReferenceTypeName( pProperty->_typeName ) == false )
                return false;
            const SceneObjectReference* pReference    = pProperty->getValuePointer<SceneObjectReference>( pComponent );
            const SceneSubsystem*       pSceneManager = editor::findSubsystem<SceneSubsystem>();
            if ( pSceneManager == nullptr ) // 필수 서비스: 없으면 버그
            {
                SW_LOG_ERROR_ID( "InspectorWatches.SceneReferenceWatchSceneManager", "[Scenario] scene reference watch: SceneSubsystem is missing" );
                return false;
            }
            if ( pReference == nullptr )
                return false; // 프로퍼티 값 포인터가 없으면 값이 없다
            uint64                         objectID{ 0 };
            const SceneObjectResolveResult state = SceneObjectReference::resolve( *pSceneManager, *pReference, objectID );
            switch ( state )
            {
                case SceneObjectResolveResult::Unset:
                {
                    outValue.setText( "(none)" );
                    return true;
                }
                case SceneObjectResolveResult::SceneNotLoaded:
                {
                    outValue.setText( "(scene not loaded)" );
                    return true;
                }
                case SceneObjectResolveResult::ObjectMissing:
                {
                    outValue.setText( "(missing)" );
                    return true;
                }
                case SceneObjectResolveResult::ObjectNotLoaded:
                {
                    outValue.setText( "(not loaded)" );
                    return true;
                }
                case SceneObjectResolveResult::Resolved:
                {
                    break;
                }
            }
            for ( const unique_ptr<Scene>& scene : pSceneManager->getLoadedScenes() )
            {
                if ( scene == nullptr || scene->getObjectManager() == nullptr )
                    continue;
                if ( pReference->isTargetScene( *scene ) == false )
                    continue;
                const GameObject* pTarget = scene->getObjectManager()->findGameObjectByID( objectID );
                if ( pTarget == nullptr )
                    break;
                string text{ PathText::getFileNamePart( pReference->_targetScene.path() ) };
                text += " / ";
                text += pTarget->getName().c_str();
                outValue.setText( text );
                return true;
            }
            outValue.setText( "(missing)" );
            return true;
        }
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( editorSelectedHandle, "Editor.SelectedHandle",
                               "Component the typed handle property named by gv_editorWatchProperty points at, as '<object> / <key>' ('(none)' when empty)",
                               &tryGetSelectedHandle, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorSelectedSceneReference, "Editor.SelectedSceneReference",
                               "Object the scene object reference property named by gv_editorWatchProperty points at, as '<scene file> / <object>' ('(none)' when empty)",
                               &tryGetSelectedSceneReference, false, false, Simulation );
    SW_AUTOMATION_WATCH( editorSelectedProperty, "Editor.SelectedProperty",
                         "Numeric value of gv_editorWatchProperty (<ComponentType>.<property>) on the primary selection", &tryGetSelectedProperty, Simulation );
    SW_AUTOMATION_WATCH( editorSelectedPropertyModified, "Editor.SelectedPropertyModified",
                         "1 when gv_editorWatchProperty (<ComponentType>.<property>) on the primary selection differs from the component default, 0 when it matches",
                         &tryGetSelectedPropertyModified, Simulation );
    SW_AUTOMATION_WATCH( editorSelectedPropertySum, "Editor.SelectedPropertySum",
                         "Sum of gv_editorWatchProperty (<ComponentType>.<property>) over every selected object", &tryGetSelectedPropertySum, Simulation );
    SW_AUTOMATION_WATCH( editorSelectedCurveKeyCount, "Editor.SelectedCurveKeyCount",
                         "Keys of the FloatCurve gv_editorWatchProperty (<ComponentType>.<property>) on the primary selection",
                         &tryGetSelectedCurveKeyCount, Simulation );
    SW_AUTOMATION_WATCH( editorSelectedComponentCount, "Editor.SelectedComponentCount", "Components on the primary selection",
                         &tryGetSelectedComponentCount, Simulation );
} // namespace sw::editor
