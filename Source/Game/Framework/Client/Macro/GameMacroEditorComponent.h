/**
 * @file GameMacroEditorComponent.h
 * @brief 조작 캐릭터의 매크로 편집 화면을 여는 클라이언트 컴포넌트입니다. 고치기 규칙은 같은 오브젝트의 `GameMacroComponent` 가 지키고, 단계 재료는 퀵슬롯입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameMacroComponent;
    struct GameMacro;

    /** @brief 편집 화면 줄의 동작입니다(`PanelRow::_command`). */
    enum class GameMacroEditorCommand : int32
    {
        None = 0,
        NextMacro,
        NewMacro, ///< `_argument` 는 첫 단계가 될 퀵슬롯 번호
        ToggleMode,
        CycleRepeat,
        SelectStep, ///< `_argument` 는 단계 번호. 아래 동작은 고른 단계에 한다
        MoveUp,
        MoveDown,
        DelayShorter,
        DelayLonger,
        RemoveStep,
        AddStep, ///< `_argument` 는 퀵슬롯 번호
        AssignQuickSlot,
        CycleStepHealth,
        CycleStopHealth,
        CycleStepAttribute,
    };

    /**
     * @class GameMacroEditorComponent
     * @brief 매크로 하나를 골라 방식 · 반복 · 단계(순서 · 지연 · 삭제 · 추가)를 고치고 퀵슬롯에 올립니다.
     */
    REFLECT( Category = "UI", DisplayName = "Macro Editor", Tooltip = "Opens the skill macro editor screen of the character on this object" )
    class SW_GAME_API GameMacroEditorComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( GameMacroEditorComponent );

        explicit GameMacroEditorComponent( GameObject& owner );
        ~GameMacroEditorComponent() override;

        void onEndPlay() override;

        /** @brief 매크로 편집 화면을 엽니다. 이미 열렸거나 매크로 컴포넌트가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openGameMacroEditor();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool pickMacroRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "GameMacroEditor.Open", Tooltip = "Whether the macro editor screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

    private:
        void handleRow( int32 row );
        /** @brief 고른 매크로입니다. 고른 것이 없으면 첫 매크로를 고릅니다. */
        const GameMacro* selectCurrent( const GameMacroComponent& macros );
        /** @brief 고른 매크로를 빈 퀵슬롯(지금 쪽)에 올립니다. */
        [[nodiscard]] bool assignToQuickSlot( const hashed_string& name );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        hashed_string _macroName;
        PROPERTY( Transient )
        int32 _selectedStep;
    };
} // namespace sw
