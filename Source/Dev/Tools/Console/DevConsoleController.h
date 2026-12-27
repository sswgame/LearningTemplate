/**
 * @file DevConsoleController.h
 * @brief 게임 창 개발 콘솔의 입력 처리를 담당하는 컨트롤러입니다.
 * @details 셸 InputMap 의 콘솔 액션과 글자 입력을 받아 한 줄을 편집하고 실행하며, 플랫폼 창에 그릴 줄을 넘긴다.
 *          Shipping 빌드에는 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Tools/Console/DevConsole.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class InputSubsystem;
    class InputMap;

    /** @class IDevConsoleView @brief 콘솔의 그리는 쪽입니다(클라이언트의 런타임 UI 오버레이 `DevConsoleOverlay`). 서버는 그리는 쪽 없이 입력 · 시작 명령만 돈다. */
    class IDevConsoleView
    {
    public:
        virtual ~IDevConsoleView() = default;

        /** @brief 콘솔을 보이거나 숨깁니다. */
        virtual void setVisible( bool bVisible ) = 0;
        /** @brief 그릴 줄(위에서 아래로)을 넘깁니다. `_bError` 인 줄은 오류 색, 마지막 줄(입력 줄)은 입력 색입니다. */
        virtual void present( const vector<DevConsoleLine>& listLine ) = 0;
    };

    /**
     * @class DevConsoleController
     * @brief 에디터 없이 띄운 게임 창의 개발 콘솔입니다.
     * @details 여는 키와 편집 키는 셸 InputMap(`default.input.xml`)의 액션이고, 글자는 `InputSubsystem` 의 글자 입력(포커스 `DevConsole`)으로 받는다.
     *          열려 있는 동안 `InputSubsystem` 키보드 포커스를 가진다. 그동안 게임 쪽 키 조회와 통합 InputMap 의 키보드 · 패드 바인딩은 "안 눌림" 으로 보인다(패드는 `InputSubsystem::isGamepadControlVisibleToGame`).
     *          명령, `gv_`, 자동완성, 기록의 해석은 `DevConsole` 이 하고, 그리기는 런타임 UI 오버레이(`DevConsoleOverlay`)가 한다.
     *          테스트는 UI 없이 `RawInputEvent` 를 넣어 돌린다.
     */
    class SW_DEV_TOOLS_API DevConsoleController
    {
    public:
        /** @brief 입력 줄 위에 보이는 출력 줄 수입니다. */
        static constexpr uint32 kVisibleOutputCount = 12;
        /** @brief 입력 줄의 최대 길이(바이트)입니다. */
        static constexpr uint32 kMaxInputLength = 512;
        /** @brief 디버그 키 맵에 있어야 하는 콘솔 액션의 자리입니다(`_arrActionName` 과 cpp 의 이름 표가 같은 자리). */
        ENUM()
        enum class ActionIndex : uint8
        {
            Toggle = 0,
            Close,
            Submit,
            Complete,
            HistoryBack,
            HistoryForward,
            DeleteBackward,
            Count,
        };

        DevConsoleController();
        ~DevConsoleController();

        DevConsoleController( const DevConsoleController& )            = delete;
        DevConsoleController& operator=( const DevConsoleController& ) = delete;

        /**
         * @brief @p pInput 에 콘솔용 글자 콜백을 등록하고, @p view 가 있으면 그것을 그리는 쪽으로 둡니다.
         * @return 그릴 오버레이를 두었으면 true 입니다. 없어도 입력은 받습니다.
         */
        [[nodiscard]] bool initialize( InputSubsystem* pInput, unique_ptr<IDevConsoleView> view );
        /** @brief 글자 콜백을 해제하고 키보드 포커스를 게임에 돌려준 뒤 오버레이를 닫습니다. `InputSubsystem` 보다 먼저 부릅니다. */
        void shutdown();

        /**
         * @brief 셸 InputMap 의 콘솔 액션과 이번 프레임 글자를 처리하고, 열려 있으면 오버레이에 그립니다. 디버그 키 맵을 갱신한 뒤 프레임마다 부릅니다.
         * @details 열기와 닫기가 발화한 프레임의 글자는 버린다. 여는 키가 같은 프레임에 내는 글자(`` ` ``, `~`)가 입력 줄에 들어가지 않게 하기 위해서다.
         *          콘솔 레이어(`DefaultInputActions::Layer::kDevConsole` — 여는 키는 늘 켜진 Debug 레이어, 나머지 키는 이 레이어)는 콘솔이 열리고 닫히는 것에 맞춰 켜고 끈다.
         */
        void update( InputMap& shellMap );

        bool isOpen() const { return _bOpen == SW_TRUE; }
        /** @brief 열고 닫습니다. 열면 키보드 포커스를 가져오고, 닫으면 게임에 돌려줍니다. */
        void        setOpen( bool bOpen );
        DevConsole& getConsole() { return _console; }

        /** @brief 그릴 줄입니다. 마지막 출력 `kVisibleOutputCount` 줄과 입력 줄(`] 입력_`)로 이루어집니다. */
        void collectVisibleLines( vector<DevConsoleLine>& outListLine ) const;

    private:
        /** @brief 포커스가 콘솔일 때 오는 글자입니다. 프레임 안에서 모았다가 `update` 가 붙이거나 버립니다. */
        void onTextInput( string_view text );
        /** @brief 글자를 입력 줄에 붙입니다. 제어 문자(Enter, Tab, Backspace 가 내는 것)는 버립니다. */
        void appendText( string_view text );
        /** @brief Tab 입력을 처리합니다. 입력 줄을 완성하고, 후보가 여럿이면 출력 줄에 나열합니다. */
        void completeInputLine();
        /** @brief 디버그 키 맵에 콘솔 레이어와 액션이 모두 있으면 true 입니다. 처음 한 번만 검사하고, 빠졌으면 오류를 남깁니다. */
        bool hasConsoleActions( const InputMap& shellMap );

    private:
        DevConsole                            _console;
        string                                _inputLine;
        string                                _pendingText; /**< 이번 프레임에 온 글자입니다(`update` 가 비웁니다). */
        unique_ptr<IDevConsoleView>           _pWindow;     ///< 그리는 쪽(없으면 nullptr — 전용 서버 · UI 없는 실행)
        InputSubsystem*                       _pInput;
        Subscription                          _textInputSubscription; ///< 입력 관리자의 콘솔 포커스 글자 칸 구독
        Subscription                          _keyboardFocus;         ///< 열려 있는 동안 쥔 키보드(`InputSubsystem::claimKeyboardFocus`)
        uint64                                _shownOutputRevision;   ///< 마지막으로 그리는 쪽에 넘긴 출력 줄의 판(`DevConsole::getOutputRevision`)
        EnumArray<ActionIndex, hashed_string> _arrActionName;         ///< 콘솔 액션 이름(`hasConsoleActions` 의 첫 검사가 채운다 — 프레임마다 intern 하지 않는다)
        hashed_string                         _layerName;             ///< 콘솔 레이어 이름(같은 때 채운다)
        uint8                                 _bOpen             : 1;
        uint8                                 _bShellMapChecked  : 1; /**< 디버그 키 맵을 한 번 검사했는지 나타냅니다. */
        uint8                                 _bShellMapComplete : 1; /**< 검사한 디버그 키 맵에 콘솔 레이어와 액션이 모두 있었는지 나타냅니다. */
        uint8                                 _bLinesDirty       : 1; /**< 입력 줄이나 열림이 바뀌어 그릴 줄을 다시 지어 넘겨야 합니다(출력 줄은 판 번호로 안다). */
        [[maybe_unused]] uint8                _reserved          : 4;
    };
} // namespace sw
