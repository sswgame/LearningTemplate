/**
 * @file LockDef.h
 * @brief 잠금(문 · 자물쇠 · 다이얼) 정의 하나입니다. 던전 문, 유령 저택 문, 서바이벌 호러 자물쇠가 같은 스키마 `<Lock>` 을 씁니다.
 * @details 열리면 `_flag` 가 1 이 되고, 방 그래프 연결의 `requires` 가 그 플래그를 읽는다. 여는 조건은 셋이고 모두 맞아야 열린다.
 *          열쇠 아이템(`key`, 비면 없다), 조건식(`requires`, 비면 참), 다이얼 번호(`code`, 비면 다이얼이 아니다). 열쇠를 어디서 세는지(가방 · 던전 열쇠 수)는 키트가 정한다.
 *          장치(스위치 · 눌림판 · 시간제)는 잠금이 아니라 기믹 회로(`GimmickDef`)가 맡는다.
 * @code
 *     <Lock id="redDoor" key="keyRed" flag="redDoorOpen"/>
 *     <Lock id="spare" key="keySpare" consumeKey="false" flag="spareOpen"/>
 *     <Lock id="crack" requires="bombs>=1" flag="forest.crack"/>
 *     <Lock id="safe" code="3 1 4" attempts="3" flag="safeOpen"/>
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameFlags;
    class ValidationContext;
    class XMLNode;

    REFLECT()
    struct SW_GAME_API LockDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _id{};
        PROPERTY( Required, FlagUse = "ReadSet" )
        FlagName _flag{}; ///< 열리면 1 이 되는 플래그. 공유 플래그라 다른 키트의 같은 id 와 겹치지 않게 적는다(예: `forest.cell`)
        PROPERTY( Name = "key" )
        hashed_string _keyItem{}; ///< 있어야 열리는 아이템 id. 비면 열쇠가 필요 없다
        PROPERTY()
        string        _requires{};  ///< 참이어야 열리는 `GameFlags` 조건식(갈고리 · 폭탄 등. 예: `flag(hasHookshot)`, `flag(bombs)>=1`). 그냥 이름은 읽기 오류다
        ConditionExpr _condition{}; ///< 읽을 때 `_requires` 를 컴파일한 식(빈 식은 참)
        PROPERTY( Name = "code" )
        vector<int32> _listDigit{}; ///< 다이얼 번호(`code="3 1 4"`). 적었는데 비면 번호 없이 열리므로 `load` 가 거절한다. `NonEmpty` 는 필수를 겸해 열쇠 자물쇠까지 막는다
        PROPERTY( Name = "attempts", Min = 0 )
        int32 _maxAttempts{ 0 }; ///< 다이얼 시도 상한. 0 이면 제한이 없고, 넘으면 잠겨 버린다
        PROPERTY()
        bool _bConsumeKey{ true }; ///< 연 뒤 열쇠가 없어진다(바이오하자드의 "더는 필요 없다")

        bool needsKey() const { return _keyItem.empty() == false; }
        bool isDial() const { return _listDigit.empty() == false; }
        /** @brief 조건식이 참인지 봅니다. 조건식을 적지 않았으면 참입니다. */
        bool isConditionMet( const GameFlags& flags ) const;

        /** @brief `<Lock>` 하나를 칸으로 읽고 조건식을 컴파일합니다. 스키마 오류 · 빈 `code` · 깨진 조건식은 오류를 적고 false 입니다. */
        [[nodiscard]] bool load( const XMLNode& node, ValidationContext& context );
        /** @brief 읽은 `_requires` 를 컴파일합니다. 다른 정의의 칸(`vector<LockDef>`)으로 읽은 쪽이 부릅니다. 깨진 식이면 false 입니다. */
        [[nodiscard]] bool compileCondition( const ValidationContext& context );
    };
} // namespace sw
