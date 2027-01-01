/**
 * @file ContentRuleDef.h
 * @brief 게임이 데이터로 선언하는 콘텐츠 규칙(난이도 · 아군 피해 · 혈흔 …)과 연령 등급 제한의 형식입니다.
 * @details 선언은 `ContentRulesComponent` 의 칸이고, 연령 제한은 규칙 선언에 같이 적는다(등급별 조절이 같은 선언 · 같은 조건식을 쓴다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 나이가 `_belowAge` 미만이면 값을 `_maxValue` 이하로 누릅니다. 값이 클수록 표현 · 기능이 센 규칙에 적는다. */
    REFLECT()
    struct SW_GAME_API ContentAgeLimit
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Required, InheritKey )
        int32 _belowAge{ 0 };
        PROPERTY()
        int32 _maxValue{ 0 };
    };

    /** @brief 규칙 하나의 선언입니다. 값은 정수이고 bool 은 0 · 1 입니다. */
    REFLECT()
    struct SW_GAME_API ContentRuleDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Meta = "Localizable" )
        string _name{}; ///< 화면 글(비면 id)
        PROPERTY( Meta = "Localizable" )
        hashed_string _category{}; ///< 화면의 묶음 이름(화면 글)
        PROPERTY()
        int32 _minValue{ 0 };
        PROPERTY()
        int32 _maxValue{ 1 };
        PROPERTY()
        int32 _defaultValue{ 0 };
        PROPERTY( Meta = "Localizable" )
        vector<string> _listChoice{}; ///< 값 `_minValue + i` 의 화면 글(비면 수를 그대로)
        PROPERTY( FlagUse = "Set" )
        FlagName _flag{}; ///< 적으면 적용 값을 이 월드 플래그에도 적어 조건식 `flag(...)` 이 읽는다
        PROPERTY( XMLForm = Repeated, Name = "AgeLimit" )
        vector<ContentAgeLimit> _listAgeLimit{};
        /** @brief 게임의 지역 등급이 아니라 플레이어의 나이(확인한 구간 · 보호자 상한)로 누릅니다. 채팅 · 거래 · 결제 · 확률형 · 이용 시간처럼 사람에게 걸리는 규칙입니다. */
        PROPERTY()
        bool                   _bPlayerAge{ false };
        static constexpr int32 kNoUnknownAge = -1; ///< `_ageWhenUnknown` 을 적지 않았다(나이를 몰라도 제한 없음)
        PROPERTY()
        int32 _ageWhenUnknown{ kNoUnknownAge }; ///< `_bPlayerAge` 규칙에서 나이를 모를 때 치는 나이

        /** @brief 고른 값 @p chosen 에 선언 범위와 나이 @p allowedAge 의 제한을 건 적용 값입니다. */
        int32 limitValue( int32 chosen, int32 allowedAge ) const;
    };

    /** @brief 지역별 게임 등급 하나입니다(GRAC · ESRB · PEGI 의 표기와 그 나이). */
    REFLECT()
    struct SW_GAME_API ContentRegionRating
    {
        REFLECT_BODY();

        static constexpr int32 kUnknownAge = -1; ///< 나이를 확인하지 않았거나 보호자 상한이 없다(저장 · 복제 값)

        PROPERTY( Required )
        hashed_string _region{};
        PROPERTY()
        string _label{}; ///< 표기(예: "GRAC 15", "PEGI 16")
        PROPERTY( Min = 0, Required )
        int32 _age{ 0 };

        /**
         * @brief 이 실행에서 내용을 허용하는 나이입니다. 지역의 등급 · 확인한 나이 · 보호자 잠금 상한 가운데 가장 작은 것입니다.
         * @details 모르는 지역은 선언한 등급 가운데 가장 낮은 것을 쓴다(넓게 푸는 쪽으로 틀리지 않는다). 등급 표가 비면 등급으로는 막지 않는다.
         */
        static int32 computeAllowedAge( const vector<ContentRegionRating>& listRating, const hashed_string& region, int32 playerAge, int32 lockAge );
    };

    /** @brief 저장하는 나이 구간 하나의 시작 나이입니다(`<Band minAge="14"/>`). 생년월일은 버리고 이 값만 남깁니다. */
    REFLECT()
    struct SW_GAME_API ContentAgeBand
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Required )
        int32 _minAge{ 0 };
    };

    /** @brief 연령 확인 · 보호자 PIN · 지역 선택의 정책 값입니다(`<Policy .../>`). */
    REFLECT()
    struct SW_GAME_API ContentRatingPolicy
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _defaultRegion{}; ///< 이 빌드의 지역
        PROPERTY( Min = 4, Max = 8 )
        int32 _pinDigits{ 4 };
        PROPERTY( Min = 1 )
        int32 _maxPinAttempts{ 5 };
        PROPERTY( Min = 1 )
        int32 _pinLockoutSeconds{ 900 };
        PROPERTY( Min = 1 )
        int32 _playTimeExtensionMinutes{ 30 }; ///< 보호자 PIN 으로 늘리는 분
        /** @brief 규칙 화면의 보호자 상한이 누를 때마다 도는 두 나이입니다(없음 → 높은 값 → 낮은 값 → 없음). */
        PROPERTY( Min = 0 )
        int32 _parentalLimitHigh{ 15 };
        PROPERTY( Min = 0 )
        int32 _parentalLimitLow{ 12 };
    };

    /** @brief 가릴 말 하나입니다(`<Profanity word="damn"/>`, ASCII 는 대소문자 무시). */
    REFLECT()
    struct SW_GAME_API ContentProfanityWord
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _word{};
    };
} // namespace sw
