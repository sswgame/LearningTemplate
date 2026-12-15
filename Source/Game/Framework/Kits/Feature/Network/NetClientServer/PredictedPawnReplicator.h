/**
 * @file PredictedPawnReplicator.h
 * @brief 서버 권위 폰 하나를 클라이언트가 예측하는 공통 흐름입니다. 고정 틱 누적, 입력 틱 사이의 발동 모으기, 예측 기록, 소유자 상태로 맞추기(재조정)와 보정 녹이기를 한 형식에 둡니다.
 * @details 게임은 상태 · 입력 형식(@p TState · @p TInput)과 한 틱 시뮬레이션 · 같다고 볼 판정 · 상태의 자리만 넘긴다. 몸 찾기 · 바닥 · 탈것 · 랙 보정처럼 게임마다 다른 몫은 게임 컴포넌트에 남는다.
 *          허브 폰(`HubPawnReplicationComponent`)과 사격장 몸(`ShooterNetPawnComponent`)이 같은 흐름을 따로 적어, 한쪽만 고치면 예측 규칙이 갈렸다.
 *          언리얼 `UCharacterMovementComponent` 의 클라이언트 예측(SavedMove 기록 → `ClientAdjustPosition` 으로 맞추고 남은 이동을 다시 돌리기 → 네트워크 스무딩),
 *          Godot `MultiplayerSynchronizer` 위에 게임이 얹는 예측 · 재조정과 같은 자리다. 게임 스레드 하나가 씁니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ClientPrediction.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/NetSnapshot.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include <cstddef>

namespace sw
{
    template <typename TState, typename TInput>
    class PredictedPawnReplicator
    {
    public:
        /** @brief 한 프레임에 따라잡는 고정 틱 상한입니다. 멈춘 뒤의 긴 프레임이 틱을 몰아 돌리지 않게 한다(남은 시간은 버린다). */
        static constexpr int32 kMaxTicksPerFrame = 4;
        /** @brief 입력 틱을 기다리는 발동의 상한입니다 — 입력 틱이 오래 멈춘 동안(끊김)의 누름을 끝없이 쌓지 않는다. */
        static constexpr size_t kMaxPendingTrigger = static_cast<size_t>( ControlIntent::kMaxTriggers ) * 4u;

        PredictedPawnReplicator()
            : _tickInterval{}
            , _accumulatedNanoseconds{ 0 }
            , _reconciledTick{ 0 }
        {
        }

        /** @brief 고정 틱 간격과 보정 녹이기 설정을 받고 상태를 비웁니다. 간격이 0 이하거나 녹이기 설정이 쓸 수 없으면 false 입니다(다른 값으로 대신 돌지 않는다). */
        [[nodiscard]] bool initialize( Duration tickInterval, const PredictionSmootherDesc& smoothing )
        {
            if ( tickInterval <= Duration::zero() || _smoother.initialize( smoothing ) == false )
                return false;
            _tickInterval = tickInterval;
            restart();
            return true;
        }

        /** @brief 누적 시간 · 맞춘 틱 · 예측 기록 · 모은 발동을 비웁니다(역할을 새로 세울 때). */
        void restart()
        {
            _accumulatedNanoseconds = 0;
            _reconciledTick         = 0;
            _prediction             = ClientPrediction<TState, TInput>{};
            _listPendingTrigger.clear();
        }

        /** @brief 예측 기록만 새로 시작합니다(예측할 몸을 새로 잡을 때). 입력 틱 번호 · 맞춘 틱은 이어 간다 — 줄이면 서버의 입력 창이 낡은 틱으로 본다. */
        void resetPrediction() { _prediction = ClientPrediction<TState, TInput>{}; }

        /**
         * @brief 흐른 @p seconds 를 쌓아 이번 프레임에 돌 고정 틱 수를 냅니다. 상한을 넘게 밀린 시간은 버린다. 0 이하 · NaN 은 쌓지 않고, `initialize` 전에는 늘 0 이다.
         * @details 시간은 정수 나노초로 쌓는다 — float 초를 쌓고 나누면 틱 경계 근처에서 나눗셈이 정수로 올림돼 남은 시간이 음수가 되거나, 빼기 반복과 나눗셈이 다른 틱 수를 낸다.
         *          정수 누적은 같은 프레임 시간 열에 늘 같은 틱 수를 내므로 서버 · 클라이언트 · 다시 돌리기가 같은 틱을 센다.
         */
        [[nodiscard]] int32 consumeTicks( float32 seconds )
        {
            const int64 frameNanoseconds = toNanoseconds( seconds );
            const int64 tickNanoseconds  = _tickInterval.toNanoseconds();
            if ( frameNanoseconds <= 0 || tickNanoseconds <= 0 )
                return 0; // 간격은 `initialize` 가 받은 양수뿐이다. 받기 전(또는 거절한 뒤)에는 틱을 돌리지 않는다
            _accumulatedNanoseconds += frameNanoseconds;
            const int64 elapsedTicks = _accumulatedNanoseconds / tickNanoseconds;
            if ( elapsedTicks > kMaxTicksPerFrame )
            {
                _accumulatedNanoseconds = 0;
                return kMaxTicksPerFrame;
            }
            _accumulatedNanoseconds -= elapsedTicks * tickNanoseconds;
            return static_cast<int32>( elapsedTicks );
        }

        /** @brief 지난 틱과 다음 틱 사이에서 지금 그리는 비율(0..1)입니다(그리기 보간). */
        float32 computeTickAlpha() const
        {
            const int64 tickNanoseconds = _tickInterval.toNanoseconds();
            return tickNanoseconds > 0 ? MathUtil::saturate( static_cast<float32>( static_cast<float64>( _accumulatedNanoseconds ) / static_cast<float64>( tickNanoseconds ) ) ) : 0.0f;
        }
        Duration getTickInterval() const { return _tickInterval; }

        /** @brief 이번 프레임 의도의 발동을 모읍니다. 발동은 한 프레임만 참이라 입력 틱이 없던 프레임의 것도 다음 입력 틱에 실어야 한다(프레임마다 부른다). */
        void collectTriggers( const vector<ControlTrigger>& listTrigger )
        {
            for ( const ControlTrigger& trigger : listTrigger )
            {
                if ( _listPendingTrigger.size() < kMaxPendingTrigger )
                    _listPendingTrigger.push_back( trigger );
            }
        }
        /** @brief 모은 발동을 @p inoutIntent 에 싣고 실은 만큼 비웁니다. 선에 싣는 상한(`ControlIntent::kMaxTriggers`)을 넘는 것은 다음 입력 틱이 싣는다. */
        void takeTriggers( ControlIntent& inoutIntent )
        {
            const size_t triggerCount = MathUtil::min( _listPendingTrigger.size(), static_cast<size_t>( ControlIntent::kMaxTriggers ) );
            inoutIntent._listTrigger.assign( _listPendingTrigger.begin(), _listPendingTrigger.begin() + static_cast<std::ptrdiff_t>( triggerCount ) );
            _listPendingTrigger.erase( _listPendingTrigger.begin(), _listPendingTrigger.begin() + static_cast<std::ptrdiff_t>( triggerCount ) );
        }
        /** @brief 모은 발동을 버립니다(발동을 낸 폰이 바뀌었다 — 앞 폰 스키마의 버튼을 새 폰에 보내지 않는다). */
        void clearTriggers() { _listPendingTrigger.clear(); }

        /** @brief 이 틱에 이 입력을 적용해 나온 상태를 기억합니다. 마지막으로 기록한 틱의 다음 틱이 아니면 false 입니다(`ClientPrediction::record`). */
        [[nodiscard]] bool record( uint32 tick, const TInput& input, const TState& stateAfter ) { return _prediction.record( tick, input, stateAfter ); }

        /** @brief @p pOwner 가 아직 맞추지 않은 서버의 소유자 상태인가입니다. 참이면 게임이 바이트를 읽어 `reconcile` 을 부릅니다. */
        bool isNewOwnerState( const NetOwnerState* pOwner ) const { return pOwner != nullptr && pOwner->_bPresent == SW_TRUE && pOwner->_inputTick > _reconciledTick; }

        /**
         * @brief 서버 상태(입력 @p serverTick 까지 처리한 것)로 예측을 맞춥니다. 틀렸으면 다시 돌린 최신 상태를, 기록이 밀려났으면 서버 상태를 @p inoutCurrent 에 두고 그 차이를 화면에서 녹입니다.
         * @param getPosition `float3( const TState& )` — 녹일 자리(그리는 몸의 자리)입니다.
         * @param simulate    `TState( const TState&, const TInput& )` — 한 틱입니다(서버와 같은 코드).
         * @param isClose     `bool( const TState&, const TState& )` — 같다고 볼 만큼 가까운가입니다.
         * @return `Corrected` · `TickOverwritten` 이면 @p inoutCurrent 가 바뀌었다(게임이 따로 들고 있는 이전 자리를 같은 만큼 옮긴다).
         */
        template <typename TGetPosition, typename TSimulate, typename TIsClose>
        PredictionReconcileResult reconcile( uint32 serverTick, const TState& serverState, TState& inoutCurrent, TGetPosition&& getPosition, TSimulate&& simulate, TIsClose&& isClose )
        {
            _reconciledTick                        = serverTick;
            const float3                    shown  = getPosition( inoutCurrent );
            const PredictionReconcileResult result = _prediction.reconcile( serverTick, serverState, inoutCurrent, simulate, isClose );
            if ( result == PredictionReconcileResult::TickOverwritten )
                inoutCurrent = serverState; // 예측이 기록보다 앞서 있다 — 서버 상태로 바로 맞춘다(남은 입력은 기록에 없다)
            if ( result == PredictionReconcileResult::Corrected || result == PredictionReconcileResult::TickOverwritten )
                _smoother.addCorrection( shown, getPosition( inoutCurrent ) ); // 보정한 만큼 화면에서 녹인다
            return result;
        }

        /** @brief 보정 오프셋을 @p seconds 만큼 줄입니다(프레임마다). */
        void          updateSmoothing( float32 seconds ) { _smoother.update( seconds ); }
        const float3& getDisplayOffset() const { return _smoother.getOffset(); }

        uint32 getCorrectionCount() const { return _prediction.getCorrectionCount(); }
        uint32 getLatestTick() const { return _prediction.getLatestTick(); }

    private:
        ClientPrediction<TState, TInput> _prediction{};
        PredictionSmoother               _smoother{};
        vector<ControlTrigger>           _listPendingTrigger{}; ///< 다음 입력 틱에 실을 발동 사건
        /** @brief 초를 가장 가까운 정수 나노초로 바꿉니다. 0 이하 · NaN 은 0 입니다. */
        static int64 toNanoseconds( float32 seconds )
        {
            const float64 nanoseconds = static_cast<float64>( seconds ) * static_cast<float64>( constant::time::kNanosecondsPerSecond );
            return nanoseconds > 0.0 ? MathUtil::roundToInt<int64>( nanoseconds ) : 0; // NaN 은 비교가 거짓이라 0 이다
        }

        Duration _tickInterval;
        int64    _accumulatedNanoseconds;
        uint32   _reconciledTick; ///< 마지막으로 맞춘 소유자 상태의 입력 틱
    };
} // namespace sw
