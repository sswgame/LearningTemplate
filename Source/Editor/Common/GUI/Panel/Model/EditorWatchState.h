/**
 * @file EditorWatchState.h
 * @brief 에디터 감시 값(`Editor.*`)이 각 패널 · 기능 폴더의 `*Watches.cpp` 로 흩어져 있어, 그 감시 값들이 함께 쓰는 시나리오용 전역 변수와 읽기 보조 함수를 한 곳에 선언합니다.
 * @details 변수는 시나리오가 `<Variable>` 로 정하는 감시 값 대상(오브젝트 이름 · 패널 id …)입니다. 정의는 `EditorWatchState.cpp` 에 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Engine/Data/Content/GlobalAssetPath.h"

namespace sw
{
    struct float3;
    struct PropertyInfo;

    class Component;
    class GameObject;
} // namespace sw

namespace sw::editor
{
    class EditorPanel;
    class EditorPanelCollectionSubsystem;

    /** @brief 감시 값 `Editor.VisualizerOn` 이 볼 뷰포트 시각화 id 입니다. */
    SW_EXTERN_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchVisualizer );
    /** @brief 감시 값 `Editor.PanelOpen` · `Editor.PanelDirty` 가 볼 패널 id 입니다. */
    SW_EXTERN_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchPanel );
    /** @brief 오브젝트 이름을 받는 감시 값(`Editor.HierarchyRowIcon` · `Editor.BillboardIcon` · `Editor.ObjectActive` …)이 볼 오브젝트 이름입니다. */
    SW_EXTERN_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchObject );
    /** @brief 감시 값 `Editor.Overlay*` 가 볼 씬 뷰 오버레이 바 id 입니다(view · transform · display · tools). */
    SW_EXTERN_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchOverlay );
    /** @brief 감시 값 `Editor.SelectedProperty` 계열이 볼 `<컴포넌트 타입>.<프로퍼티>` 입니다. */
    SW_EXTERN_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchProperty );
    /** @brief 에셋을 받는 감시 값(`Editor.ReferenceCount` · 미리보기 창의 `…DocumentIsWatchAsset`)이 볼 에셋입니다(`guid:` 참조나 에셋 id). */
    SW_EXTERN_TEST_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_editorWatchAsset );
    /** @brief `gv_editorWatchAsset` 의 지금 경로입니다(빈 변수는 빈 글). `guid:` 를 풀지 못하면 값마다 한 번 오류를 남기고 없음입니다 — 감시 값은 값을 내지 않는다(0 을 기대하는 단계가 통과하지 않게). */
    [[nodiscard]] SW_EDITOR_API optional<string> findWatchedAssetPath();

    /**
     * @brief 감시 값이 패널을 찾을 패널 관리자입니다. 에디터 범위에 없으면(에디터를 켜지 않은 실행) nullptr 이고 감시 값은 값을 내지 않는다. 패널 View 의 감시 값이 작업 공간 헤더를 보지 않게 한다.
     * @details 패널 감시 매크로(`EditorPanelWatch.h`)도 이 길로 찾는다. 게임 플러그인의 에디터 패널도 그 매크로를 쓰므로 내보낸다.
     */
    [[nodiscard]] SW_EDITOR_API EditorPanelCollectionSubsystem* findWatchPanelManager();
    /** @brief `gv_editorWatchPanel` id 의 패널입니다. 에디터 범위에 없거나 그 id 의 패널이 없으면 nullptr 입니다. */
    [[nodiscard]] const EditorPanel* findWatchedPanel();
    /** @brief 메인 씬에서 고른 첫 오브젝트입니다. 고른 것이 없거나 에디터 범위에 없으면 nullptr 입니다. */
    [[nodiscard]] GameObject* findPrimarySelectedObject();

    /** @brief 활성 씬에서 `gv_editorWatchObject` 이름의 오브젝트를 찾습니다. 없으면 nullptr 입니다. */
    [[nodiscard]] const GameObject* findWatchedObject();
    /** @brief `findWatchedObject` 의 주 씬 컴포넌트 로컬 위치를 @p outPosition 에 담습니다. 오브젝트나 씬 컴포넌트가 없으면 false 입니다 — 패널 View 의 감시 값이 오브젝트 헤더를 보지 않게 한다. */
    [[nodiscard]] bool tryGetWatchedObjectLocalPosition( float3& outPosition );
    /** @brief `findWatchedObject` 의 오브젝트 id 입니다. 없으면 0 입니다. */
    [[nodiscard]] uint64 findWatchedObjectID();
    /**
     * @brief @p pObject 에서 `gv_editorWatchProperty`(`<컴포넌트 타입>.<프로퍼티>`)의 컴포넌트와 프로퍼티를 찾습니다.
     * @return 오브젝트가 없거나 이름에 점이 없거나 컴포넌트 · 반사 형식 · 프로퍼티가 없으면 false 이고, 그때 출력은 쓰지 않습니다.
     */
    [[nodiscard]] bool tryGetWatchedProperty( GameObject* pObject, Component*& outComponent, const PropertyInfo*& outProperty );
    /** @brief 메인 씬에서 고른 첫 오브젝트의 주 씬 컴포넌트 로컬 회전(오일러, 라디안)을 @p outRotation 에 담습니다. 고른 것이 없으면 false 입니다. */
    [[nodiscard]] bool tryGetSelectedObjectLocalRotation( float3& outRotation );
    /**
     * @brief 편집 중인 씬의 내용 해시(감시 값 `Editor.SceneHash`)를 @p outHash 에 담습니다. 편집 중인 씬이 없으면 false 입니다.
     * @details 정의는 `EditorWorkspaceWatches.cpp` 다. 되돌리기 전수 검사(`editor.undoCoverage`)가 같은 해시로 명령 전후를 맞댄다.
     */
    [[nodiscard]] bool computeEditedSceneHash( uint64& outHash );
} // namespace sw::editor
