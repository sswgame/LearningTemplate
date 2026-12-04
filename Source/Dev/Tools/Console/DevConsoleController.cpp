#include "pch.h"

#include "Dev/Tools/Console/DevConsoleController.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/InputMap.h"

namespace sw
{
    namespace
    {
        struct DevConsoleControllerInternal
        {
            /** @brief `kArrActionName` 의 자리입니다(`DevConsoleController::_arrActionName` 도 같은 자리). */
            enum ActionIndex : uint32
            {
                kToggle = 0,
                kClose,
                kSubmit,
                kComplete,
                kHistoryBack,
                kHistoryForward,
                kDeleteBackward,
                kActionCount,
            };
            /** @brief 디버그 키 맵에 있어야 하는 콘솔 액션입니다. 이름은 `InputMapDefaults` 상수 하나만 씁니다. */
            static constexpr const utf8* kArrActionName[] = {
                InputMapDefaults::kDevConsoleToggleAction,
                InputMapDefaults::kDevConsoleCloseAction,
                InputMapDefaults::kDevConsoleSubmitAction,
                InputMapDefaults::kDevConsoleCompleteAction,
                InputMapDefaults::kDevConsoleHistoryBackAction,
                InputMapDefaults::kDevConsoleHistoryForwardAction,
                InputMapDefaults::kDevConsoleDeleteBackwardAction,
            };
            static_assert( sizeof( kArrActionName ) / sizeof( kArrActionName[0] ) == kActionCount, "one name per ActionIndex" );
            static_assert( kActionCount == DevConsoleController::kConsoleActionCount, "member name array matches the action list" );

            /** @brief 끝의 UTF-8 글자 하나를 지웁니다(이어지는 바이트까지). */
            static void removeLastCharacter( string& inoutText )
            {
                while ( inoutText.empty() == false )
                {
                    const uint8 last = static_cast<uint8>( inoutText.back() );
                    inoutText.pop_back();
                    if ( StringUtil::isUTF8Continuation( last ) == false )
                        return;
                }
            }
        };
    } // namespace

