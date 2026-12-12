/**
 * @file EditorSceneObjectCommands.h
 * @brief 씬 오브젝트 · 컴포넌트를 대상으로 받는 명령(만들기 · 복제 · 복사 · 붙여 넣기 · 지우기 · 부모 바꾸기 · 형제 순서)의 대상 풀기입니다.
 * @details 명령 등록 줄은 `EditorSceneObjectCommands.cpp` 에 있다 — 계층 창 · 씬 뷰 맥락 메뉴 · 단축키가 같은 명령을 부른다(`docs/agents/EditorUI.md` R4 · R5).
 *          대상(`EditorCommandTarget`)에 선택 스냅숏이 있으면 그것, 없으면(메뉴바 · 단축키) 메인 씬의 지금 선택이 대상이다. ImGui 를 쓰지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Editor/Common/Commands/Scene/EditorSiblingOrder.h"
#include "Editor/Common/EditorExports.h"

namespace sw::editor
{
    struct EditorCommandTarget;
} // namespace sw::editor

namespace sw
{
    class Component;
    class GameObject;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct EditorSceneObjectCommands
     * @brief 씬 오브젝트 명령의 대상을 메인 씬의 오브젝트로 바꿉니다.
     */
    struct SW_EDITOR_API EditorSceneObjectCommands
    {
        /** @brief 대상의 선택 스냅숏(없으면 메인 선택)을 메인 씬 오브젝트로 @p outListObject 에 담습니다. 사라진 id 는 건너뜁니다. */
        static void collectTargetObjects( const EditorCommandTarget& target, vector<GameObject*>& outListObject );
        /** @brief 누른 항목(없으면 주 선택)의 오브젝트입니다. 없으면 nullptr 입니다. */
        static GameObject* findTargetObject( const EditorCommandTarget& target );
        /** @brief 계층 창이 보이지 않는 에디터 카메라 오브젝트입니다. 형제 번호를 다시 매길 때 뺀다. 없으면 nullptr 입니다. */
        static const GameObject* findEditorCameraObject();
        /**
         * @brief 대상 오브젝트(누른 항목, 없으면 주 선택)를 형제 사이에서 한 단계 옮깁니다. 끝이면 아무것도 하지 않습니다.
         * @details 맥락 메뉴(`scene.object.moveUp` · `Down`)와 계층 창 단축키(`scene.moveSiblingUp` · `Down`, 빈 대상)가 이 한 곳을 지난다.
         */
        static void moveTargetStep( const EditorCommandTarget& target, StepDirection direction );
        /** @brief 컴포넌트 대상(누른 항목의 컴포넌트 id)의 컴포넌트와 주인입니다. 메인 씬 다음에 포커스 씬(미리보기 창)을 봅니다. 없으면 nullptr 입니다. */
        static Component* findTargetComponent( const EditorCommandTarget& target, GameObject*& pOutOwner );
        /**
         * @brief 컴포넌트를 지웁니다. 정지 상태면 되돌리기 기록과 dirty 를 남기고, 플레이 중이면 사본에서 바로 지웁니다(Stop 이 되돌린다).
         * @details 컴포넌트 메뉴의 Remove 와 인스펙터 카드의 닫기 단추가 이 한 곳을 지난다.
         */
        static void removeComponent( GameObject* pOwner, Component* pComponent );
        /** @brief 대상 오브젝트가 하나 이상이면 true 입니다(복제 · 복사 · 지우기의 켜짐). */
        static bool hasTargetObjects( const EditorCommandTarget& target );
    };
} // namespace sw::editor
