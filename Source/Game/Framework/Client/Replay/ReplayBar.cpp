#include "pch.h"

#include "Game/Framework/Client/Replay/ReplayBar.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/SliderWidget.h"
#include "Engine/UI/Widget/TextInputWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/World/Replay/ReplayFile.h"

#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"

#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct ReplayBarInternal
        {
            static constexpr const utf8* kScrub          = "Scrub";
            static constexpr const utf8* kTimeText       = "TimeText";
            static constexpr const utf8* kPlayPauseLabel = "PlayPauseLabel";
            static constexpr const utf8* kSpeedLabel     = "SpeedLabel";
            static constexpr const utf8* kFilePath       = "FilePath";
            static constexpr const utf8* kCommandPrefix  = "Replay."; ///< 막대 문서의 명령 글은 이 뒤에 명령 함수 이름을 붙인 것이다

            /** @brief 매 프레임 찾는 위젯 이름을 한 번에 intern 해 두는 표입니다(`hashed_string` 은 intern 표 번호라 constexpr 이 못 된다. 초기화 가드는 `get` 하나). */
            struct Names
            {
                hashed_string _scrub{ kScrub };
                hashed_string _timeText{ kTimeText };

                static const Names& get()
                {
                    static const Names s_names{};
                    return s_names;
                }
            };

            /** @brief 실패한 막대 조작의 까닭을 경고로 남깁니다. 조작은 사용자 입력이라 재생을 멈추지 않는다. */
            static void warnRefused( const utf8* pAction, const Error& error )
            {
                SW_LOG_WARNING_ID( "ReplayBar.ActionRefused", "Replay bar: could not %#: %#", pAction, error );
            }
        };
    } // namespace

    ReplayBar::ReplayBar()
        : _pReplay{ nullptr }
        , _scrubSubscription{}
        , _listCommandRegistration{}
        , _shownMin{ 0.0f }
        , _shownMax{ 0.0f }
        , _ticksPerFrame{ 1 }
        , _screen{}
        , _bOpen{ SW_FALSE }
        , _bPaused{ SW_FALSE }
        , _bSyncing{ SW_FALSE }
    {
    }

    ReplayBar::~ReplayBar()
    {
        close();
    }

    uint32 ReplayBar::findNextTicksPerFrame( uint32 ticksPerFrame )
    {
        uint32 next = 1;
        while ( next <= ticksPerFrame && next <= kMaxTicksPerFrame )
        {
            next *= 2;
        }
        return next > kMaxTicksPerFrame ? 1 : next;
    }

    bool ReplayBar::open( UISubsystem& ui, string_view documentPath, ReplaySubsystem& replay )
    {
        close();
        UIOwnedScreen   screen( ui, ui.openScreen<UIScreen>( documentPath ) );
        UIScreen* const pScreen = screen.find();
        if ( pScreen == nullptr )
            return false; // 문서 단계가 이유를 남겼다
        WidgetTree&   tree           = pScreen->getTree();
        SliderWidget* pScrub         = tree.findWidget<SliderWidget>( hashed_string( ReplayBarInternal::kScrub ) );
        const bool    bMissingWidget = pScrub == nullptr || tree.findWidget<TextWidget>( hashed_string( ReplayBarInternal::kTimeText ) ) == nullptr ||
                                       tree.findWidget<TextWidget>( hashed_string( ReplayBarInternal::kPlayPauseLabel ) ) == nullptr ||
                                       tree.findWidget<TextWidget>( hashed_string( ReplayBarInternal::kSpeedLabel ) ) == nullptr ||
                                       tree.findWidget<TextInputWidget>( hashed_string( ReplayBarInternal::kFilePath ) ) == nullptr;
        if ( bMissingWidget )
        {
            SW_LOG_ERROR_ID( "ReplayBar.MissingWidget", "Replay bar: '%#' needs a SliderWidget '%#', TextWidgets '%#', '%#' and '%#' and a TextInputWidget '%#'", string( documentPath ).c_str(),
                             ReplayBarInternal::kScrub, ReplayBarInternal::kTimeText, ReplayBarInternal::kPlayPauseLabel, ReplayBarInternal::kSpeedLabel, ReplayBarInternal::kFilePath );
            return false;
        }
        _pReplay                               = &replay;
        _screen                                = std::move( screen );
        _bOpen                                 = SW_TRUE;
        _bPaused                               = SW_FALSE;
        _shownMin                              = 0.0f;
        _shownMax                              = 0.0f;
        const ReplayPlayer* pPlayer            = replay.findPlayer();
        _ticksPerFrame                         = pPlayer != nullptr && pPlayer->getTicksPerFrame() > 0 ? pPlayer->getTicksPerFrame() : 1;
        _scrubSubscription                     = pScrub->getOnValueChanged().add( SW_DELEGATE_METHOD( Delegate<void( float32 )>, &ReplayBar::onScrub, this ) );
        const UICommandDelegate commandHandler = SW_DELEGATE_METHOD( UICommandDelegate, &ReplayBar::onCommand, this );
        _listCommandRegistration.clear(); // 닫기 단추(`dismiss`)로 닫힌 막대는 옛 등록을 쥔 채다
        StaticType()->forEachMethod( [this, pScreen, &commandHandler]( const FunctionInfo& function )
        {
            StringBuilder<constant::buffer::kMax64> command;
            command.appendFormat( "%#%#", ReplayBarInternal::kCommandPrefix, function._name.c_str() );
            _listCommandRegistration.push_back( pScreen->registerCommand( hashed_string( command.view() ), commandHandler ) );
        }, TypeInfo::Scope::Own );
        updateLabels();
        return true;
    }

    void ReplayBar::close()
    {
        if ( _bOpen == SW_FALSE )
            return;
        _scrubSubscription.reset();
        _listCommandRegistration.clear(); // 화면이 먼저 닫혔으면 이미 무효다
        markClosed();
    }

    void ReplayBar::markClosed()
    {
        // 막대가 건 일시정지는 막대와 함께 푼다. 닫힌 막대로는 다시 틀 수 없고 호스트도 이 재생에 막대를 다시 열지 않아, 두면 재생이 멈춘 채 남는다. 배속은 그대로 둔다.
        const bool bPlaying = _pReplay != nullptr && _pReplay->isPlaying();
        if ( _bPaused != SW_FALSE && bPlaying )
            (void)_pReplay->setPlaybackTicksPerFrame( _ticksPerFrame ); // 틀고 있으면 실패하지 않는다
        _screen.reset();
        _bOpen   = SW_FALSE;
        _bPaused = SW_FALSE;
    }

    void ReplayBar::update()
    {
        if ( _bOpen == SW_FALSE )
            return;
        UIScreen* pScreen = _screen.find();
        if ( pScreen == nullptr )
        {
            markClosed(); // 사용자가 뒤로 가기로 화면을 닫았다. 막대도 닫힌 것으로 친다
            return;
        }
        const ReplayBarInternal::Names& names   = ReplayBarInternal::Names::get();
        SliderWidget*                   pScrub  = pScreen->getTree().findWidget<SliderWidget>( names._scrub );
        TextWidget*                     pTime   = pScreen->getTree().findWidget<TextWidget>( names._timeText );
        const ReplayPlayer*             pPlayer = _pReplay->findPlayer();
        if ( pPlayer == nullptr )
        {
            if ( pTime != nullptr )
                pTime->setText( "-" );
            return;
        }
        const uint32 tick = pPlayer->getTick();
        if ( pScrub != nullptr )
        {
            const float32 minValue = static_cast<float32>( pPlayer->getFirstTick() );
            const float32 maxValue = static_cast<float32>( MathUtil::max( pPlayer->getEndTick(), pPlayer->getFirstTick() + 1 ) );
            _bSyncing              = SW_TRUE;
            if ( minValue != _shownMin || maxValue != _shownMax )
            {
                pScrub->setRange( minValue, maxValue, 1.0f );
                _shownMin = minValue;
                _shownMax = maxValue;
            }
            pScrub->setValue( static_cast<float32>( tick ) );
            _bSyncing = SW_FALSE;
        }
        if ( pTime != nullptr )
        {
            fixed_string<constant::buffer::kMax64> text;
            formatstring( text, "%.1f / %.1f s", pPlayer->findTimeAtTick( tick ).toSecondsFloat32(), pPlayer->findTimeAtTick( pPlayer->getEndTick() ).toSecondsFloat32() );
            pTime->setText( text.c_str() );
        }
    }

    void ReplayBar::onCommand( const hashed_string& command, Widget& /*source*/ )
    {
        // 등록한 글은 모두 `Replay.` 뒤에 이 형식의 반사 함수 이름을 붙인 것이다(`open`).
        const string_view   text     = command.view();
        const size_t        prefix   = string_view( ReplayBarInternal::kCommandPrefix ).size();
        const hashed_string function = text.size() > prefix ? hashed_string::findInterned( string_view( text.data() + prefix, text.size() - prefix ) ) : hashed_string{};
        if ( UIScreen::runCommand( *StaticType(), this, function ) == false )
            SW_LOG_ERROR_ID( "ReplayBar.CommandShape", "재생 막대의 명령 '%#' 을 부르지 못했습니다 — 막대의 명령 함수는 `FUNCTION() void 이름()` 꼴입니다", command.c_str() );
    }

    void ReplayBar::stepBack()
    {
        const ReplayPlayer* pPlayer = _pReplay->findPlayer();
        if ( pPlayer == nullptr )
            return;
        const uint32         target = pPlayer->findTickAtTime( pPlayer->findTimeAtTick( pPlayer->getTick() ) - Duration::fromSeconds( 1 ) );
        const expected<void> sought = _pReplay->seekPlayback( target );
        if ( sought.has_value() == false )
            ReplayBarInternal::warnRefused( "step back", sought.error() );
    }

    void ReplayBar::togglePause()
    {
        _bPaused = _bPaused == SW_FALSE ? SW_TRUE : SW_FALSE;
        applySpeed();
    }

    void ReplayBar::cycleSpeed()
    {
        _ticksPerFrame = findNextTicksPerFrame( _ticksPerFrame );
        applySpeed();
    }

    void ReplayBar::toggleFreeCamera()
    {
        const expected<void> switched = _pReplay->setFreeCamera( _pReplay->isFreeCamera() == false );
        if ( switched.has_value() == false )
            ReplayBarInternal::warnRefused( "switch the free camera", switched.error() );
    }

    void ReplayBar::onScrub( float32 value )
    {
        const bool bPlaying = _pReplay != nullptr && _pReplay->isPlaying();
        if ( _bSyncing != SW_FALSE || bPlaying == false )
            return;
        const expected<void> sought = _pReplay->seekPlayback( static_cast<uint32>( MathUtil::max( MathUtil::round( value ), 0.0f ) ) );
        if ( sought.has_value() == false )
            ReplayBarInternal::warnRefused( "seek", sought.error() );
    }

    void ReplayBar::loadFromPath()
    {
        UIScreen* const              pScreen = _screen.find();
        const TextInputWidget* const pInput  = pScreen != nullptr ? pScreen->getTree().findWidget<TextInputWidget>( hashed_string( ReplayBarInternal::kFilePath ) ) : nullptr;
        if ( pInput == nullptr )
            return;
        const string&                text = pInput->getText();
        const optional<AbsolutePath> path = AbsolutePath::tryMake( string_view( text.c_str(), text.size() ) );
        if ( path.has_value() == false )
        {
            ReplayBarInternal::warnRefused( "load", Error{ Error::Type::InvalidArgument, "the file path is not absolute", text.c_str() } );
            return;
        }
        expected<ReplayFile> file = ReplaySubsystem::readFile( *path );
        if ( file.has_value() == false )
        {
            ReplayBarInternal::warnRefused( "load", file.error() );
            return;
        }
        const expected<void> started = _pReplay->startPlayback( std::move( *file ) );
        if ( started.has_value() == false )
        {
            ReplayBarInternal::warnRefused( "play", started.error() );
            return;
        }
        applySpeed();
    }

    void ReplayBar::applySpeed()
    {
        if ( _pReplay->isPlaying() )
            (void)_pReplay->setPlaybackTicksPerFrame( _bPaused != SW_FALSE ? 0 : _ticksPerFrame ); // 틀고 있으면 실패하지 않는다
        updateLabels();
    }

    void ReplayBar::updateLabels()
    {
        UIScreen* pScreen = _screen.find();
        if ( pScreen == nullptr )
            return;
        TextWidget* pPauseLabel = pScreen->getTree().findWidget<TextWidget>( hashed_string( ReplayBarInternal::kPlayPauseLabel ) );
        if ( pPauseLabel != nullptr )
            pPauseLabel->setText( _bPaused != SW_FALSE ? SW_LOCKEYREF( "ReplayBar", "Play" ) : SW_LOCKEYREF( "ReplayBar", "Pause" ) );
        TextWidget* pSpeedLabel = pScreen->getTree().findWidget<TextWidget>( hashed_string( ReplayBarInternal::kSpeedLabel ) );
        if ( pSpeedLabel != nullptr )
        {
            fixed_string<constant::buffer::kMax64> text;
            formatstring( text, "x%#", _ticksPerFrame );
            pSpeedLabel->setText( text.c_str() );
        }
    }
} // namespace sw
