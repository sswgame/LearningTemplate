/**
 * @file ContentAgeProfile.h
 * @brief 이 기기의 연령 · 보호자 기록입니다. 생년월일은 저장하지 않고 등급 구간 · 보호자 상한 · PIN 해시 · 오늘의 이용 시간만 남깁니다. 서버로 보내지 않고 세이브 · 복제에도 싣지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetSecurityProvider;
    struct CalendarDate;

    /**
     * @struct ContentAgeProfile
     * @brief 기기 연령 기록과 그 규칙입니다. 나이를 한 번 답하면 다시 답할 수 없고, 푸는 쪽의 변경은 답하기 전(또는 성인 구간)에 만든 보호자 PIN 만 할 수 있습니다.
     */
    REFLECT( DevReflect )
    struct SW_GAME_API ContentAgeProfile
    {
        REFLECT_BODY( DevReflect );
        static constexpr int32 kUnknown  = ContentRegionRating::kUnknownAge;
        static constexpr int32 kAdultAge = 19;

        int32  _band{ kUnknown };     ///< 확인한 나이가 든 구간의 시작 나이
        int32  _lockAge{ kUnknown };  ///< 보호자가 건 상한
        string _pinSalt{};            ///< 16 진 글
        string _pinHash{};            ///< 16 진 글(SHA-256 반복)
        bool   _bTrustedPin{ false }; ///< PIN 을 나이를 답하기 전이나 성인 구간에서 만들었다 — 푸는 변경에 쓸 수 있다
        int32  _pinFailures{ 0 };
        int64  _lockedUntil{ 0 }; ///< 유닉스 초
        int64  _playDay{ 0 };     ///< 유닉스 일
        int32  _playSeconds{ 0 };
        int32  _extraMinutes{ 0 }; ///< 오늘 PIN 으로 늘린 분

        /** @brief 구간과 상한 가운데 작은 쪽입니다. 둘 다 없으면 `kUnknown` 입니다. */
        int32 getPlayerAge() const;
        bool  hasPin() const { return _pinHash.empty() == false; }
        /** @brief 생년월일을 받아 구간만 남깁니다. 이미 답했거나 날짜가 틀리면 false 입니다. */
        [[nodiscard]] bool submitBirthDate( int32 birthYear, int32 birthMonth, const CalendarDate& today, const vector<ContentAgeBand>& listBand );
        /** @brief PIN 을 만들거나 바꿉니다. 있는 PIN 을 바꾸려면 @p oldPin 이 맞아야 합니다. */
        [[nodiscard]] bool setPin( INetSecurityProvider& provider, string_view oldPin, string_view newPin, const ContentRatingPolicy& policy, int64 unixSeconds );
        /** @brief PIN 을 확인합니다. 틀린 횟수가 정책에 닿으면 잠금 시간 동안 맞는 PIN 도 거절합니다. */
        [[nodiscard]] bool verifyPin( INetSecurityProvider& provider, string_view pin, const ContentRatingPolicy& policy, int64 unixSeconds );
        /** @brief 오늘(@p day) 이용한 초를 더합니다. 날이 바뀌면 0 부터 다시 셉니다. */
        void addPlaySeconds( int64 day, int32 seconds );

        string serialize() const;
        /** @brief `serialize` 의 글을 읽습니다. 모르는 키 · 틀린 수가 있으면 false 이고 값은 기본값입니다. */
        [[nodiscard]] bool deserialize( string_view text );

    private:
        /** @brief 생년 · 생월의 만 나이입니다. 날짜가 아니거나 미래 · 150 세 넘음이면 `kUnknown` 입니다. */
        FUNCTION( TestCallable )
        static int32 computeAge( int32 birthYear, int32 birthMonth, const CalendarDate& today );
        /** @brief @p age 이하에서 가장 큰 구간 시작 나이입니다. 구간 표가 비면 `kUnknown` 입니다. */
        FUNCTION( TestCallable )
        static int32 findBand( const vector<ContentAgeBand>& listBand, int32 age );
    };
} // namespace sw
