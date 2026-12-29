/**
 * @file ContentRatingSubsystem.h
 * @brief 연령 등급의 기기 쪽입니다. 게임 설정이 가리키는 등급 카탈로그(`GameSettings::_contentRating`)와 기기 연령 기록(`ContentAgeProfile`)으로 규칙의 적용 값을 냅니다.
 * @details 콘솔의 보호자 통제 · 모바일 스토어의 연령 확인과 같은 자리다. 기록은 기기 로컬 저장소에만 두고 서버로 보내지 않는다 — 채팅 · 거래 · 결제 제한은 클라이언트 쪽이다
 *          (서버 강제는 본인 인증을 붙일 때 계정에 둔다). 서브시스템이 없으면(전용 도구 · 단위 테스트) 막지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentAgeProfile.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ContentRuleCatalog;
    class LocalStoreSubsystem;
    struct ContentProfanityWord;
    struct GameSettings;
    struct LocalStoreCompletion;

    /**
     * @class ContentRatingSubsystem
     * @brief 게임 인스턴스 서브시스템입니다(`GameInstanceSubsystem::findSubsystem<ContentRatingSubsystem>()`). 게임 스레드에서만 씁니다.
     */
    REFLECT()
    class SW_GAME_API ContentRatingSubsystem final : public GameInstanceSubsystem
    {
    public:
        REFLECT_BODY();

        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 기기 설정(리플레이 · 세이브 밖)
        SW_SUBSYSTEM_NAME( "ContentRatingSubsystem", MemoryTag::Game );

        ContentRatingSubsystem( LocalStoreSubsystem& localStore, const GameSettings& settings );
        ~ContentRatingSubsystem() override;

        /** @brief 규칙 @p ruleID 가 켜져 있는지입니다. 서브시스템이나 선언이 없으면 true 입니다. */
        static bool isAllowed( const hashed_string& ruleID );
        /** @brief @p rule 을 누를 나이입니다. 서브시스템이 없으면 제한이 없습니다. */
        static int32 computeRuleAge( const ContentRuleDef& rule );

        /** @brief gamesettings 가 적은 등급 카탈로그를 읽습니다. 적었는데 못 읽으면 실패합니다. */
        SubsystemInitResult initializeSubsystem() override;
        void                stopSubsystem() override;

        /** @brief 연령 기록(구간 · 보호자 상한)이 바뀔 때 부를 @p delegate 를 겁니다. 이미 낀 의상처럼 바뀐 값을 다시 봐야 하는 쪽이 씁니다. */
        [[nodiscard]] Subscription registerProfileChanged( const Delegate<void()>& delegate ) { return _profileChangedMulticast.add( delegate ); }

        /** @brief 완료 · 이용 시간을 처리합니다. 게임 인스턴스가 프레임마다 부릅니다. */
        void update();

        /** @brief 등급 카탈로그의 규칙 @p ruleID 의 적용 값입니다. 선언이 없으면 비어 있습니다. */
        optional<int32> readRule( const hashed_string& ruleID ) const;
        /** @brief 내용 규칙의 허용 나이(지역 등급 · 확인한 구간 · 보호자 상한의 최솟값)입니다. */
        int32                    getAllowedAge() const;
        const ContentAgeProfile& getProfile() const { return _profile; }
        ContentRatingPolicy      getPolicy() const;

        FUNCTION( Watch = "ContentRating.Value", Tooltip = "Effective value of rating rule key on this device (-1 when not declared)" )
        int32 readValue( const hashed_string& ruleID ) const;
        FUNCTION( Watch = "ContentRating.PlayerAge", Tooltip = "Confirmed age band of this device (-1 unknown)" )
        int32 getPlayerAge() const { return _profile.getPlayerAge(); }

        /** @brief 중립 연령 확인의 답입니다. 구간만 남깁니다. 이미 답했으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "rating.answer", Tooltip = "Answer the age gate with a birth year and month (development only)" )
        bool               submitBirthDate( int32 birthYear, int32 birthMonth );
        [[nodiscard]] bool setParentalPin( string_view oldPin, string_view newPin );
        /** @brief 보호자 상한 나이를 정합니다(`ContentAgeProfile::kUnknown` 이면 해제). 낮추는 것은 PIN 만, 올리거나 푸는 것은 신뢰한 PIN 만 됩니다. */
        [[nodiscard]] bool setParentalLimit( string_view pin, int32 age );
        /** @brief 연령 확인 답을 지웁니다(신뢰한 PIN). */
        [[nodiscard]] bool resetAgeAnswer( string_view pin );
        /** @brief 오늘 이용 시간을 정책 분만큼 늘립니다(신뢰한 PIN). */
        [[nodiscard]] bool extendPlayTime( string_view pin );
        /** @brief 오늘의 이용 시간이 허용 분을 넘었는지입니다. `update` 가 정한 값이라 병렬 틱이 읽어도 됩니다. */
        FUNCTION( Watch = "ContentRating.PlayTimeExceeded", Tooltip = "Whether today's play time passed the allowed minutes" )
        bool isPlayTimeExceeded() const { return _bPlayTimeExceeded == SW_TRUE; }
        /** @brief 욕설 음성을 죽이라고 오디오에 보낸 상태인지입니다(`update` 가 정한다). */
        FUNCTION( Watch = "ContentRating.VoiceMuted", Tooltip = "Whether profane voice lines are being muted (audio parameter ContentVoiceMute)" )
        bool isVoiceMuted() const { return _bVoiceMuted == SW_TRUE; }
        /** @brief 이용 시간을 @p seconds 만큼 더합니다(자동화가 상한을 넘기는 길). */
        FUNCTION( DevCommand = "rating.play", Tooltip = "Add seconds to today's play time" )
        void addPlaySeconds( int32 seconds );
        /** @brief 욕설 규칙이 꺼져 있으면 @p inoutText 의 가릴 말을 `*` 로 바꿉니다. 바꿨으면 true 입니다. */
        bool maskProfanity( string& inoutText );
        /** @brief 기기 기록을 지웁니다. 개발 · 자동화의 되돌리기 전용이며 화면에서는 부르지 않습니다. */
        FUNCTION( DevCommand = "rating.reset", Tooltip = "Clear the age profile of this device (development only)" )
        void resetProfile();

    private:
        friend struct ContentRatingSubsystemTestAccess; ///< 테스트만 비공개 멤버를 본다

        const ContentRuleCatalog* findCatalog() const;
        void                      refreshPlayTime();
        void                      sendVoiceMute();
        bool                      verifyTrustedPin( string_view pin );
        void                      save();
        void                      onLoaded( const LocalStoreCompletion& completion );
        void                      onSaved( const LocalStoreCompletion& completion );
        /** @brief @p inoutText 안의 @p listWord 를 글자(코드 포인트)마다 `*` 로 바꿉니다. ASCII 낱말은 낱말 경계에서만 맞습니다. 바꿨으면 true 입니다. */
        static bool maskWords( string& inoutText, const vector<ContentProfanityWord>& listWord );

    private:
        LocalStoreSubsystem&               _localStore;
        const GameSettings&                _settings; ///< 게임 인스턴스의 것 — 인스턴스가 이 서브시스템보다 오래 산다
        SharedAssetRef<ContentRuleCatalog> _pCatalog; ///< 기동이 읽는다. 등급을 두지 않는 게임이면 비어 있다
        ContentAgeProfile                  _profile;
        MulticastDelegate<void()>          _profileChangedMulticast;
        Subscription                       _loadSubscription;
        Subscription                       _saveSubscription;
        int64                              _lastUpdateMilliseconds{ 0 };
        int32                              _pendingMilliseconds{ 0 };
        int32                              _unsavedSeconds{ 0 };
        uint8                              _bLoadRequested    : 1;
        uint8                              _bPlayTimeExceeded : 1;
        uint8                              _bVoiceMuted       : 1;
    };
} // namespace sw
