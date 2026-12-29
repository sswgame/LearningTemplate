/**
 * @file LowLevelObserverUtil.h
 * @brief 단언 대화상자와 로그 아래 층 보고(`SW_LOW_LEVEL_*`)의 보고자를 거는 함수입니다.
 * @details `Macros.h` 에 두지 않는 까닭: 구독 형식(`Subscription.h`)이 `Macros.h` 를 읽어 고리가 생긴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Delegate/Subscription.h"

#include <type_traits>

namespace sw
{
    namespace internal
    {
#if defined( SW_DO_CHECKS )
        /**
         * @brief 단언 대화상자 함수의 형식입니다(검사 구성만). 거는 쪽은 구독을 받고, 구독이 사라지면 대화상자가 떨어져 이후 단언은 늘 멈춘다.
         * @details 대화상자는 하나다. 이미 걸려 있으면 이중 등록 단언이고 빈 구독이다(예전 `setAssertDialog` 는 말없이 덮어써 앞 주인이 떼면서 뒤 주인의 대화상자를 지웠다).
         */
        using AssertDialogSignature = std::remove_pointer_t<AssertDialogFunction>;
#endif

        /**
         * @brief 로그보다 아래 층의 보고(`SW_LOW_LEVEL_*`)를 받는 보고자 함수의 형식입니다. 로그(`Logger.cpp`)가 기동 때 걸고 프로세스 끝까지 쥔다.
         * @details 보고자는 하나다. 이미 걸려 있으면 이중 등록 단언이고 빈 구독이다. 예전 `setLowLevelReporter` 는 앞 보고자를 돌려주는 교환이라, 부르는 쪽이 짝을 잊거나
         *          순서가 엇갈리면 로그의 보고자를 말없이 지웠다. 테스트가 잠깐 자기 보고자를 걸 때는 `suspendLowLevelReporter` 로 로그의 것을 떼어 둔다.
         */
        using LowLevelReporterSignature = std::remove_pointer_t<LowLevelReporterFunction>;
        /** @brief 걸린 보고자를 범위 동안 떼어 두는 범위입니다(테스트만). */
        using LowLevelReporterSuspension = Subscription::Target<LowLevelReporterSignature, Subscription::Capacity::Single>::Suspension;

        /**
         * @struct LowLevelObserverUtil
         * @brief `AssertUtil` 의 대화상자와 `LowLevelReportUtil` 의 보고자를 겁니다. 정의는 `Macros.cpp` 다.
         */
        struct LowLevelObserverUtil
        {
#if defined( SW_DO_CHECKS )
            /**
             * @brief 대화상자를 겁니다. 걸 때 "항상 무시" 로 기억한 자리를 잊습니다. 대화상자는 하나라 이미 걸려 있으면 이중 등록 단언이고 빈 구독입니다.
             * @param pfnDialog nullptr 이면 빈 구독입니다.
             */
            [[nodiscard]] SW_API static Subscription registerAssertDialog( AssertDialogFunction pfnDialog ) noexcept;
#endif
            /** @brief 보고자를 겁니다. 보고자는 하나라 이미 걸려 있으면 이중 등록 단언이고 빈 구독입니다. nullptr 이면 빈 구독입니다. */
            [[nodiscard]] SW_API static Subscription registerLowLevelReporter( LowLevelReporterFunction pfnReporter ) noexcept;

        private:
            friend struct LowLevelObserverUtilTestAccess; ///< 테스트만 비공개 멤버를 본다

            /** @brief 걸린 보고자를 범위 동안 떼어 둡니다. 테스트만 쓴다. 범위가 끝날 때 칸이 비어 있어야 되돌린다. */
            [[nodiscard]] SW_API static LowLevelReporterSuspension suspendLowLevelReporter() noexcept;
        };
    } // namespace internal
} // namespace sw
