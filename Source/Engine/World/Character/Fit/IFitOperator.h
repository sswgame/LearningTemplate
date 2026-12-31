/**
 * @file IFitOperator.h
 * @brief 피팅 연산의 계약(`IFitOperator`)입니다. 상호작용 테이블이 연산을 이름으로 고릅니다(`IFitOperator::find`).
 * @details 연산은 단계 하나에 속한다. 변형(`Deform`)은 조임과 밀어내기이며 야코비 반복 안에서 정점 변위를 더한다. 덮임(`Coverage`)은 잘라 내기이며 덮인
 *          삼각형을 표시한다. 검증(`Validate`)은 보고한다. 새 효과는 연산 하나를 올리면(`IFitOperator::subscribe`) 모든 테이블에서 쓸 수 있다.
 *          기본 연산 넷(`Shrink`, `Push`, `Cut`, `Report`)은 `IFitOperator.cpp` 가 정적 등록자로 올린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Registry/StaticAutoRegister.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct FitInteractionDef;
    struct FitSolveState;

    /** @brief 연산이 도는 단계입니다(이 순서로 돕니다). */
    ENUM()
    enum class FitPhase : uint8
    {
        Deform = 0, ///< 정점을 옮긴다(조임, 밀어내기). 몇 번의 야코비 반복 안에서 실행한다.
        Coverage,   ///< 바깥 겹에 덮인 안쪽 삼각형을 표시한다(잘라 내기). 변형 뒤의 위치로 판정한다.
        Validate,   ///< 고치지 않고 보고한다(단단한 부품끼리의 관통).
    };

    /** @brief 피팅 연산 하나입니다. 상태가 없어야 합니다(같은 인스턴스를 여러 짝에 부릅니다). */
    class SW_API IFitOperator
    {
    public:
        /** @brief 정적 객체로 둔 연산을 올립니다. 모듈의 등록자는 모듈이 내려갈 때 뗍니다. */
        using AutoRegister = SubscribeAutoRegister<IFitOperator, const IFitOperator*>;

        /** @brief 연산 한 번이 받는 쌍입니다. 안쪽 부품과 바깥 부품(입력 순서 번호), 그리고 그 항목을 담습니다. */
        struct PairContext
        {
            const FitInteractionDef* _pInteraction{ nullptr };
            uint32                   _innerPart{ 0 };
            uint32                   _outerPart{ 0 };
        };

        IFitOperator()                                 = default;
        virtual ~IFitOperator()                        = default;
        IFitOperator( const IFitOperator& )            = delete;
        IFitOperator& operator=( const IFitOperator& ) = delete;

        /** @brief 테이블이 연산을 고를 때 쓰는 이름입니다. 정적 등록자가 이름 풀보다 먼저 부르므로 글자 그대로 돌려줍니다. */
        virtual string_view getName() const = 0;
        /** @brief 도는 단계입니다. */
        virtual FitPhase getPhase() const = 0;
        /** @brief 이 인자 이름을 아는지 반환합니다. 테이블을 로드할 때 호출합니다(모르는 인자는 오류입니다). */
        virtual bool canAcceptArgument( const hashed_string& name ) const = 0;
        /**
         * @brief `execute` 가 겹 표면(`FitSolveState::updateLayerSurface`)을 물을 부품 번호를 @p inoutListPart 에 더합니다. 표면을 묻지 않으면 더하지 않습니다.
         * @details 풀이가 단계를 걸기 전에 그 겹들의 BVH 를 나눠 짓는다. 빠뜨려도 결과는 같고 그 겹을 물을 때 혼자 짓는다.
         */
        virtual void collectAskedParts( const FitSolveState& state, const PairContext& pair, vector<uint32>& inoutListPart ) const = 0;
        /** @brief 짝 하나에 연산을 겁니다. */
        virtual void execute( FitSolveState& state, const PairContext& pair ) const = 0;

        /** @brief 이름의 연산입니다(대소문자 무시). 없으면 nullptr 입니다. 어느 스레드에서 불러도 됩니다. */
        [[nodiscard]] static const IFitOperator* find( const hashed_string& name );
        /**
         * @brief 연산을 올리고 그 등록을 소유하는 구독을 돌려줍니다. 게임이 연산을 더하는 창구입니다(정적 객체는 `AutoRegister`).
         * @details 구독이 풀리면 뺀다. null · 빈 이름 · 이미 있는 이름은 오류 로그를 남기고 빈 구독이다(먼저 것을 둔다). 연산의 수명은 올린 쪽이 구독보다 길게 지킨다.
         */
        [[nodiscard]] static Subscription subscribe( const IFitOperator* pOperator );
    };
} // namespace sw
