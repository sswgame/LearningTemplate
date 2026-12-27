#include "pch.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"

#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/CalendarDate.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/UI/Interface/ISubtitleSink.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    namespace
    {
        struct ContentRatingSubsystemInternal
        {
            static constexpr const utf8* kProfileSlot         = "rating/profile";
            static constexpr uint32      kProfileVersion      = 0;
            static constexpr int64       kMaxStepMilliseconds = 5000; ///< 절전 · 디버거 정지는 이용 시간에 세지 않는다
            static constexpr int32       kSaveIntervalSeconds = 60;
            static constexpr const utf8* kPlayTimeRule        = "play.minutesPerDay";
            static constexpr const utf8* kProfanityRule       = "content.profanity";
            static constexpr const utf8* kVoiceMuteParameter  = "ContentVoiceMute"; ///< 욕설 음성 이벤트가 볼륨 곡선을 잇는 오디오 파라미터

            static int64 getUnixSeconds() { return DeterministicRunUtil::nowUnixMilliseconds().toSeconds(); }
            static bool  isASCIIWord( utf8 c ) { return CharUtil::isLower( c ) || CharUtil::isDigit( c ); }
        };
    } // namespace

    ContentRatingSubsystem::ContentRatingSubsystem( LocalStoreSubsystem& localStore, const GameSettings& settings )
        : _localStore{ localStore }
        , _settings{ settings }
        , _pCatalog{}
        , _profile{}
        , _loadSubscription{}
        , _saveSubscription{}
        , _bLoadRequested{ SW_FALSE }
        , _bPlayTimeExceeded{ SW_FALSE }
        , _bVoiceMuted{ SW_FALSE }
    {
    }

    ContentRatingSubsystem::~ContentRatingSubsystem() = default;

    SubsystemInitResult ContentRatingSubsystem::initializeSubsystem()
    {
        if ( _settings._contentRating.isSet() == false )
            return SubsystemInitResult::Succeeded;                                                           // 등급을 두지 않는 게임이다
        _pCatalog = SharedAssetCache<ContentRuleCatalog>::acquireRetained( _settings._contentRating.get() ); // 인스턴스가 다시 설 때 파일이 그대로면 다시 읽지 않는다
        if ( _pCatalog != nullptr )
            return SubsystemInitResult::Succeeded;
        // 제한 없이 돌면 등급이 조용히 꺼진다 — 기동을 멈춘다
        SW_LOG_ERROR_ID( "ContentRating.CatalogNotRead", "연령 등급 카탈로그 '%#' 을 읽지 못했다(gamesettings contentRating)", _settings._contentRating.c_str() );
        return SubsystemInitResult::Failed;
    }

    bool ContentRatingSubsystem::isAllowed( const hashed_string& ruleID )
    {
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        if ( pRating == nullptr )
            return true;
        const optional<int32> value = pRating->readRule( ruleID );
        return value.has_value() == false || *value != 0;
    }

    int32 ContentRatingSubsystem::computeRuleAge( const ContentRuleDef& rule )
    {
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        if ( pRating == nullptr )
            return MathUtil::kMaxInt32;
        if ( rule._bPlayerAge == false )
            return pRating->getAllowedAge();
        int32 age = pRating->_profile.getPlayerAge();
        if ( age == ContentAgeProfile::kUnknown )
            age = rule._ageWhenUnknown;
        return age == ContentAgeProfile::kUnknown ? MathUtil::kMaxInt32 : age;
    }

    void ContentRatingSubsystem::update()
    {
        using Internal = ContentRatingSubsystemInternal;
        if ( _bLoadRequested == SW_FALSE )
        {
            _bLoadRequested   = SW_TRUE;
            _loadSubscription = _localStore.submitRead( Internal::kProfileSlot, LocalStoreSeal::Authenticated,
                                                        SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &ContentRatingSubsystem::onLoaded, this ) );
            // 대화 · 시퀀서 자막의 욕설 가리기. 화면이 없는 호스트에는 창구가 없다.
            ISubtitleSink* const pSubtitles = game::findSubsystem<ISubtitleSink>();
            if ( pSubtitles != nullptr )
                pSubtitles->setTextFilter( SW_DELEGATE_METHOD( ISubtitleSink::TextFilter, &ContentRatingSubsystem::maskProfanity, this ) );
        }
        sendVoiceMute();
        const int64 now         = DeterministicRunUtil::nowUnixMilliseconds().count();
        const int64 elapsed     = _lastUpdateMilliseconds == 0 ? 0 : MathUtil::clamp( now - _lastUpdateMilliseconds, int64{ 0 }, Internal::kMaxStepMilliseconds );
        _lastUpdateMilliseconds = now;
        _pendingMilliseconds += static_cast<int32>( elapsed );
        constexpr int32 kMillisecondsPerSecond = static_cast<int32>( constant::time::kMillisecondsPerSecond );
        const int32     seconds                = _pendingMilliseconds / kMillisecondsPerSecond;
        if ( seconds == 0 )
            return;
        _pendingMilliseconds -= seconds * kMillisecondsPerSecond;
        addPlaySeconds( seconds );
    }

    void ContentRatingSubsystem::addPlaySeconds( int32 seconds )
    {
        _profile.addPlaySeconds( ContentRatingSubsystemInternal::getUnixSeconds() / constant::time::kSecondsPerDay, seconds );
        _unsavedSeconds += seconds;
        if ( _unsavedSeconds >= ContentRatingSubsystemInternal::kSaveIntervalSeconds )
            save();
        refreshPlayTime();
    }

    void ContentRatingSubsystem::sendVoiceMute()
    {
        const optional<int32> allowed = readRule( hashed_string( ContentRatingSubsystemInternal::kProfanityRule ) );
        _bVoiceMuted                  = allowed.has_value() && *allowed == 0 ? SW_TRUE : SW_FALSE;
        // 프레임마다 보낸다 — 오디오가 라이브러리를 다시 세우면 파라미터가 기본값으로 돌아간다. 화면 없는 호스트에는 창구가 없다
        if ( ISoundPlayer* const pPlayer = game::findSubsystem<ISoundPlayer>() )
            pPlayer->setParameter( hashed_string( ContentRatingSubsystemInternal::kVoiceMuteParameter ), _bVoiceMuted == SW_TRUE ? 1.0f : 0.0f );
    }

    void ContentRatingSubsystem::refreshPlayTime()
    {
        const optional<int32> minutes   = readRule( hashed_string( ContentRatingSubsystemInternal::kPlayTimeRule ) );
        const bool            bExceeded = minutes.has_value() && _profile._playSeconds >= ( *minutes + _profile._extraMinutes ) * constant::time::kSecondsPerMinute;
        _bPlayTimeExceeded              = bExceeded ? SW_TRUE : SW_FALSE;
    }

    int32 ContentRatingSubsystem::readValue( const hashed_string& ruleID ) const
    {
        return readRule( ruleID ).value_or( ContentAgeProfile::kUnknown );
    }

    void ContentRatingSubsystem::stopSubsystem()
    {
        ISubtitleSink* const pSubtitles = game::findSubsystem<ISubtitleSink>();
        if ( pSubtitles != nullptr )
            pSubtitles->setTextFilter( ISubtitleSink::TextFilter{} ); // 엔진 자막 화면이 이 객체보다 오래 산다

        // 저장소보다 늦게 서서 먼저 멈춘다 — 남은 이용 시간을 저장소가 비우기 전에 맡긴다
        if ( _unsavedSeconds > 0 )
            save();
    }

    optional<int32> ContentRatingSubsystem::readRule( const hashed_string& ruleID ) const
    {
        const ContentRuleCatalog* const pCatalog = findCatalog();
        const ContentRuleDef* const     pRule    = pCatalog != nullptr ? pCatalog->find( ruleID ) : nullptr;
        if ( pRule == nullptr )
            return nullopt;
        return pRule->limitValue( pRule->_defaultValue, computeRuleAge( *pRule ) );
    }

    int32 ContentRatingSubsystem::getAllowedAge() const
    {
        const ContentRuleCatalog* const pCatalog = findCatalog();
        if ( pCatalog == nullptr )
            return MathUtil::kMaxInt32;
        return ContentRegionRating::computeAllowedAge( pCatalog->getRatings(), pCatalog->getPolicy()._defaultRegion, _profile._band, _profile._lockAge );
    }

    ContentRatingPolicy ContentRatingSubsystem::getPolicy() const
    {
        const ContentRuleCatalog* const pCatalog = findCatalog();
        return pCatalog != nullptr ? pCatalog->getPolicy() : ContentRatingPolicy{};
    }

    bool ContentRatingSubsystem::submitBirthDate( int32 birthYear, int32 birthMonth )
    {
        const ContentRuleCatalog* const pCatalog = findCatalog();
        if ( pCatalog == nullptr )
            return false;
        const CalendarDate today = CalendarDate::fromUnixDays( ContentRatingSubsystemInternal::getUnixSeconds() / constant::time::kSecondsPerDay );
        if ( _profile.submitBirthDate( birthYear, birthMonth, today, pCatalog->getBands() ) == false )
            return false;
        save();
        _profileChangedMulticast.broadcast();
        return true;
    }

    bool ContentRatingSubsystem::setParentalPin( string_view oldPin, string_view newPin )
    {
        INetSecurityProvider* const pProvider = game::findSubsystem<INetSecurityProvider>();
        if ( pProvider == nullptr )
            return false;
        const bool bSet = _profile.setPin( *pProvider, oldPin, newPin, getPolicy(), ContentRatingSubsystemInternal::getUnixSeconds() );
        save(); // 틀린 옛 PIN 의 횟수 · 잠금도 남긴다
        return bSet;
    }

    bool ContentRatingSubsystem::setParentalLimit( string_view pin, int32 age )
    {
        INetSecurityProvider* const pProvider = game::findSubsystem<INetSecurityProvider>();
        if ( pProvider == nullptr || age < ContentAgeProfile::kUnknown )
            return false;
        const bool bVerified = _profile.verifyPin( *pProvider, pin, getPolicy(), ContentRatingSubsystemInternal::getUnixSeconds() );
        const bool bLower    = age != ContentAgeProfile::kUnknown && ( _profile._lockAge == ContentAgeProfile::kUnknown || age <= _profile._lockAge );
        const bool bAllowed  = bVerified && ( bLower || _profile._bTrustedPin );
        if ( bAllowed )
            _profile._lockAge = age;
        save();
        _profileChangedMulticast.broadcast();
        return bAllowed;
    }

    bool ContentRatingSubsystem::resetAgeAnswer( string_view pin )
    {
        const bool bAllowed = verifyTrustedPin( pin );
        if ( bAllowed )
            _profile._band = ContentAgeProfile::kUnknown;
        save();
        _profileChangedMulticast.broadcast();
        return bAllowed;
    }

    bool ContentRatingSubsystem::extendPlayTime( string_view pin )
    {
        const bool bAllowed = verifyTrustedPin( pin );
        if ( bAllowed )
            _profile._extraMinutes += getPolicy()._playTimeExtensionMinutes;
        save();
        refreshPlayTime();
        return bAllowed;
    }

    bool ContentRatingSubsystem::maskProfanity( string& inoutText )
    {
        const optional<int32> allowed = readRule( hashed_string( ContentRatingSubsystemInternal::kProfanityRule ) );
        if ( allowed.has_value() == false || *allowed != 0 )
            return false;
        return maskWords( inoutText, findCatalog()->getProfanity() );
    }

    bool ContentRatingSubsystem::maskWords( string& inoutText, const vector<ContentProfanityWord>& listWord )
    {
        // ASCII 는 대소문자를 가리지 않는다(toLower 는 바이트 수를 바꾸지 않는다)
        const string  lowered = StringUtil::toLower( inoutText.c_str() );
        vector<uint8> masked( lowered.size(), uint8{ SW_FALSE } );
        bool          bChanged = false;
        for ( const ContentProfanityWord& word : listWord )
        {
            const string needle = StringUtil::toLower( word._word.c_str() );
            if ( needle.empty() )
                continue;
            for ( size_t at = lowered.find( needle ); at != string::npos; at = lowered.find( needle, at + needle.size() ) )
            {
                const size_t end = at + needle.size();
                // 영어 낱말은 낱말 경계에서만 가린다("hello" 의 "hell" 은 남긴다). 한국어는 조사가 붙어 경계를 보지 않는다
                const bool bInsideBefore = at > 0 && ContentRatingSubsystemInternal::isASCIIWord( lowered[at - 1] );
                const bool bInsideAfter  = end < lowered.size() && ContentRatingSubsystemInternal::isASCIIWord( lowered[end] );
                const bool bInsideWord   = bInsideBefore || bInsideAfter;
                if ( ContentRatingSubsystemInternal::isASCIIWord( needle[0] ) && bInsideWord )
                    continue;
                for ( size_t index = at; index < end; ++index )
                {
                    masked[index] = SW_TRUE;
                }
                bChanged = true;
            }
        }
        if ( bChanged == false )
            return false;
        // 가린 글자(코드 포인트)마다 `*` 하나
        string result;
        for ( size_t index = 0; index < inoutText.size(); ++index )
        {
            const bool bContinuation = CharUtil::isUTF8Continuation( inoutText[index] );
            if ( masked[index] == SW_FALSE )
                result.push_back( inoutText[index] );
            else if ( bContinuation == false )
                result.push_back( '*' );
        }
        inoutText = std::move( result );
        return true;
    }

    void ContentRatingSubsystem::resetProfile()
    {
        _loadSubscription = Subscription{}; // 아직 안 온 읽기가 지운 기록을 되살리지 않는다
        _profile          = ContentAgeProfile{};
        save();
        refreshPlayTime();
        _profileChangedMulticast.broadcast();
    }

    const ContentRuleCatalog* ContentRatingSubsystem::findCatalog() const
    {
        return _pCatalog != nullptr ? &*_pCatalog : nullptr;
    }

    bool ContentRatingSubsystem::verifyTrustedPin( string_view pin )
    {
        INetSecurityProvider* const pProvider = game::findSubsystem<INetSecurityProvider>();
        if ( pProvider == nullptr )
            return false;
        const bool bVerified = _profile.verifyPin( *pProvider, pin, getPolicy(), ContentRatingSubsystemInternal::getUnixSeconds() );
        return bVerified && _profile._bTrustedPin;
    }

    void ContentRatingSubsystem::save()
    {
        _unsavedSeconds            = 0;
        const string          text = _profile.serialize();
        vector<uint8>         bytes( reinterpret_cast<const uint8*>( text.data() ), reinterpret_cast<const uint8*>( text.data() ) + text.size() );
        LocalStoreWriteParams params{};
        params._formatVersion = ContentRatingSubsystemInternal::kProfileVersion;
        params._seal          = LocalStoreSeal::Authenticated;
        _saveSubscription     = _localStore.submitWrite( ContentRatingSubsystemInternal::kProfileSlot, std::move( bytes ), params,
                                                         SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &ContentRatingSubsystem::onSaved, this ) );
    }

    void ContentRatingSubsystem::onLoaded( const LocalStoreCompletion& completion )
    {
        if ( completion._result == LocalStoreResult::NotFound )
            return;
        const string_view text( reinterpret_cast<const utf8*>( completion._bytes.data() ), completion._bytes.size() );
        const bool        bRead = completion._result == LocalStoreResult::Ok && _profile.deserialize( text );
        if ( bRead == false )
        {
            // 고친 기록은 가장 낮은 구간으로 친다 — 파일을 망가뜨려 제한을 푸는 길을 막는다
            _profile       = ContentAgeProfile{};
            _profile._band = 0;
            SW_LOG_WARNING_ID( "ContentRating.ProfileUnreadable", "저장된 연령 기록을 읽지 못했다(결과 %#) - 가장 낮은 연령 구간을 적용한다", static_cast<uint32>( completion._result ) );
        }
        _profileChangedMulticast.broadcast();
    }

    void ContentRatingSubsystem::onSaved( const LocalStoreCompletion& completion )
    {
        if ( completion._result != LocalStoreResult::Ok )
            SW_LOG_ERROR_ID( "ContentRating.ProfileNotSaved", "연령 기록을 저장하지 못했다(결과 %#)", static_cast<uint32>( completion._result ) );
    }
} // namespace sw
