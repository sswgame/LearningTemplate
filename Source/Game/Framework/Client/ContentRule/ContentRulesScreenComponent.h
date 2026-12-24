/**
 * @file ContentRulesScreenComponent.h
 * @brief 씬의 콘텐츠 규칙(`ContentRulesComponent`) 선언에서 줄 목록 화면을 만듭니다. 버튼 이름을 적으면 폰의 그 버튼으로, 개발 명령으로도 엽니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Widget;

    /**
     * @class ContentRulesScreenComponent
     * @brief 규칙마다 묶음 · 이름 · 지금 값 줄을 보이고, 누르면 다음 값으로 넘깁니다. 선언은 같은 오브젝트의 `ContentRulesComponent` 것입니다.
     * @details 씬에 있는 동안 일시정지 메뉴의 "게임 규칙"(`OpenGameRules`)으로도 엽니다.
     */
    REFLECT( Category = "UI", DisplayName = "Content Rules Screen", Tooltip = "Opens the content rule list declared by the world" )
    class SW_GAME_API ContentRulesScreenComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ContentRulesScreenComponent );

        explicit ContentRulesScreenComponent( GameObject& owner );
        ~ContentRulesScreenComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 규칙 화면을 엽니다. 이미 열렸거나 선언이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openRules();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool pickRuleRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. 규칙 하나가 한 줄이고 선언 순서입니다. */
        void buildRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "ContentRulesScreen.Open", Tooltip = "Whether the content rule screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

    private:
        void handleRow( int32 row );
        void handleOpenCommand( const hashed_string& command, Widget& source );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Open Button", Tooltip = "Pawn button that opens the screen (empty: none)" )
        hashed_string _openButton{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        optional<int32> _openIndex;
        PROPERTY( Transient )
        Subscription _pauseMenuCommand;
    };
} // namespace sw
