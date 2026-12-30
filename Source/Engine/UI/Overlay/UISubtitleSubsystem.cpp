#include "pch.h"

#include "Engine/UI/Overlay/UISubtitleSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioPublishedState.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Style/WidgetStyle.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/BorderPanel.h"
#include "Engine/UI/Widget/TextWidget.h"

namespace sw
{
    namespace
    {
        struct UISubtitleSubsystemInternal
        {
            /** @brief 배치 폭을 넘었다고 보는 여유(UI 단위)입니다. 글리프 가장자리의 반올림을 넘침으로 세지 않는다. */
            static constexpr float32 kOverflowSlack = 0.5f;

            /** @brief 줄 슬롯 하나의 위젯입니다(문서의 `Line<n>` 바탕 · `Speaker<n>` 화자 · `Text<n>` 글). */
            struct SlotWidgets
            {
                BorderPanel* _pBack{ nullptr };
                TextWidget*  _pSpeaker{ nullptr };
                TextWidget*  _pText{ nullptr };

                bool isComplete() const { return _pBack != nullptr && _pSpeaker != nullptr && _pText != nullptr; }
            };

            /** @brief 슬롯 하나의 이름 수입니다(`Line<n>` · `Speaker<n>` · `Text<n>`). `_listSlotName` 은 슬롯마다 이 순서로 잇는다. */
            static constexpr uint32 kSlotNameCount = 3;

            /** @brief `<prefix><slot>` 이름을 `outList` 뒤에 붙입니다(해시는 이때 한 번만 센다). */
            static void appendSlotName( vector<hashed_string>& outList, const utf8* pPrefix, uint32 slot )
            {
                StringBuilder<constant::buffer::kMax64> name;
                name.appendFormat( "%#%#", pPrefix, slot );
                outList.push_back( hashed_string( name.c_str() ) );
            }

            /** @brief @p tree 에서 줄 슬롯의 위젯을 찾습니다. @p pSlotName 은 그 슬롯의 이름 셋(`_listSlotName` 의 `slot * kSlotNameCount` 부터)입니다. 없는 칸은 nullptr 입니다. */
            static SlotWidgets findSlot( const WidgetTree& tree, const hashed_string* pSlotName )
            {
                return SlotWidgets{ tree.findWidget<BorderPanel>( pSlotName[0] ), tree.findWidget<TextWidget>( pSlotName[1] ), tree.findWidget<TextWidget>( pSlotName[2] ) };
            }
        };
    } // namespace

    UISubtitleSubsystem::UISubtitleSubsystem()
        : _subtitleSink{ *this }
        , _config{}
        , _listSlotName{}
        , _pUI{ nullptr }
        , _updateSubscription{}
        , _listActive{}
        , _listQueued{}
        , _authoredBackground{}
        , _authoredTextFontSize{ 0.0f }
        , _authoredSpeakerFontSize{ 0.0f }
        , _screen{}
        , _lineIDAllocator{}
        , _bGamePaused{ SW_FALSE }
    {
    }

    UISubtitleSubsystem::~UISubtitleSubsystem() = default;

    SubsystemInitResult UISubtitleSubsystem::initializeSubsystem()
    {
        // 표시 규칙은 엔진 설정이 정한다 — 없으면(설정 파일에 `_subtitles` 가 없다) 코드 값으로 대신하지 않고 기동을 멈춘다.
        if ( configure( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._subtitles ) == false )
            return SubsystemInitResult::Failed;
        _pUI                = &engine::EngineScopeUtil::getSubsystem<UISubsystem>();
        _updateSubscription = _pUI->onUpdateBeforeScreens().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &UISubtitleSubsystem::update, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void UISubtitleSubsystem::shutdownSubsystem()
    {
        _updateSubscription.reset();
        clear(); // 화면 스택이 아직 있다(이것이 먼저 내려간다) — 연 화면을 닫는다
        _pUI = nullptr;
    }

    span<const utf8* const> UISubtitleSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { UISubsystem::kSubsystemName };
        return kArrDependency;
    }