    DevConsoleController::DevConsoleController()
        : _console{}
        , _inputLine{}
        , _pendingText{}
        , _pWindow{ nullptr }
        , _pInput{ nullptr }
        , _textInputSubscription{}
        , _keyboardFocus{}
        , _arrActionName{}
        , _layerName{}
        , _bOpen{ SW_FALSE }
        , _bShellMapChecked{ SW_FALSE }
        , _bShellMapComplete{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    DevConsoleController::~DevConsoleController()
    {
        shutdown();
    }

    bool DevConsoleController::initialize( InputSubsystem* pInput, unique_ptr<IDevConsoleView> view )
    {
        shutdown();
        _pInput = pInput;
        if ( _pInput != nullptr )
        {
            _textInputSubscription =
                _pInput->registerTextInputCallback( SW_DELEGATE_METHOD( InputSubsystem::TextInputDelegate, &DevConsoleController::onTextInput, this ), InputKeyboardFocus::DevConsole );
        }
        _pWindow = std::move( view );
        return _pWindow != nullptr;
    }

    void DevConsoleController::shutdown()
    {
        if ( _pInput != nullptr )
        {
            _textInputSubscription.reset(); // 이 콘솔이 건 칸만 놓는다
            _keyboardFocus.reset();
            _pInput = nullptr;
        }
        _pWindow.reset();
        _bOpen = SW_FALSE;
        _pendingText.clear();
    }

    void DevConsoleController::update( InputMap& shellMap )
    {
        // 이번 프레임 글자는 여기서 붙이거나 버린다. 남겨 두면 다음 프레임에 늦게 붙는다.
        const string text = std::move( _pendingText );
        _pendingText.clear();

        if ( hasConsoleActions( shellMap ) )
        {
            using Action            = DevConsoleControllerInternal::ActionIndex;
            const auto wasTriggered = [this, &shellMap]( Action action )
            { return shellMap.wasActionTriggered( _arrActionName[action] ); };
            const bool bToggle = wasTriggered( Action::kToggle );
            const bool bClose  = isOpen() && wasTriggered( Action::kClose );
            if ( bToggle || bClose )
            {
                // 이 프레임의 글자는 콘솔을 여닫는 키가 낸 것이다(` 와 ~). 입력 줄에 넣지 않는다.
                setOpen( bToggle ? isOpen() == false : false );
            }
            else if ( isOpen() )
            {
                appendText( text );
                if ( wasTriggered( Action::kDeleteBackward ) )
                    DevConsoleControllerInternal::removeLastCharacter( _inputLine );
                if ( wasTriggered( Action::kHistoryBack ) )
                    (void)_console.moveHistoryBack( _inputLine ); // 기록이 더 없으면 줄을 그대로 둔다
                if ( wasTriggered( Action::kHistoryForward ) )
                    (void)_console.moveHistoryForward( _inputLine ); // 기록 밖이면 줄을 그대로 둔다
                if ( wasTriggered( Action::kComplete ) )
                    completeInputLine();
                if ( wasTriggered( Action::kSubmit ) )
                {
                    (void)_console.submit( _inputLine ); // 답과 실패는 출력 줄에 남는다
                    _inputLine.clear();
                }
            }
            // 편집 액션은 열려 있는 동안만 켠다. 닫혀 있을 때 Enter, Esc, 화살표는 게임이 쓴다.
            shellMap.setLayerEnabled( _layerName, isOpen() );
        }

        if ( _bOpen == SW_FALSE || _pWindow == nullptr )
            return;
        // 열려 있는 동안 프레임마다 넘긴다(글이 같으면 위젯이 무효화하지 않는다).
        vector<string> listLine;
        vector<uint8>  listErrorFlag;
        collectVisibleLines( listLine, listErrorFlag );
        _pWindow->present( listLine, listErrorFlag );
    }

    void DevConsoleController::setOpen( bool bOpen )
    {
        _bOpen = bOpen ? SW_TRUE : SW_FALSE;
        _pendingText.clear();
        _console.resetHistoryCursor();
        if ( _pInput != nullptr )
            _keyboardFocus = bOpen ? _pInput->claimKeyboardFocus( InputKeyboardFocus::DevConsole ) : Subscription{};
        if ( _pWindow != nullptr )
            _pWindow->setVisible( bOpen );
    }

    void DevConsoleController::onTextInput( string_view text )
    {
        _pendingText.append( text.data(), text.size() );
    }

    void DevConsoleController::appendText( string_view text )
    {
        size_t offset = 0;
        while ( offset < text.size() )
        {
            const uint32 codepoint = StringUtil::decodeUTF8( text, offset );
            // Enter, Tab, Backspace 는 액션으로 받는다. 그 키가 함께 내는 제어 문자(\r, \t, DEL)는 글자가 아니다.
            if ( codepoint < 0x20 || codepoint == 0x7F )
                continue;
            if ( _inputLine.size() >= kMaxInputLength )
                return;
            StringUtil::appendUTF8( _inputLine, codepoint );
        }
    }

    void DevConsoleController::completeInputLine()
    {
        vector<string> listCandidate;
        (void)_console.complete( _inputLine, listCandidate ); // 바뀌지 않아도 후보는 보여 준다
        if ( listCandidate.size() <= 1 )
            return;
        string candidates;
        for ( const string& candidate : listCandidate )
        {
            candidates += candidate;
            candidates += "  ";
        }
        _console.appendNote( candidates );
    }

    bool DevConsoleController::hasConsoleActions( const InputMap& shellMap )
    {
        if ( _bShellMapChecked == SW_TRUE )
            return _bShellMapComplete == SW_TRUE;
        _bShellMapChecked  = SW_TRUE;
        _bShellMapComplete = SW_TRUE;
        // 이름은 이 한 번 검사에서 intern 해 둔다 — `update` 가 프레임마다 묻는다.
        _layerName = hashed_string( InputMapDefaults::kDevConsoleLayerName );
        if ( shellMap.hasLayer( _layerName ) == false )
        {
            SW_LOG_ERROR_ID( "DevConsole.ShellInputMapNo", "Shell input map has no '%#' layer - the dev console cannot be opened with keys", InputMapDefaults::kDevConsoleLayerName );
            _bShellMapComplete = SW_FALSE;
        }
        for ( uint32 actionIndex = 0; actionIndex < DevConsoleControllerInternal::kActionCount; ++actionIndex )
        {
            const utf8* const pActionName = DevConsoleControllerInternal::kArrActionName[actionIndex];
            _arrActionName[actionIndex]   = hashed_string( pActionName );
            if ( shellMap.hasAction( _arrActionName[actionIndex] ) )
                continue;
            SW_LOG_ERROR_ID( "DevConsole.ShellInputMapNo2", "Shell input map has no '%#' action - the dev console cannot be opened with keys", pActionName );
            _bShellMapComplete = SW_FALSE;
        }
        return _bShellMapComplete == SW_TRUE;
    }

    void DevConsoleController::collectVisibleLines( vector<string>& outListLine, vector<uint8>& outListErrorFlag ) const
    {
        outListLine.clear();
        outListErrorFlag.clear();
        const vector<DevConsoleLine>& listOutput = _console.getOutput();
        const size_t                  first      = listOutput.size() > kVisibleOutputCount ? listOutput.size() - kVisibleOutputCount : 0;
        for ( size_t index = first; index < listOutput.size(); ++index )
        {
            outListLine.push_back( listOutput[index]._text );
            outListErrorFlag.push_back( listOutput[index]._bError );
        }
        StringBuilder<constant::buffer::kMax256> inputLine;
        inputLine.appendFormat( "] %#_", _inputLine );
        outListLine.push_back( string( inputLine.view() ) );
        outListErrorFlag.push_back( SW_FALSE );
    }
} // namespace sw
