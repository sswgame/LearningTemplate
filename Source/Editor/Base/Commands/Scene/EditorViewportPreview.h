/**
 * @file EditorViewportPreview.h
 * @brief 도구 패널 미리보기를 선택 오브젝트·씬에 적용합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    struct FunctionInfo;
    struct TypeInfo;

    class Material;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorViewportPreview
     * @brief Animation / Dialogue / Material 미리보기를 씬 뷰에 반영합니다.
     */
    class EditorViewportPreview
    {
    public:
        /**
         * @brief 대사 미리보기 메서드의 종류입니다 — `FUNCTION( EditorPreview = "DialogueLine" )`, 인자는 ( string graphPath, uint32 speakerID, string text ),
         *        돌려주는 값은 그 화자에 묶인 오브젝트의 `GameObjectHandle` 입니다(그 그래프를 돌리지 않는 컴포넌트는 무효 핸들).
         */
        static constexpr const utf8* kDialogueLinePreview = "DialogueLine";

        /** @brief 선택한 오브젝트와 이 그래프를 쓰는 오브젝트들의 스프라이트 애니메이터에서 노드 이름의 클립을 재생합니다. */
        static void applyAnimationNode( string_view nodeName, string_view graphPath = {} );
        /**
         * @brief 대사 미리보기 메서드(`EditorPreview = "DialogueLine"`)가 있는 컴포넌트마다 그래프 @p graphPath 의 대사를 넣고, 그 화자에 묶인 오브젝트를 선택합니다.
         * @details 컴포넌트는 타입 이름이 아니라 메서드 메타로 찾습니다 — EditorModule 은 GameFramework 를 링크하지 않으므로
         *          어느 모듈의 컴포넌트든 메타만 달면 미리보기를 받습니다. 화자 오브젝트는 그 컴포넌트의 화자 표가 돌려준 핸들이다 — 이름으로 찾지 않는다(묶인 곳이 없으면 고르지 않는다).
         */
        static void applyDialogueLine( string_view graphPath, uint32 speakerID, string_view text );
        /** @brief 선택 메시/스프라이트에 머티리얼을 붙이고 캐시를 갱신합니다. */
        static void applyMaterial( sw::Material* pMaterial, string_view assetPath );
    };
} // namespace sw::editor
