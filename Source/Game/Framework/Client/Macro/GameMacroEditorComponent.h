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
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool openGameMacroEditor();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool pickMacroRow( int32 row );

        FUNCTION( Watch = "GameMacroEditor.Open", Tooltip = "Whether the macro editor screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // 고른 매크로 · 고른 단계에 한다. @p argument 는 단계 번호(`selectStep`) · 퀵슬롯 번호(`newMacro` · `addStep`)다. 규칙이 거절하면 false 다.
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Select the next macro" )
        bool nextMacro( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Make a macro whose first step is the quick slot argument" )
        bool newMacro( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Toggle the mode of the macro" )
        bool toggleMode( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Move the repeat count to its next value" )
        bool cycleRepeat( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Select the step of index argument" )
        bool selectStep( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Move the selected step up" )
        bool moveStepUp( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Move the selected step down" )
        bool moveStepDown( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Shorten the delay of the selected step" )
        bool decreaseDelay( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Lengthen the delay of the selected step" )
        bool increaseDelay( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Remove the selected step" )
        bool removeStep( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Add a step from the quick slot argument" )
        bool addStep( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Put the macro on an empty quick slot" )
        bool assignQuickSlot( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Move the health condition of the selected step to its next value" )
        bool cycleStepHealth( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Move the health limit that stops the macro to its next value" )
        bool cycleStopHealth( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Macro Editor Row", Tooltip = "Move the attribute condition of the selected step to its next value" )
        bool cycleStepAttribute( const hashed_string& id, int32 argument );

    private:
        friend struct GameMacroEditorComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 고른 매크로입니다. 고른 것이 없으면 첫 매크로를 고릅니다. */
        const GameMacro* selectCurrent( const GameMacroComponent& macros );
        /** @brief 고른 매크로를 빈 퀵슬롯(지금 쪽)에 올립니다. */
        [[nodiscard]] bool assignToQuickSlot( const hashed_string& name );
        /** @brief 지금 줄 목록을 만듭니다. */
        void populateRows( vector<PanelRow>& outListRow );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
        PROPERTY( NoSave )
        hashed_string _macroName;
        PROPERTY( NoSave )
        int32 _selectedStep;
    };
} // namespace sw
