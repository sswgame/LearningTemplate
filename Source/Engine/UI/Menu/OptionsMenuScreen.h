/**
 * @file OptionsMenuScreen.h
 * @brief 옵션 메뉴를 정의합니다. 사용자 설정 스키마(카테고리, 설정 정의)에서 탭과 행을 런타임에 만들고, 적용, 되돌리기, 기본값, 확인 카운트다운, 키 바인딩 창을 연결합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class UIInputMode : uint8;

    struct EngineDefaultAssets;
    struct UserSettingDef;
    struct UserSettingEvent;

    class PanelWidget;
    class UserSettingsSubsystem;

    /**
     * @class OptionsMenuScreen
     * @brief 엔진 기본 옵션 메뉴입니다(언리얼 Lyra 의 `UGameSettingRegistry` 와 행 템플릿, 유니티 UI Toolkit 설정 화면에 해당). 게임은 문서와 스타일만 바꿉니다
     *        (팩 설정 `_uiOptionsMenu` 의 문서에서 이름 있는 위젯 `Tabs`, `Rows`, `RestartNotification` 와 버튼 명령 `Apply`, `Revert`, `Defaults`, `RequestClose` 를 지키면 됩니다).
     * @details 구성: 탭은 `getCategories()`(빈 카테고리는 뺀다)이고, 지금 탭의 행은 `collectSettings` 순서다. 행은 형식별 템플릿 조각(`engine/ui/parts/setting/setting_*.ui.xml`)으로 만들어
     *          이름을 `<설정 id>.<안쪽 이름>` 으로 감싸고, 값 위젯(`Value`)에 `{setting:id}` 바인딩을 코드로 연결한다. 스키마가 원본이라 문서에는 행을 적지 않는다.
     *          값, 범위, 선택지, 사용 가능 여부(`enabledWhen`)는 설정 바인딩(6-3)이 채운다. 탭은 `UI.TabNext`, `UI.TabPrevious`(패드 LB, RB)와 탭 버튼으로 옮긴다.
     *          적용: `applyPending` 을 부른다. 확인 대기가 시작되면 카운트다운 창(`SettingsConfirmScreen`)을 띄우고, 다음 실행에 반영되는 값이면 다시 시작 알림을 띄운다.
     *          닫을 때(닫기, 뒤로)는 보류 값이 있으면 "적용, 버리기, 취소" 를 묻는다. 키 바인딩 행의 버튼은 `KeyRebindScreen` 을 연다.
     */
    REFLECT( Abstract )
    class SW_API OptionsMenuScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        // 확인 창 · 키 바인딩 창 · 행 견본 문서는 엔진 기본 에셋 표가 기준이다(`UISubsystem::getEngineDefaultAssets`).
        OptionsMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~OptionsMenuScreen() override;

        /**
         * @brief UI 시스템의 옵션 메뉴 문서(`UISubsystem::getOptionsMenuDocument`)로 메뉴를 엽니다. 설정 출처(`UISubsystem::findUserSettings`)가 없거나
         *        문서를 만들지 못하면 오류를 남기고 무효 핸들을 반환합니다.
         */
        static UIScreenHandle open( UISubsystem& ui );
        /**
         * @brief 설정 @p setting 의 형식에 맞는 행 템플릿 문서 경로입니다(@p documents 의 `_uiOptionsRow*`).
         * @details 열거형 행은 입력 방식 @p mode 가 탐색(패드 · 키보드)이면 좌우로 고르는 `RotatorWidget` 견본(`_uiOptionsRowEnumPad`)이고, 포인터이면 펼치는 콤보 상자 견본이다.
         *          행은 탭을 고를 때 짓는다 — 행을 지은 뒤에 입력 방식이 바뀌어도 그 행은 그대로 쓸 수 있고(콤보는 `UI.Accept` 로, 로테이터는 클릭으로), 다음 탭 전환 때 바뀐다.
         */
        static const string& findRowDocument( const EngineDefaultAssets& documents, const UserSettingDef& setting, UIInputMode mode );

        bool onBack() override;
        bool onUnhandledAction( const hashed_string& action ) override;
        void onTick( float32 deltaSeconds ) override;
        void onTreeRebuilt() override;

        uint32 getTabCount() const { return static_cast<uint32>( _categories.size() ); }
        /** @brief 탭 @p index 를 선택합니다. 행을 다시 만들고(탐색 방식이면 첫 행에 포커스) 탭 버튼의 `selected` 클래스를 옮깁니다. */
        void   selectTab( uint32 index );
        uint32 getRowCount() const { return static_cast<uint32>( _rows.size() ); }

        // 문서와 코드가 다는 단추가 내는 화면 명령이다(`UIScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더한다.
        /** @brief 보류 값을 적용합니다(확인 대기면 카운트다운 창). */
        FUNCTION( Category = "Options Command", Tooltip = "Apply the pending values" )
        void apply();
        FUNCTION( Category = "Options Command", Tooltip = "Drop the pending values" )
        void revert();
        FUNCTION( Category = "Options Command", Tooltip = "Reset the selected tab to its default values" )
        void defaults();
        /** @brief 닫기를 요청합니다. 보류 값이 있으면 "적용, 버리기, 취소" 창을 열고, 없으면 닫습니다. 문서의 닫기 단추는 `Close`(바로 닫는 `UIScreen::close`)가 아니라 이 명령을 낸다. */
        FUNCTION( Category = "Options Command", Tooltip = "Close, asking first when values are pending" )
        void requestClose();
        /** @brief 누른 탭 단추(`getCommandSource`)의 탭을 고릅니다. 탭 단추는 `rebuild` 가 단다. */
        FUNCTION( Category = "Options Command", Tooltip = "Select the tab of the pressed tab button" )
        void selectSourceTab();
        /** @brief 누른 키 바인딩 행(`getCommandSource`)의 키 받기 창을 엽니다(행 견본 `setting_key_binding.ui.xml` 의 단추). */
        FUNCTION( Category = "Options Command", Tooltip = "Open the key capture prompt for the pressed key binding row" )
        void rebind();

    private:
        /** @struct RowEntry @brief 지금 탭의 행 하나입니다. */
        struct RowEntry
        {
            hashed_string _settingID{};
            WidgetID      _value{ kInvalidWidgetID }; ///< 값 위젯입니다(키 바인딩이면 버튼).
            WidgetID      _glyph{ kInvalidWidgetID }; ///< 키 바인딩의 글리프 텍스트입니다(아니면 무효).
        };

        /** @brief 설정에서 탭을 다시 만들고 지금 탭(범위 밖이면 0)의 행을 만듭니다. */
        void rebuild();
        /** @brief 지금 탭의 행을 다시 만듭니다(기존 행과 그 바인딩을 지웁니다). */
        void populateRows();
        /** @brief 설정 하나의 행을 만들어 @p rows 에 붙입니다. 템플릿을 만들지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool createRow( PanelWidget& rows, const UserSettingDef& setting );
        /** @brief 키 바인딩 행의 글리프와 행의 사용 가능 여부를 다시 씁니다(바뀐 것만). 행을 지었거나 설정 통보 · 입력 글리프 번호가 바뀐 틱에만 해석한다. */
        void refreshGlyphs();
        /** @brief 설정 값이 바뀌었다는 통보입니다(보류 · 적용 · 되돌리기 · 읽기). 행의 글리프와 사용 가능 여부는 다른 설정에 기대므로 어느 설정이든 다시 읽는다. */
        void onSettingEvent( const UserSettingEvent& event );
        /** @brief 다시 시작 알림 줄을 `isRestartRequired` 에 맞춥니다. */
        void refreshRestartNotification();
        /** @brief 확인 창을 엽니다(이미 열려 있으면 그대로 둡니다). 무효 핸들이면 열지 못한 것입니다. */
        void openUnsavedPrompt();
        /** @brief 이 메뉴가 연 확인 창이 아직 떠 있으면 true 입니다. */
        bool isPromptOpen() const;

    private:
        vector<hashed_string>  _categories;           ///< 탭 순서의 카테고리 id 입니다.
        vector<WidgetID>       _tabButtons;           ///< 탭 버튼입니다(같은 순서).
        vector<RowEntry>       _rows;                 ///< 지금 탭의 행
        UserSettingsSubsystem* _pSettings;            ///< 설정 출처입니다(엔진 서비스나 테스트의 것이며, 메뉴보다 오래 삽니다).
        UIScreenHandle         _promptScreen;         ///< 이 메뉴가 연 확인 창입니다.
        vector<Subscription>   _promptCommands;       ///< 확인 창 단추(적용 · 버리기 · 취소) 명령 구독. 처리 함수가 이 메뉴의 일이라 메뉴가 든다
        Subscription           _settingsSubscription; ///< 설정 변경 통보 구독입니다(`open` 이 건다).
        uint32                 _selectedTab;
        uint32                 _seenGlyphRevision; ///< 행을 마지막으로 해석한 때의 `UISubsystem::getGlyphRevision` 입니다.
        uint8                  _bRowsDirty : 1;    ///< 행을 지었거나 설정이 바뀌어 글리프 · 사용 가능 여부를 다시 읽어야 합니다.
    };
} // namespace sw
