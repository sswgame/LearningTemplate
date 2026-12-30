#include "pch.h"

#include "Dev/Tools/Console/DevConsoleController.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/StructRows.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"

#include "sw/config/DefaultInputActions.gen.h"

namespace sw
{
    /** @brief `gv_devConsoleLog 1`: 게임 창 콘솔에 엔진 로그를 흘립니다. 0=끄기, 1=경고 · 오류, 2=전부. */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_devConsoleLog, 0, "개발 콘솔에 흘릴 로그 (0=끄기, 1=경고 · 오류, 2=전부)", 0, 2 );

    namespace
    {
        /**
         * @brief 디버그 키 맵에 있어야 하는 콘솔 액션입니다. 이름은 그 맵에서 만든 `DefaultInputActions` 상수입니다.
         * @details 액션은 이 표의 줄을 고르는 데만 쓰여 서수 열거를 두지 않는다 — 액션을 더할 때 고치는 곳은 멤버 한 줄이다(CommonStructures 의 줄 구조체).
         */
        struct DevConsoleActions
        {
            const utf8* _pToggle{ DefaultInputActions::kDevConsoleToggle };
            const utf8* _pClose{ DefaultInputActions::kDevConsoleClose };
            const utf8* _pSubmit{ DefaultInputActions::kDevConsoleSubmit };
            const utf8* _pComplete{ DefaultInputActions::kDevConsoleComplete };
            const utf8* _pHistoryBack{ DefaultInputActions::kDevConsoleHistoryBack };
            const utf8* _pHistoryForward{ DefaultInputActions::kDevConsoleHistoryForward };
            const utf8* _pDeleteBackward{ DefaultInputActions::kDevConsoleDeleteBackward };
            const utf8* _pScrollUp{ DefaultInputActions::kDevConsoleScrollUp };
            const utf8* _pScrollDown{ DefaultInputActions::kDevConsoleScrollDown };
        };
        constexpr DevConsoleActions kDevConsoleActions{};
        using DevConsoleActionRows = StructRows<DevConsoleActions, const utf8*>;

        constexpr uint32 kConsoleFirstPrintableCodepoint = 0x20;
        constexpr uint32 kDeleteCodepoint                = 0x7F;

        /** @brief 끝의 UTF-8 글자 하나를 지웁니다(이어지는 바이트까지). 줄에 비밀 인자가 들 수 있어 덜어 낸 바이트는 0 으로 덮는다. */
        void removeLastCharacter( string& inoutText )
        {
            while ( inoutText.empty() == false )
            {
                const uint8 last = static_cast<uint8>( inoutText.back() );
                inoutText.back() = '\0';
                inoutText.pop_back();
                if ( CharUtil::isUTF8Continuation( last ) == false )
                    return;
            }
        }
    } // namespace

    DevConsoleController::DevConsoleController()
        : _console{}
        , _inputLine{}
        , _pendingText{}
        , _pWindow{ nullptr }
        , _pInput{ nullptr }
        , _keyboardFocus{}
        , _shownOutputRevision{ 0 }
        , _shownAppendedLineCount{ 0 }
        , _scrollOffset{ 0 }
        , _listActionName{}
        , _layerName{}
        , _logMutex{}
        , _listPendingLog{}
        , _logSubscription{}
        , _bOpen{ SW_FALSE }
        , _bShellMapChecked{ SW_FALSE }
        , _bShellMapComplete{ SW_FALSE }
        , _bLinesDirty{ SW_TRUE }
        , _reserved{ 0 }
    {
        // 입력 줄에는 비밀 인자(`set gv_… <토큰>`)가 든다. 상한까지 한 번 잡아 두면 치는 동안 늘며 옛 블록을 지우지 않고 놓는 일이 없다.
        _inputLine.reserve( kMaxInputLength + CharUtil::kMaxUTF8CharacterBytes );
        _pendingText.reserve( kMaxInputLength ); // 한 프레임 글자(붙여 넣기 포함)도 같다 — 넘치는 붙여 넣기는 입력 줄이 받지 않는다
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
            _pInput->registerTextInputCallback( SW_DELEGATE_METHOD( InputSubsystem::TextInputDelegate, &DevConsoleController::onTextInput, this ), InputKeyboardFocus::DevConsole );
            _console.bindHistoryFile( DevConsole::findHistoryFile() ); // 키를 받는 실행만 — 전용 서버의 시작 명령 콘솔은 기록을 남기지 않는다
        }
        _pWindow     = std::move( view );
        _bLinesDirty = SW_TRUE;
        return _pWindow != nullptr;
    }

    void DevConsoleController::shutdown()
    {
        if ( _pInput != nullptr )
        {
            _pInput->unregisterTextInputCallback( InputKeyboardFocus::DevConsole ); // 이 콘솔이 건 칸만 놓는다
            _keyboardFocus.reset();
            _pInput = nullptr;
        }
        _logSubscription.reset(); // 다른 스레드의 방송이 끝나기를 기다린다
        _pWindow.reset();
        _bOpen = SW_FALSE;
        StringUtil::wipeSecret( _pendingText );
        StringUtil::wipeSecret( _inputLine );
    }

    void DevConsoleController::update( InputMap& shellMap )
    {
        // 이번 프레임 글자는 여기서 붙이거나 버린다. 남겨 두면 다음 프레임에 늦게 붙는다. 글자는 비밀 인자의 조각일 수 있어 옮기지 않고 그 자리에서 쓰고 지운다.
        const string_view text = _pendingText;

        pollLog();
        anchorScroll();

        if ( validateConsoleActions( shellMap ) )
        {
            const auto wasTriggered = [this, &shellMap]( const utf8* DevConsoleActions::* pAction )
            { return shellMap.wasActionTriggered( _listActionName[DevConsoleActionRows::getIndex( kDevConsoleActions, pAction )] ); };
            const bool bToggle = wasTriggered( &DevConsoleActions::_pToggle );
            const bool bClose  = isOpen() && wasTriggered( &DevConsoleActions::_pClose );
            if ( bToggle || bClose )
            {
                // 이 프레임의 글자는 콘솔을 여닫는 키가 낸 것이다(` 와 ~). 입력 줄에 넣지 않는다.
                setOpen( bToggle ? isOpen() == false : false );
            }
            else if ( isOpen() )
            {
                if ( text.empty() == false )
                {
                    appendText( text );
                    _bLinesDirty = SW_TRUE;
                }
                if ( wasTriggered( &DevConsoleActions::_pDeleteBackward ) )
                {
                    removeLastCharacter( _inputLine );
                    _bLinesDirty = SW_TRUE;
                }
                if ( wasTriggered( &DevConsoleActions::_pHistoryBack ) )
                {
                    (void)_console.moveHistoryBack( _inputLine ); // 기록이 더 없으면 줄을 그대로 둔다
                    _bLinesDirty = SW_TRUE;
                }
                if ( wasTriggered( &DevConsoleActions::_pHistoryForward ) )
                {
                    (void)_console.moveHistoryForward( _inputLine ); // 기록 밖이면 줄을 그대로 둔다
                    _bLinesDirty = SW_TRUE;
                }
                if ( wasTriggered( &DevConsoleActions::_pScrollUp ) )
                    scrollOutput( static_cast<int32>( kScrollLineCount ) );
                if ( wasTriggered( &DevConsoleActions::_pScrollDown ) )
                    scrollOutput( -static_cast<int32>( kScrollLineCount ) );
                if ( wasTriggered( &DevConsoleActions::_pComplete ) )
                {
                    completeInputLine();
                    _scrollOffset = 0; // 후보는 맨 아래에 붙는다
                    _bLinesDirty  = SW_TRUE;
                }
                if ( wasTriggered( &DevConsoleActions::_pSubmit ) )
                {
                    (void)_console.submit( _inputLine ); // 답과 실패는 출력 줄에 남는다
                    StringUtil::wipeSecret( _inputLine );
                    _scrollOffset = 0;
                    _bLinesDirty  = SW_TRUE;
                }
            }
            // 편집 액션은 열려 있는 동안만 켠다. 닫혀 있을 때 Enter, Esc, 화살표는 게임이 쓴다.
            shellMap.editDef()->setLayerEnabled( _layerName, isOpen() );
        }
        StringUtil::wipeSecret( _pendingText );

        if ( _bOpen == SW_FALSE || _pWindow == nullptr )
            return;
        // 줄을 짓는 일(출력 12 줄 복사 · 입력 줄 가리기)은 입력 · 출력이 바뀐 프레임에만 한다. 그리는 쪽은 받은 줄을 다음 `present` 까지 든다.
        const uint64 outputRevision = _console.getOutputRevision();
        if ( _bLinesDirty == SW_FALSE && outputRevision == _shownOutputRevision )
            return;
        vector<DevConsoleLine> listLine;
        collectVisibleLines( listLine );
        _pWindow->present( listLine );
        _shownOutputRevision = outputRevision;
        _bLinesDirty         = SW_FALSE;
    }

    void DevConsoleController::setOpen( bool bOpen )
    {
        _bOpen        = bOpen ? SW_TRUE : SW_FALSE;
        _scrollOffset = 0;
        _bLinesDirty  = SW_TRUE;
        StringUtil::wipeSecret( _pendingText );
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
            if ( codepoint < kConsoleFirstPrintableCodepoint || codepoint == kDeleteCodepoint )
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
        _console.appendNote( StringUtil::join( listCandidate, "  " ) );
    }

    bool DevConsoleController::validateConsoleActions( const InputMap& shellMap )
    {
        if ( _bShellMapChecked == SW_TRUE )
            return _bShellMapComplete == SW_TRUE;
        _bShellMapChecked  = SW_TRUE;
        _bShellMapComplete = SW_TRUE;
        // 이름은 이 한 번 검사에서 intern 해 둔다 — `update` 가 프레임마다 묻는다.
        _layerName = hashed_string( DefaultInputActions::Layer::kDevConsole );
        if ( shellMap.getDef().hasLayer( _layerName ) == false )
        {
            SW_LOG_ERROR_ID( "DevConsole.ShellInputMapNo", "Shell input map has no '%#' layer - the dev console cannot be opened with keys", DefaultInputActions::Layer::kDevConsole );
            _bShellMapComplete = SW_FALSE;
        }
        _listActionName.clear();
        for ( const utf8* const pActionName : DevConsoleActionRows::view( kDevConsoleActions ) )
        {
            _listActionName.push_back( hashed_string( pActionName ) );
            if ( shellMap.getDef().hasAction( _listActionName.back() ) )
                continue;
            SW_LOG_ERROR_ID( "DevConsole.ShellInputMapNo2", "Shell input map has no '%#' action - the dev console cannot be opened with keys", pActionName );
            _bShellMapComplete = SW_FALSE;
        }
        return _bShellMapComplete == SW_TRUE;
    }

    void DevConsoleController::scrollOutput( int32 lineDelta )
    {
        const int64 target = static_cast<int64>( _scrollOffset ) + lineDelta;
        _scrollOffset      = target > 0 ? static_cast<uint32>( target ) : 0;
        anchorScroll();
        _bLinesDirty = SW_TRUE;
    }

    void DevConsoleController::anchorScroll()
    {
        const uint64 appendedLineCount = _console.getAppendedLineCount();
        if ( _scrollOffset > 0 )
            _scrollOffset += static_cast<uint32>( appendedLineCount - _shownAppendedLineCount ); // 새 줄이 와도 보던 줄에 머문다
        _shownAppendedLineCount = appendedLineCount;
        const size_t lineCount  = _console.getOutput().size();
        const uint32 maxOffset  = lineCount > kVisibleOutputCount ? static_cast<uint32>( lineCount - kVisibleOutputCount ) : 0;
        _scrollOffset           = MathUtil::min( _scrollOffset, maxOffset );
    }

    void DevConsoleController::pollLog()
    {
        const bool bWanted = gv_devConsoleLog > 0;
        if ( bWanted != _logSubscription.isActive() )
        {
            if ( bWanted )
                _logSubscription = Logger::registerGlobalListener( SW_DELEGATE_METHOD( LogWrittenDelegate, &DevConsoleController::onLogWritten, this ) );
            else
                _logSubscription.reset();
        }
        vector<DevConsoleLine> listLog;
        {
            scoped_lock<mutex> lock{ _logMutex };
            listLog.swap( _listPendingLog );
        }
        for ( const DevConsoleLine& line : listLog )
        {
            _console.appendNote( line._text, line._bError == SW_TRUE );
        }
    }

    void DevConsoleController::onLogWritten( const LogEntry& entry )
    {
        const bool bProblem = entry._level == LogLevel::Error || entry._level == LogLevel::Warning;
        if ( gv_devConsoleLog < 2 && bProblem == false )
            return;
        // 콘솔이 남긴 명령 답(`> 명령 : 답`)은 이미 출력 줄에 있다.
        const string_view category = entry.getCategory();
        if ( category == "DevCommand" && StringUtil::startsWith( entry._message, "> " ) )
            return;
        DevConsoleLine line{};
        line._bError = bProblem ? SW_TRUE : SW_FALSE;
        if ( category.empty() == false )
        {
            line._text += '[';
            line._text += category;
            line._text += "] ";
        }
        line._text += entry._message;
        scoped_lock<mutex> lock{ _logMutex };
        VectorUtil::pushKeepingLast( _listPendingLog, std::move( line ), DevConsole::kMaxOutputCount );
    }

    void DevConsoleController::collectVisibleLines( vector<DevConsoleLine>& outListLine ) const
    {
        const vector<DevConsoleLine>& listOutput = _console.getOutput();
        const size_t                  hidden     = kVisibleOutputCount + _scrollOffset;
        const size_t                  first      = listOutput.size() > hidden ? listOutput.size() - hidden : 0;
        outListLine.clear();
        for ( size_t index = first; index < listOutput.size() && index < first + kVisibleOutputCount; ++index )
        {
            outListLine.push_back( listOutput[index] );
        }
        // 그리는 쪽(UI 글 위젯)은 글을 제 저장소에 담고 배치 캐시까지 만든다 — 비밀 인자는 가린 줄로 넘겨 거기에 닿지 않게 한다(암호 칸이 `*` 를 그리는 것과 같다).
        StringBuilder<constant::buffer::kMax256> inputLine;
        inputLine.appendFormat( "] %#_", _console.makeMaskedLine( _inputLine ) );
        if ( _scrollOffset > 0 )
            inputLine.appendFormat( "  (+%#)", _scrollOffset ); // 아래에 가려진 줄 수
        outListLine.push_back( DevConsoleLine{ inputLine.toString() } );
    }
} // namespace sw
