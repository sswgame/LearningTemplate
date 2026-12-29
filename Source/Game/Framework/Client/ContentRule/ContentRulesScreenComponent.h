/**
 * @file ContentRulesScreenComponent.h
 * @brief 씬의 콘텐츠 규칙(`ContentRulesComponent`) 선언에서 줄 목록 화면을 만듭니다. 버튼 이름을 적으면 폰의 그 버튼으로, 개발 명령으로도 엽니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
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
        [[nodiscard]] FUNCTION( Category = "UI", Exec )
        bool openRules();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec )
        bool pickRuleRow( int32 row );

        FUNCTION( Watch = "ContentRulesScreen.Open", Tooltip = "Whether the content rule screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // @p id 는 규칙 id, @p argument 는 숫자판의 숫자다. PIN 을 받는 명령은 처음 불리면 숫자판을 열고, PIN 을 받은 뒤 다시 불려 일을 마친다.
        FUNCTION( Category = "Content Rules Row", Tooltip = "Move the rule id to its next value" )
        bool cycleRule( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Content Rules Row", Tooltip = "Ask the birth date of the device owner" )
        bool beginAgeCheck( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Content Rules Row", Tooltip = "Reset the age answer (parental PIN)" )
        bool resetAge( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Content Rules Row", Tooltip = "Set or change the parental PIN" )
        bool setPin( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Content Rules Row", Tooltip = "Move the parental age limit to its next step (parental PIN)" )
        bool cycleParentalLimit( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Content Rules Row", Tooltip = "Extend the play time of today (parental PIN)" )
        bool extendPlayTime( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Content Rules Row", Tooltip = "Type the digit argument on the keypad" )
        bool pressDigit( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Content Rules Row", Tooltip = "Erase the typed digits" )
        bool clearDigits( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Content Rules Row", Tooltip = "Accept the typed digits" )
        bool confirmEntry( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Content Rules Row", Tooltip = "Close the keypad" )
        bool cancelEntry( const hashed_string& id, int32 argument );

    private:
        friend struct ContentRulesScreenComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 숫자판이 받는 값입니다. `None` 이면 규칙 줄을 보입니다. */
        ENUM()
        enum class Entry : uint8
        {
            None,
            BirthYear,
            BirthMonth,
            OldPin,
            Pin,
            PinEntered, ///< PIN 을 받았다 — 기다리던 줄 명령(`_pendingCommand`)이 다시 불려 `_digits` 의 PIN 으로 일을 마친다
        };

        void populateKeypadRows( vector<PanelRow>& outRows ) const;
        /** @brief 숫자판을 열어 @p entry 를 받습니다. PIN 을 다 받으면 줄 명령 @p pCommand 가 다시 불립니다. 늘 true 입니다. */
        bool beginEntry( const utf8* pCommand, Entry entry );
        /** @brief 숫자판을 닫고 친 값 · 옛 PIN 을 지웁니다. */
        void closeKeypad();
        void handleOpenCommand( const hashed_string& command, Widget& source );
        /**
         * @brief 지금 줄 목록을 만듭니다. 규칙 하나가 한 줄이고 선언 순서이며, 뒤에 연령 확인 · 보호자 줄이 붙습니다. 숫자를 받는 동안에는 숫자판입니다.
         * @details 숫자판은 머리 줄 0, 숫자 d 가 줄 1+d, 지우기 11, 확인 12, 취소 13 이다. 연령 확인은 중립이다 — 미리 고른 값 · 기준 나이 안내를 두지 않는다.
         */
        void populateRows( vector<PanelRow>& outRows );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Open Button", Tooltip = "Pawn button that opens the screen (empty: none)" )
        hashed_string _openButton{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        Subscription _pauseMenuCommand;
        // 화면 입력은 싣지 않는다 — 화면(`_screen`)과 함께 사라지고, PIN · 생년은 저장 바이트에 남기지 않는다.
        PROPERTY( Transient )
        string _digits{}; ///< 숫자판에 친 값
        PROPERTY( Transient )
        string _oldPin{}; ///< PIN 을 바꿀 때 먼저 받은 옛 PIN
        PROPERTY( Transient )
        string _status{}; ///< 마지막 보호자 조작의 결과 줄
        PROPERTY( Transient )
        int32 _birthYear{ 0 };
        PROPERTY( Transient )
        Entry _entry{ Entry::None };
        PROPERTY( Transient )
        hashed_string _pendingCommand{}; ///< PIN 을 받은 뒤 다시 부를 줄 명령(함수 이름)
        PROPERTY( Transient )
        uint8 _bPlayTimeShown : 1; ///< 이용 시간 초과 안내를 이미 열었다
    };
} // namespace sw
