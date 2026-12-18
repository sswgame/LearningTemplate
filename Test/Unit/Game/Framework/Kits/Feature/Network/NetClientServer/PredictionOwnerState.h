/**
 * @file PredictionOwnerState.h
 * @brief 캐릭터 이동 예측 테스트가 함께 쓰는 망의 줄 한 칸(서버가 보낸 소유자 상태)과 도착한 칸의 맞춰 보기입니다(Tests 폴더라 배포에 없다).
 * @details 망은 틱 수의 줄이다. 서버가 입력 틱을 처리하면 그 끝 상태를 도착 틱과 함께 줄에 넣고, 클라이언트는 도착한 것부터 `reconcile` 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ClientPrediction.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    /** @brief 서버가 처리한 입력 틱과 그 끝 상태 하나입니다(망의 줄). */
    struct PredictionOwnerState
    {
        CharacterMoveState _state{};
        uint32             _inputTick{ 0 };
        uint32             _arrivalTick{ 0 };

        /** @brief 두 상태의 자리가 1 cm 안이면 같은 예측으로 봅니다. */
        static bool isClose( const CharacterMoveState& left, const CharacterMoveState& right ) { return ( left._motion._position - right._motion._position ).getLength() <= 0.01f; }

        /**
         * @brief 틱 @p tick 까지 도착한 칸을 차례로 꺼내 @p prediction 에 맞춰 봅니다. 결과는 맞음이나 보정이어야 한다(그 밖은 기록이 빈 것이다).
         * @param replay 되감을 때 입력 하나를 다시 도는 함수 `( const CharacterMoveState&, const TInput& ) -> CharacterMoveState`
         */
        template <typename TInput, typename TReplay>
        static void reconcileArrived( vector<PredictionOwnerState>& inoutListInFlight, uint32 tick, ClientPrediction<CharacterMoveState, TInput>& prediction, CharacterMoveState& inoutClientState,
                                      TReplay&& replay )
        {
            while ( inoutListInFlight.empty() == false && inoutListInFlight.front()._arrivalTick <= tick )
            {
                const PredictionOwnerState      owner  = inoutListInFlight.front();
                const PredictionReconcileResult result = prediction.reconcile( owner._inputTick, owner._state, inoutClientState, replay, &PredictionOwnerState::isClose );
                SW_EXPECT_TRUE( result == PredictionReconcileResult::Matched || result == PredictionReconcileResult::Corrected );
                inoutListInFlight.erase( inoutListInFlight.begin() );
            }
        }
    };
} // namespace sw::test
