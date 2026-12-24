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

        PROPERTY( Min = 0, Required )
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
        PROPERTY()
        string _name{}; ///< 화면 글(비면 id)
        PROPERTY()
        hashed_string _category{}; ///< 화면의 묶음 이름
        PROPERTY()
        int32 _minValue{ 0 };
        PROPERTY()
        int32 _maxValue{ 1 };
        PROPERTY()
        int32 _defaultValue{ 0 };
        PROPERTY()
        vector<string> _listChoice{}; ///< 값 `_minValue + i` 의 화면 글(비면 수를 그대로)
        PROPERTY()
        FlagName _flag{}; ///< 적으면 적용 값을 이 월드 플래그에도 적어 조건식 `flag(...)` 이 읽는다
        PROPERTY()
        vector<ContentAgeLimit> _listAgeLimit{};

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
} // namespace sw
