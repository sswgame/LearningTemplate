/**
 * @file EditorSelfTestWatches.cpp
 * @brief 입력 흉내 진입점(`EditorClick` · `EditorDrag` …)로 만든 결과를 시나리오가 읽을 에디터 감시 값 몇 개입니다(열거형 프로퍼티 값, 오브젝트의 부모 깊이, 저장하지 않은 문서 수). 그리고 자체 테스트 통과 수(`Editor.TestRunnerPassCount`).
 * @details 값을 고르는 쪽(인스펙터 콤보, Hierarchy 끌어 놓기, 문서 패널 저장)이 바뀐 결과가 화면이 아니라 데이터에서 읽히게 한다. 대상은 `gv_editorWatchProperty` · `gv_editorWatchObject`
 *          (`EditorWatchState.h` 가 선언하는 시나리오용 전역 변수)가 정한다.
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Automation/EditorSelfTest.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        struct EditorSelfTestWatchesInternal
        {
            /**
             * @brief 주 선택 오브젝트의 `gv_editorWatchProperty`(`<컴포넌트 타입>.<프로퍼티>`)가 열거형이면 그 값(열거자의 수)입니다.
             * @details `Editor.SelectedProperty` 는 숫자 프로퍼티만 읽는다. 열거형은 크기와 부호가 제각각이라(`EnumInfo::_size`) 열거형 정보로 읽는다.
             */
            [[nodiscard]] static bool tryGetSelectedEnumValue( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const bool    bEditorActive      = editor::isEditorShellActive();
                TypeRegistry& registry           = editor::getSubsystem<TypeRegistry>();
                const string  watchedProperty    = gv_editorWatchProperty.get();
                const size_t  dot                = watchedProperty.find( '.' );
                const bool    bInvalidWatchSetup = bEditorActive == false || dot == string::npos;
                if ( bInvalidWatchSetup )
                    return false;
                GameObject* pObject = editor::getMainSceneSelection().getPrimaryObject();
                if ( pObject == nullptr )
                    return false;
                Component* pComponent = pObject->findComponentByTypeName( hashed_string( watchedProperty.substr( 0, dot ).c_str() ) );
                if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
                    return false;
                const PropertyInfo* pProperty = pComponent->getTypeInfo()->findPropertyInHierarchy( hashed_string( watchedProperty.substr( dot + 1 ).c_str() ) );
                if ( pProperty == nullptr )
                    return false;
                const EnumInfo* pEnum = registry.findEnum( pProperty->_typeName );
                if ( pEnum == nullptr )
                    return false;
                const void* pMemory = pProperty->getValuePointer<void>( pComponent );
                if ( pMemory == nullptr )
                    return false;
                outValue = static_cast<float64>( pEnum->readValueFromMemory( pMemory ) );
                return true;
            }

            /** @brief `gv_editorWatchObject` 오브젝트가 부모 몇 겹 아래 있는지입니다(루트 0). 그 이름의 오브젝트가 없으면 값을 내지 않습니다 — Hierarchy 끌어 놓기가 다시 부모를 정했는지 본다. */
            [[nodiscard]] static bool tryGetObjectDepth( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const GameObjectManager* pManager = editor::getActiveObjectManager();
                const GameObject*        pObject  = pManager != nullptr ? pManager->findGameObjectByName( hashed_string( gv_editorWatchObject.get().c_str() ) ) : nullptr;
                if ( pObject == nullptr )
                    return false;
                uint32 depth = 0;
                for ( const GameObject* pParent = pObject->getParent(); pParent != nullptr; pParent = pParent->getParent() )
                {
                    ++depth;
                }
                outValue = static_cast<float64>( depth );
                return true;
            }

            /** @brief `gv_editorWatchPanel` 패널의 내용 영역 폭이 숫자 "0" 몇 칸인지입니다(`EditorPanel::getContentColumnCount`). 값을 내지 않는 조건은 줄 수 감시 값과 같습니다. */
            [[nodiscard]] static bool tryGetPanelContentColumns( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const bool bEditorActive = editor::isEditorShellActive();
                if ( bEditorActive == false )
                    return false;
                const EditorPanel* pPanel = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( gv_editorWatchPanel.get() );
                if ( pPanel == nullptr || pPanel->hasDrawnContent() == false )
                    return false;
                outValue = static_cast<float64>( pPanel->getContentColumnCount() );
                return true;
            }

            /**
             * @brief `gv_editorWatchPanel` 패널이 마지막 그리기에서 내용 영역에 글자 줄을 몇 줄 담았는지입니다(`EditorPanel::getContentLineCount`).
             * @details 패널이 없거나 한 번도 그려지지 않았으면(접힘 · 가려진 탭) 값을 내지 않는다 — 0 줄로 읽혀 "너무 작다" 와 섞이지 않게 한다.
             */
            [[nodiscard]] static bool tryGetPanelContentLines( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const bool bEditorActive = editor::isEditorShellActive();
                if ( bEditorActive == false )
                    return false;
                const EditorPanel* pPanel = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( gv_editorWatchPanel.get() );
                if ( pPanel == nullptr || pPanel->hasDrawnContent() == false )
                    return false;
                outValue = static_cast<float64>( pPanel->getContentLineCount() );
                return true;
            }

            /** @brief 저장하지 않은 편집이 있는 문서 패널 수입니다(`EditorPanelRegistrySubsystem::countDirtyDocuments`). 저장 명령이 패널까지 닿았는지는 이 수가 줄어드는 것으로 본다. */
            [[nodiscard]] static bool tryGetDirtyDocumentCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const bool bEditorActive = editor::isEditorShellActive();
                if ( bEditorActive == false )
                    return false;
                outValue = static_cast<float64>( editor::getSubsystem<EditorPanelRegistrySubsystem>().countDirtyDocuments() );
                return true;
            }

            /** @brief 마지막(또는 현재) 자체 테스트 실행에서 통과한 테스트 수입니다. Test Runner 창과 명령줄 실행 모두 해당합니다. */
            [[nodiscard]] static bool tryGetTestRunnerPassCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                uint32 passedCount{ 0 };
                for ( const EditorSelfTestResult& result : EditorSelfTestRunner::getResults() )
                {
                    if ( result._bPassed )
                        ++passedCount;
                }
                outValue = static_cast<float64>( passedCount );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorSelectedEnumValue, "Editor.SelectedEnumValue",
                         "Enumerator value of gv_editorWatchProperty (<ComponentType>.<property>, an enum) on the primary selection", &EditorSelfTestWatchesInternal::tryGetSelectedEnumValue, Simulation );
    SW_AUTOMATION_WATCH( editorObjectDepth, "Editor.ObjectDepth", "Parent levels above the object named by gv_editorWatchObject (0 = a root)", &EditorSelfTestWatchesInternal::tryGetObjectDepth, Simulation );
    SW_AUTOMATION_WATCH( editorPanelContentLines, "Editor.PanelContentLines",
                         "Text lines (content height / text line height) the panel named by gv_editorWatchPanel fit in its content area in the last draw",
                         &EditorSelfTestWatchesInternal::tryGetPanelContentLines, Simulation );
    SW_AUTOMATION_WATCH( editorPanelContentColumns, "Editor.PanelContentColumns",
                         "Digit widths (content width / width of '0') the panel named by gv_editorWatchPanel fit in its content area in the last draw",
                         &EditorSelfTestWatchesInternal::tryGetPanelContentColumns, Simulation );
    SW_AUTOMATION_WATCH( editorDirtyDocumentCount, "Editor.DirtyDocumentCount", "Document panels that hold edits not yet saved", &EditorSelfTestWatchesInternal::tryGetDirtyDocumentCount, Simulation );
    SW_AUTOMATION_WATCH( editorTestRunnerPassCount, "Editor.TestRunnerPassCount", "Editor self tests that passed in the last (or current) self test run",
                         &EditorSelfTestWatchesInternal::tryGetTestRunnerPassCount, Simulation );
} // namespace sw::editor