    bool UISubtitleSubsystem::configure( const SubtitleSettings& config )
    {
        bool bValid = config._maxVisibleLineCount > 0 && config._minDisplay > Duration::zero() && config._readingPerCharacter > Duration::zero();
        for ( const float32 scale : config._arrSizeScale )
        {
            bValid = bValid && scale > 0.0f;
        }
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "UISubtitle.InvalidConfig",
                             "EngineConfig _subtitles: _maxVisibleLineCount, _minDisplay, _readingPerCharacter and every _arrSizeScale must be > 0 "
                             "(lines %#, min %# s, per character %# s, scales %# %# %#)",
                             config._maxVisibleLineCount, config._minDisplay.toSeconds(), config._readingPerCharacter.toSeconds(), config._arrSizeScale[0], config._arrSizeScale[1], config._arrSizeScale[2] );
            return false;
        }
        _config = config;
        _listSlotName.clear();
        for ( uint32 slot = 0; slot < _config._maxVisibleLineCount; ++slot )
        {
            UISubtitleSubsystemInternal::appendSlotName( _listSlotName, "Line", slot );
            UISubtitleSubsystemInternal::appendSlotName( _listSlotName, "Speaker", slot );
            UISubtitleSubsystemInternal::appendSlotName( _listSlotName, "Text", slot );
        }
        return true;
    }

    uint32 UISubtitleSubsystem::post( string_view speaker, string_view text, Duration durationSeconds )
    {
        SW_ASSERT( _config._maxVisibleLineCount > 0 ); // `configure` 전에 올리면 규칙 없이 시간을 정한다 — 기동 순서 결함
        Line line{};
        line._speaker  = string{ speaker };
        line._text     = string{ text };
        line._duration = durationSeconds > Duration::zero() ? durationSeconds : computeReadingSeconds( LocalizedText::resolveNow( text ) ); // 읽는 시간은 보이는 글의 길이다
        line._remaining.start( line._duration );
        if ( _textFilter.isBound() )
        {
            string shown = LocalizedText::resolveNow( text );
            if ( _textFilter( shown ) )
                line._text = std::move( shown ); // 가린 글은 푼 글이라 언어를 바꿔도 그대로다
        }
        line._id = _lineIDAllocator.allocate();
        _listQueued.push_back( std::move( line ) );
        return _listQueued.back()._id;
    }

    void UISubtitleSubsystem::remove( uint32 lineID )
    {
        const auto matches = [lineID]( const Line& line )
        { return line._id == lineID; };
        VectorUtil::removeIf( _listActive, matches );
        VectorUtil::removeIf( _listQueued, matches );
    }

    void UISubtitleSubsystem::pullAudioCues()
    {
        AudioSubsystem* const pAudio  = engine::EngineScopeUtil::findSubsystem<AudioSubsystem>();
        AudioEngine* const    pEngine = pAudio != nullptr && pAudio->isInitialized() ? &pAudio->getEngine() : nullptr;
        if ( pEngine != nullptr )
        {
            vector<AudioSubtitleCue> listCue;
            pEngine->takeSubtitleCues( listCue );
            postAudioCues( listCue );
        }
        refreshVoiceState( pEngine );
    }

    void UISubtitleSubsystem::postAudioCues( const vector<AudioSubtitleCue>& listCue )
    {
        for ( const AudioSubtitleCue& cue : listCue )
        {
            // 키는 `Namespace.Key` 이다 — 메시지로 들어 그릴 때 풀리고, 표에 없으면 빠진 키로 알리며 키가 보인다.
            (void)post( cue._speakerKey.empty() ? string{} : LocalizedMessage( cue._speakerKey.c_str() ).str(), LocalizedMessage( cue._textKey.c_str() ).str() );
            // 신호는 보이스를 얻은 클립만 낸다 — 다음 `refreshVoiceState` 까지는 나는 중으로 둔다.
            _listQueued.back()._voicePlayingID   = cue._playingID;
            _listQueued.back()._bVoicePlaying    = cue._playingID.isValid();
            _listQueued.back()._bRunsInGamePause = cue._bPlaysInGamePause;
        }
    }

    void UISubtitleSubsystem::refreshVoiceState( const AudioEngine* pAudio )
    {
        for ( vector<Line>* pList : { &_listActive, &_listQueued } )
        {
            for ( Line& line : *pList )
            {
                // 오디오가 내려갔으면(장치 · 서비스 없음) 아무 음성도 나지 않는다 — 줄이 영원히 남지 않게 시간만 따른다.
                line._bVoicePlaying = line._voicePlayingID.isValid() && pAudio != nullptr && pAudio->isPlaying( line._voicePlayingID );
            }
        }
    }

    void UISubtitleSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Ended )
            clear();
    }

    const utf8* UISubtitleSubsystem::findGameInstanceStateName() const
    {
        return _listActive.empty() && _listQueued.empty() ? nullptr : "subtitles";
    }

    void UISubtitleSubsystem::clear()
    {
        _listActive.clear();
        _listQueued.clear();
        _screen.reset();
    }

    void UISubtitleSubsystem::update( RealSeconds unscaledDeltaTime )
    {
        pullAudioCues();
        // 1) 시간: 게임이 멈추면 게임 소리 · 시퀀스와 같이 선다(실제 시간으로 흐르면 다시 시작한 뒤 줄이 소리보다 먼저 사라진다). 설정이 꺼져 있어도 흐른다(켜면 지금 줄부터 보인다). 음성이 나는 줄은 시간이 다 돼도 남는다.
        for ( Line& line : _listActive )
        {
            if ( _bGamePaused == SW_FALSE || line._bRunsInGamePause )
                (void)line._remaining.update( unscaledDeltaTime ); // 내릴지는 음성과 함께 아래에서 본다
        }
        VectorUtil::removeIf( _listActive, []( const Line& line )
        { return line._remaining.isActive() == false && line._bVoicePlaying == false; } );
        // 2) 대기열: 자리가 나면 먼저 온 줄부터 올린다. 시간은 보이기 시작한 이 프레임부터 센다.
        while ( _listActive.size() < _config._maxVisibleLineCount && _listQueued.empty() == false )
        {
            _listActive.push_back( std::move( _listQueued.front() ) );
            _listQueued.erase( _listQueued.begin() );
        }

        // 3) 화면: 켜져 있고 줄이 있을 때만 연다.
        const bool bShow = gv_subtitles && _listActive.empty() == false;
        if ( bShow == false )
        {
            _screen.reset();
            return;
        }
        UIScreen* pScreen = getOrCreateScreen();
        if ( pScreen == nullptr )
            return;
        const float32 sizeScale         = computeSizeScale( gv_subtitleSize );
        const float32 backgroundOpacity = gv_subtitleBackgroundOpacity; // 0..1 은 정의가 지킨다
        for ( uint32 slot = 0; slot < _config._maxVisibleLineCount; ++slot )
        {
            applySlot( *pScreen, slot, slot < _listActive.size() ? &_listActive[slot] : nullptr, sizeScale, backgroundOpacity );
        }
    }

    Duration UISubtitleSubsystem::computeReadingSeconds( string_view text ) const
    {
        return MathUtil::max( _config._minDisplay, _config._readingPerCharacter * static_cast<int64>( StringUtil::countCodepoints( text ) ) );
    }

    float32 UISubtitleSubsystem::computeSizeScale( int32 sizeSetting ) const
    {
        constexpr int32 kLast = static_cast<int32>( SubtitleSettings::kSizeSettingCount ) - 1;
        return _config._arrSizeScale[static_cast<size_t>( MathUtil::clamp( sizeSetting, 0, kLast ) )];
    }

    UISubtitleSubsystem::LayoutReport UISubtitleSubsystem::makeLayoutReport() const
    {
        using Internal = UISubtitleSubsystemInternal;
        LayoutReport    report;
        const UIScreen* pScreen = _screen.find();
        if ( pScreen == nullptr )
            return report;
        const WidgetTree& tree          = pScreen->getTree();
        const float32     viewportWidth = _pUI->getViewport()._size._x;
        const uint32      visibleCount  = MathUtil::min( static_cast<uint32>( _listActive.size() ), _config._maxVisibleLineCount );
        for ( uint32 slot = 0; slot < visibleCount; ++slot )
        {
            const Internal::SlotWidgets slotWidgets = Internal::findSlot( tree, &_listSlotName[size_t{ slot } * Internal::kSlotNameCount] );
            const BorderPanel*          pBack       = slotWidgets._pBack;
            const TextWidget*           pText       = slotWidgets._pText;
            if ( pBack == nullptr || pText == nullptr )
                continue;
            const TextLayoutResult& layout  = pText->getLastLayout();
            const WidgetGeometry&   textBox = pText->getGeometry();
            const WidgetGeometry&   lineBox = pBack->getGeometry();
            // 텍스트는 픽셀 맞춤 여유(물리 픽셀 하나)만큼 상자를 넘어 놓일 수 있다(TextWidget::computeSnapSlack) — 그만큼은 넘침이 아니다.
            const float32 textSlack     = Internal::kOverflowSlack + TextWidget::computeSnapSlack( textBox._size._x, _pUI->getViewport()._uiScale );
            const bool    bTextWider    = layout._size._x > textBox._size._x + textSlack;
            const bool    bOffScreen    = lineBox._position._x < -Internal::kOverflowSlack || lineBox._position._x + lineBox._size._x > viewportWidth + Internal::kOverflowSlack;
            report._bOverflow           = report._bOverflow || layout._bTruncated == SW_TRUE || bTextWider || bOffScreen;
            report._maxWrappedLineCount = MathUtil::max( report._maxWrappedLineCount, static_cast<uint32>( layout._listLine.size() ) );
            report._newestTextFontSize  = pText->getTextStyle()._fontSize;
            // 위젯 자기 값에는 시트가 정한 글꼴이 없다 — 칠하기와 같은 규칙으로 고른다.
            report._newestTextFontFamily = UIComputedStyle::pick<&WidgetStyle::_font>( pText->getComputedStyle(), pText->getTextStyle()._font )._family;
        }
        return report;
    }

    UIScreen* UISubtitleSubsystem::getOrCreateScreen()
    {
        using Internal                = UISubtitleSubsystemInternal;
        const UIScreenHandle previous = _screen.getHandle();
        UIScreen*            pScreen  = _screen.getOrCreate( *_pUI, _pUI->getEngineDefaultAssets()._uiSubtitles.get() );
        if ( pScreen == nullptr || pScreen->getHandle() == previous )
            return pScreen;
        // 새로 열었다 — 설정이 정한 줄 수만큼 자리(`Line<n>` · `Speaker<n>` · `Text<n>`)가 있어야 한다. 모자라면 쌓인 줄이 말없이 사라진다.
        const WidgetTree& tree = pScreen->getTree();
        for ( uint32 slot = 0; slot < _config._maxVisibleLineCount; ++slot )
        {
            if ( Internal::findSlot( tree, &_listSlotName[size_t{ slot } * Internal::kSlotNameCount] ).isComplete() == false )
            {
                SW_LOG_ERROR_ID( "UISubtitle.SubtitleScreenLacksLineSlot", "[UI] Subtitle screen '%#' lacks Line%# / Speaker%# / Text%# for %# visible lines (EngineConfig _subtitles) - subtitles are not shown",
                                 _pUI->getEngineDefaultAssets()._uiSubtitles.get().c_str(), slot, slot, slot, _config._maxVisibleLineCount );
                _screen.markFailed();
                return nullptr;
            }
        }
        // 문서에 적힌 크기와 바탕이 기준이다(설정이 곱하고 알파를 바꾼다). 슬롯 0 의 값을 모든 슬롯에 쓴다.
        const Internal::SlotWidgets first = Internal::findSlot( tree, _listSlotName.data() );
        _authoredBackground               = first._pBack->getBackground();
        _authoredSpeakerFontSize          = first._pSpeaker->getTextStyle()._fontSize;
        _authoredTextFontSize             = first._pText->getTextStyle()._fontSize;
        return pScreen;
    }

    void UISubtitleSubsystem::applySlot( UIScreen& screen, uint32 slot, const Line* pLine, float32 sizeScale, float32 backgroundOpacity )
    {
        const UISubtitleSubsystemInternal::SlotWidgets slotWidgets = UISubtitleSubsystemInternal::findSlot( screen.getTree(), &_listSlotName[size_t{ slot } * UISubtitleSubsystemInternal::kSlotNameCount] );
        if ( slotWidgets.isComplete() == false )
            return;
        BorderPanel* pBack = slotWidgets._pBack;
        TextWidget*  pName = slotWidgets._pSpeaker;
        TextWidget*  pText = slotWidgets._pText;
        if ( pLine == nullptr )
        {
            pBack->setVisibility( WidgetVisibility::Collapsed );
            return;
        }
        pBack->setVisibility( WidgetVisibility::HitTestInvisible );

        UIBrush background   = _authoredBackground;
        background._color._w = backgroundOpacity;
        if ( background._color != pBack->getBackground()._color )
            pBack->setBackground( background );

        pName->setVisibility( UIViewModel::toHUDVisibility( pLine->_speaker.empty() == false ) );
        pName->setText( pLine->_speaker );
        pText->setText( pLine->_text );
        TextLayoutStyle nameStyle = pName->getTextStyle();
        if ( nameStyle._fontSize != _authoredSpeakerFontSize * sizeScale )
        {
            nameStyle._fontSize = _authoredSpeakerFontSize * sizeScale;
            pName->setTextStyle( nameStyle );
        }
        TextLayoutStyle textStyle = pText->getTextStyle();
        if ( textStyle._fontSize != _authoredTextFontSize * sizeScale )
        {
            textStyle._fontSize = _authoredTextFontSize * sizeScale;
            pText->setTextStyle( textStyle );
        }
    }

    SW_ENGINE_SUBSYSTEM( UISubtitleSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        UISubtitleSubsystem&        service  = scope.emplaceSubsystem<UISubtitleSubsystem>();
        [[maybe_unused]] const bool bExposed = scope.exposeMember<ISubtitleSink>( service, service.getSubtitleSink() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
