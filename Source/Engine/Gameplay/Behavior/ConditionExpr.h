/**
 * @file ConditionExpr.h
 * @brief 조건 · 동작의 칸과 식입니다. 인자 칸 구조체와, 글을 읽을 때 후위 배열과 함수 포인터로 컴파일한 식 `ConditionExpr` 를 정의합니다(등록 줄 `SW_CONDITION` 은 `ConditionRegistry.h`).
 * @details 문법은 우선순위가 낮은 것부터 `a || b`, `a && b`, `!a`, 비교(`== != < <= > >=`), 더하기 · 빼기(`+ -`), 곱하기 · 나누기(`* /`), 괄호, 그리고 피연산자다.
 *          산술은 수치 칸(지역 프로필의 피해 · 배율 · 세기)이 조건과 같은 문법 · 문맥으로 값을 내려고 있다 — `20 * (1 - zoneAttribute(Target, FireResist))`, `5 + timeInside * 2`.
 *          0 으로 나누면 값이 없음(NaN)이다. 피연산자는 다음 넷이다.
 *          - 수: `3`, `-2`, `0.5`
 *          - 호출: `weather(rain, storm)`, `tag(Quest.Done)` — 등록되지 않은 조건은 오류다. 인자는 칸 형식이 읽는다(태그 칸은 태그 등록 표에 없는 이름을 거절한다)
 *          - 인자 없는 등록 이름: `affinity >= 4`
 *          - 그 밖의 이름: 컴파일하는 쪽이 넘긴 이름 표(`ConditionNameResolver`)에 있으면 표가 정한 조건에 인자로 넘긴다. 표에 없으면 컴파일 오류다
 *          빈 식은 참이다. 값이 없음(NaN, 예: 없는 블랙보드 키)은 어떤 비교에도 거짓이고 참거짓으로 보면 거짓이다.
 *
 *          읽을 때 컴파일한다. 평가에 글이 없으므로 매 틱 불러도 파싱 비용이 없고, 틀린 식과 모르는 이름은 로드 오류가 된다. 언리얼 Gameplay Tag Query 가 쿼리를 바이트코드로 들고 평가하는 것과 같다.
 *          조건은 부수 효과가 없으므로 양쪽을 다 평가해도 된다(단락 평가를 하지 않아 식 모양이 곧 비용이다).
 *          호출마다 글 순서의 자리 번호가 있고, 둘째 호출부터는 그 번호를 섞은 씨앗으로 부른다 — `chance(0.5) && chance(0.5)` 는 독립 굴림 둘이다.
 *          평가 함수는 게임 모듈의 코드일 수 있으므로 핫 리로드 뒤에는 식을 다시 컴파일한다(`BehaviorTree` 의 함수 포인터와 같은 규칙).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Gameplay/Behavior/RegisteredParams.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameplayContext;

    /** @brief 인자 없는 조건 · 동작의 칸입니다. */
    REFLECT()
    struct SW_API EmptyParams
    {
        REFLECT_BODY();
    };

    /** @brief 이름 하나를 받는 조건의 칸입니다(`blackboard(target)`). 선언 표가 있는 이름은 제 형식의 칸을 쓴다(`flag` 는 `FlagName`, `tag` 는 `TagID`). */
    REFLECT()
    struct SW_API ConditionNameParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
    };

    /** @brief 이름 목록을 받는 조건의 칸입니다(`weather(rain, storm)`). 목록에 든 값이면 참이다. */
    REFLECT()
    struct SW_API ConditionNameListParams
    {
        REFLECT_BODY();

        PROPERTY()
        vector<hashed_string> _listName{};
    };

    /** @brief 식을 평가하는 쪽이 답할 수 있는 플래그의 범위(`FlagScope`)입니다. 답할 수 없는 플래그를 묻는 식은 컴파일 오류다 — 평가하면 늘 0 이다. */
    ENUM()
    enum class ConditionFlagAccess : uint8
    {
        None = 0,   ///< 문맥에 플래그를 넣지 않는다
        World,      ///< 누구의 몫인지 모른다(잠금 · 지역 그래프 · 스케줄)
        EveryScope, ///< 주체(플레이어 · 폰)를 함께 넣는다
    };

    /**
     * @brief 식의 그냥 이름(호출도 인자 없는 등록 조건도 아닌 이름)을 어느 조건이 읽는지 정하는 이름 표입니다. 컴파일하는 쪽이 자기 실행기가 아는 이름으로 넘깁니다.
     * @details 표에 없는 이름은 컴파일 오류다. 언리얼 GameplayTag 가 등록 표에 없는 이름을 거절하는 것과 같다.
     *          기본값을 두지 않는다. 모든 이름을 플래그로 넘기면 조건 이름 · 플래그 이름의 오타가 플래그 0 이 되어, 로드 오류 없이 조건이 늘 거짓이 된다.
     */
    struct ConditionNameResolver
    {
        using IsDeclaredFunction = bool ( * )( string_view name );

        const utf8*         _pCondition{ nullptr };                    ///< 그냥 이름을 인자로 받는 등록 조건. nullptr 이면 그냥 이름은 모두 오류다
        IsDeclaredFunction  _pfnIsDeclared{ nullptr };                 ///< 받는 그냥 이름인가. nullptr 이면 모든 그냥 이름을 넘기고 조건의 칸 형식이 대조한다. 명시 호출(`flag(x)`)의 인자도 칸 형식이 대조한다
        bool                _bOnlyCondition{ false };                  ///< 식이 `_pCondition` 하나만 부르는가(`only`). 다른 호출과 인자 없는 등록 이름은 오류다
        ConditionFlagAccess _flagAccess{ ConditionFlagAccess::World }; ///< 그냥 이름이든 명시 호출이든 물을 수 있는 플래그. 주체를 넣는 쪽만 넓힌다

        /** @brief 그냥 이름을 받지 않습니다. 식은 호출과 인자 없는 등록 이름만 씁니다. */
        static ConditionNameResolver none( ConditionFlagAccess flagAccess = ConditionFlagAccess::World ) { return ConditionNameResolver{ nullptr, nullptr, false, flagAccess }; }
        /** @brief @p pfnIsDeclared 가 받는 이름만 조건 @p pCondition 이 읽습니다. 게임 플래그는 `GameFlags::makeNameResolver`(팩의 플래그 표)다. */
        static ConditionNameResolver declared( const utf8* pCondition, IsDeclaredFunction pfnIsDeclared, ConditionFlagAccess flagAccess = ConditionFlagAccess::World ) { return ConditionNameResolver{ pCondition, pfnIsDeclared, false, flagAccess }; }
        /**
         * @brief 식이 조건 @p pCondition 하나만 부릅니다. 그냥 이름은 모두 그 조건의 인자이고, 이름 대조는 그 조건의 칸 형식이 합니다(에셋 조건 `_when` 의 `AssetTagName`).
         * @details 다른 조건(게임 상태를 묻는 조건)을 막는다. 쿠킹 때 평가하는 식이 게임 조건을 부르면 쿠커에 없는 문맥을 읽는다.
         */
        static ConditionNameResolver only( const utf8* pCondition ) { return ConditionNameResolver{ pCondition, nullptr, true }; }
    };

    /** @brief 형식을 지운 조건 함수입니다. 수를 돌려주며 0 과 NaN 은 거짓입니다. */
    using ConditionFunction = float64 ( * )( const GameplayContext& context, const void* pArgs );

    /** @brief 후위 배열의 명령입니다. */
    ENUM()
    enum class ConditionOpCode : uint8
    {
        PushNumber = 0,
        Call,
        Not,
        And,
        Or,
        Compare, ///< 스택 위 두 값을 `_compare` 로 비교한다
        Add,
        Subtract,
        Multiply,
        Divide,
    };

    /**
     * @class ConditionExpr
     * @brief 컴파일된 식 하나입니다. 복사해도 인자는 나눠 듭니다(인자는 읽기 전용이다). 여러 스레드가 같은 식을 평가해도 됩니다.
     */
    class SW_API ConditionExpr
    {
    public:
        /** @brief 명령 하나입니다. 호출이면 함수와 호출 자리 번호, 수이면 값을 씁니다. 호출의 인자 · 등록 줄은 `ConditionExpr::_listArgument[_callIndex]` 가 쥔다. */
        struct Instruction
        {
            float64           _number{ 0.0 };
            ConditionFunction _function{ nullptr };
            uint32            _callIndex{ 0 }; ///< 식 안 호출의 글 순서(0 부터)이자 `_listArgument` 색인. 평가가 씨앗에 섞는다(`GameplayContext::mixCallSeed`)
            ConditionOpCode   _opCode{ ConditionOpCode::PushNumber };
            CompareOp         _compare{ CompareOp::Equal }; ///< `Compare` 명령의 비교
        };

        static constexpr ReadLimits kDepthLimits    = ReadLimits::depthOnly( 32 ); ///< 괄호 · `!` 중첩 상한(잘못된 식이 스택을 다 쓰지 않게)
        static constexpr int32      kMaxStack       = 64;                          ///< 평가 스택 상한. 넘는 식은 읽기 오류다
        static constexpr float64    kEqualTolerance = 1.0e-5;

        ConditionExpr();

        /**
         * @brief 글을 컴파일합니다. 틀린 글이나 모르는 이름이면 까닭을 오류 로그(`ConditionExpr.Invalid`)로 남기고 false 이며 @p outExpr 는 빈 식입니다.
         * @param sourceName 오류에 적는 이름입니다(파일과 항목).
         * @param names 그냥 이름의 표입니다. 표에 없는 그냥 이름은 오류입니다.
         */
        [[nodiscard]] static bool compile( string_view text, string_view sourceName, ConditionExpr& outExpr, const ConditionNameResolver& names );
        /** @brief 로그를 남기지 않는 `compile` 입니다. 틀리면 그 까닭입니다. 편집기가 칸을 고칠 때마다 부릅니다. */
        [[nodiscard]] static expected<void> tryCompile( string_view text, ConditionExpr& outExpr, const ConditionNameResolver& names );

        /** @brief 평가합니다. 빈 식은 참입니다. 컴파일한 뒤 부르는 조건의 등록 줄이 빠졌으면(모듈을 내렸고 다시 컴파일하지 않았다) 부르지 않고 오류(`ConditionExpr.Stale`)와 거짓입니다. */
        bool evaluate( const GameplayContext& context ) const;
        /** @brief 평가해 수를 돌려줍니다. 빈 식은 1 입니다. */
        float64 evaluateNumber( const GameplayContext& context ) const;
        /** @brief 지금 식의 값을 @p op 로 @p number 와 비교하는 식으로 늘입니다. 코드로 짓는 트리(`BehaviorTree::addBlackboardCondition`)가 씁니다. */
        void appendCompare( CompareOp op, float64 number );
        /**
         * @brief 등록 조건 @p name 을 부르는 호출을 늘입니다. 식이 비어 있지 않으면 지금 값과 `&&` 로 잇고, @p bNegate 면 호출 값을 뒤집어 잇습니다.
         * @details 인자는 칸마다 토큰 하나로 읽고 식 글로 잇지 않는다. 글로 이어 다시 컴파일하면 버퍼에서 잘리고 인자에 든 `)` · `&&` 가 식을 바꾼다.
         * @return 모르는 이름이거나 인자를 칸에 읽지 못하면(수가 틀림 · 모르는 칸 · 읽지 못한 값) 그 까닭이고 식은 그대로입니다.
         */
        [[nodiscard]] expected<void> appendCall( string_view name, const vector<string_view>& listArgument, bool bNegate = false );

        bool isEmpty() const { return _listInstruction.empty(); }

        /**
         * @brief 식이 부르는 조건마다 @p visit( 함수, 인자 ) 를 식의 순서대로 부릅니다. 인자는 그 조건의 칸 구조체입니다.
         * @details 함수 포인터는 무엇을 묻는지 답하지 못한다. 식을 읽는 쪽이 "어느 이름을 묻는가" 를 모을 때 쓴다(에셋 조건 `_when` 이 로드 축 태그를 모은다).
         *          인자 대조에는 쓰지 않는다. 이름 대조는 인자 칸 형식이 읽을 때 한다(`FlagName` · `TagID` · `AttributeName` · `AssetTagName`).
         */
        template <typename TVisit>
        void forEachCall( TVisit&& visit ) const
        {
            for ( const Instruction& instruction : _listInstruction )
            {
                if ( instruction._opCode == ConditionOpCode::Call )
                    visit( instruction._function, _listArgument[instruction._callIndex].get() );
            }
        }

    private:
        /** @brief 컴파일한 뒤 등록 줄이 빠졌으면 이 식이 부르는 줄이 모두 살아 있는지 봅니다. 하나라도 없으면 false 입니다(감사 S-14). */
        bool isEveryCallRegistered() const;

    private:
        vector<Instruction>              _listInstruction;
        vector<RegisteredParams>         _listArgument;       ///< 호출 명령의 인자를 쥔다 — 줄이 빠졌으면 놓을 때 해제 코드를 부르지 않는다(감사 S-14)
        string                           _text;               ///< 읽은 글(오류 문장 · 추적 · 같은 질문 비교)
        mutable reflected_atomic<uint32> _registryGeneration; ///< 호출 줄이 모두 있음을 마지막으로 확인한 `ConditionRegistry::getRemovalGeneration`(평가는 여러 스레드)
    };
} // namespace sw
