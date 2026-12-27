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
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openRules();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool pickRuleRow( int32 row );
        /**
         * @brief 지금 줄 목록을 만듭니다. 규칙 하나가 한 줄이고 선언 순서이며, 뒤에 연령 확인 · 보호자 줄이 붙습니다. 숫자를 받는 동안에는 숫자판입니다.
         * @details 숫자판은 머리 줄 0, 숫자 d 가 줄 1+d, 지우기 11, 확인 12, 취소 13 이다. 연령 확인은 중립이다 — 미리 고른 값 · 기준 나이 안내를 두지 않는다.
         */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "ContentRulesScreen.Open", Tooltip = "Whether the content rule screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

    private:
        /** @brief 숫자판이 받는 값입니다. `None` 이면 규칙 줄을 보입니다. */
        enum class Entry : uint8
        {
            None,
            BirthYear,
            BirthMonth,
            OldPin,
            Pin,
        };

        /** @brief 보호자 줄이 하는 일입니다(`PanelRow::_command`, 0 은 머리 줄 · 1 은 규칙 줄). */
        enum class Command : int32
        {
            AgeCheck = 2,
            SetPin,
            ParentalLimit,
            ResetAge,
            ExtendPlayTime,
            Digit,
            Erase,
            Confirm,
            Cancel,
        };

        void populateKeypadRows( vector<PanelRow>& outListRow ) const;
        bool pickRatingRow( const PanelRow& row );
        void confirmEntry();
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
        Command _pendingVerb{ Command::Cancel }; ///< PIN 을 받은 뒤 할 일
        PROPERTY( Transient )
        uint8 _bPlayTimeShown : 1; ///< 이용 시간 초과 안내를 이미 열었다
    };
} // namespace sw
