/**
 * @file GameObjectReferencePickerState.h
 * @brief `GameObjectReference` 프로퍼티 선택기(그리기 확장 `GameObjectReferencePropertyDrawer`)가 그리는 값입니다 — 지금 값의 미리보기와, 올라와 있는 씬마다 고를 수 있는 오브젝트 줄.
 *        ImGui 를 모릅니다(`docs/agents/EditorUI.md` MVVM 절). 씬 매니저 · 씬 오브젝트를 읽는 일은 여기서 하고, 그리기 확장은 값 글만 받아 `PropertyGridViewModel::setPropertyText` 로 쓴다.
 * @details 값은 (씬 경로, 파일 id) 다. 파일 id 를 주는 일(`GameObjectReference::makeReference` — 다음 저장이 그 id 를 쓴다)은 씬을 바꾸므로
 *          고른 · 놓은 오브젝트 하나에만 한다(`tryMakeObjectValueText`). 줄은 이름과 런타임 id 만 모은다.
 *          저장한 적 없는 씬(경로 없음)의 오브젝트는 참조를 만들 수 없어 씬 줄만 남는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Scene;
    struct GameObjectReference;
} // namespace sw

namespace sw::editor
{
    class PropertyGridViewModel;

    /**
     * @struct GameObjectReferencePickerState
     * @brief 선택기 하나가 그리는 값 전부입니다. 그리기 확장이 멤버로 들어 벡터의 저장 공간을 다시 쓴다.
     */
    REFLECT( DevReflect )
    struct GameObjectReferencePickerState
    {
        REFLECT_BODY( DevReflect );
        /** @brief 올라와 있는 씬 하나의 줄입니다. */
        struct GameObjectReferenceScene
        {
            /** @brief 고를 수 있는 오브젝트 한 줄입니다. */
            struct Choice
            {
                string _label;         ///< 오브젝트 이름
                uint64 _objectID{ 0 }; ///< 런타임 id — 고르면 이 오브젝트의 값 글을 그때 만든다(`tryMakeObjectValueText`). 줄 id(ImGui)이기도 하다
            };

            string         _title;                ///< 씬 파일 이름. 비어 있으면 저장한 적 없는 씬이라 참조를 만들 수 없다(줄도 없다)
            vector<Choice> _listChoice;           ///< 이름 순
            uint64         _currentObjectID{ 0 }; ///< 지금 값이 이 씬에서 가리키는 오브젝트(없으면 0) — 그 줄을 고른 줄로 보인다
        };

        string                           _preview;     ///< 미리보기 글: `<씬 파일> / <오브젝트>` · `(scene not loaded) …` · `(missing) …` · `(none)`
        string                           _currentText; ///< 지금 값의 값 글(`gatherValueTexts` 뒤에만 유효) — 줄의 `_valueText` 와 같으면 지금 고른 줄이다
        string                           _noneText;    ///< 빈 참조의 값 글(`gatherValueTexts`). `_currentText` 와 같으면 아무것도 가리키지 않는다
        vector<GameObjectReferenceScene> _listScene;   ///< 콤보가 열리는 프레임에만 채우고, 열린 동안은 그 줄을 그대로 그린다
        uint8                            _bWarn : 1;   ///< 씬은 올라와 있는데 오브젝트가 없다(결함) — 미리보기를 경고색으로

        GameObjectReferencePickerState();

        /** @brief 그리드 값 행 @p rowID(`GameObjectReference`)의 미리보기 · 상태를 채웁니다. 씬 줄(`_listScene`)은 건드리지 않습니다. 값을 읽지 못하면 false 입니다. */
        [[nodiscard]] static bool gatherPreview( const PropertyGridViewModel& model, uint32 rowID, GameObjectReferencePickerState& outChoices );
        /** @brief `_currentText` · `_noneText` 를 채웁니다. 값 글 둘은 콤보가 열린 프레임과 끌어 놓은 프레임에만 쓰여 프레임마다 도는 `gatherPreview` 에서 뺐다. 값을 읽지 못하면 false 입니다. */
        [[nodiscard]] static bool gatherValueTexts( const PropertyGridViewModel& model, uint32 rowID, GameObjectReferencePickerState& outChoices );
        /** @brief 올라와 있는 씬마다 고를 수 있는 오브젝트 줄을 다시 채웁니다(콤보가 열리는 프레임에만 부른다). `gatherPreview` 뒤에 부릅니다. */
        static void gatherScenes( const PropertyGridViewModel& model, uint32 rowID, GameObjectReferencePickerState& inoutChoices );
        /** @brief 오브젝트 @p objectID 가 저장한 적 있는(경로가 있는) 올라온 씬에 있으면 true 입니다 — 참조를 만들 수 있다. 끄는 동안 놓을 자리를 열기 전에 부른다(값을 바꾸지 않는다). */
        [[nodiscard]] static bool canReferenceObject( uint64 objectID );
        /**
         * @brief 값 행 @p rowID 에 오브젝트 @p objectID 를 가리키는 참조의 값 글을 @p outValueText 에 담습니다(끌어 놓은 계층 행). 만들 수 없으면 false 입니다.
         * @details 그 오브젝트에 파일 id 를 준다(`GameObjectReference::makeReference`) — 콤보에서 고르거나 놓은 순간에만 부른다.
         */
        [[nodiscard]] static bool tryMakeObjectValueText( const PropertyGridViewModel& model, uint32 rowID, uint64 objectID, string& outValueText );

    private:
        /** @brief 씬 @p scene 하나의 줄(이름 순 오브젝트, 지금 값 @p current 가 가리키는 오브젝트)을 @p outRow 에 채웁니다. 씬을 바꾸지 않는다(파일 id 를 주지 않는다). */
        FUNCTION( TestCallable )
        static void collectSceneChoices( const Scene& scene, const GameObjectReference& current, GameObjectReferenceScene& outRow );
    };
} // namespace sw::editor
