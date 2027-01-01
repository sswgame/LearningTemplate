/**
 * @file NetSelfPose.h
 * @brief 평면을 걷는 내 몸 하나를 클라이언트가 예측해 그리는 자리(`NetSelfPose`)와, 호스트가 그 입력을 어디까지 치렀는지 세는 값(`NetInputAck`)입니다.
 * @details 남의 몸은 `NetPoseTrack` 이 표본 두 간격 뒤에서 이어 그린다. 내 몸까지 그렇게 그리면 누른 뒤 0.13~0.2 초가 지나야 움직이므로, 내 입력을 이쪽에서 바로 적용한다.
 *          판정은 호스트의 판 그대로다 — 규칙 상태는 받은 값이고 여기서 얻는 것은 그리는 자리뿐이다. 기록 · 다시 시뮬레이션은 `ClientPrediction`, 보정 녹이기는 `PredictionSmoother` 가 한다.
 *          입력은 드물게 가고 다음 입력까지 유지된다. 그래서 입력에 예측 틱을 실어 보내고, 호스트는 "그 틱 + 그 입력으로 흐른 시간" 을 자리와 함께 돌려준다.
 *          언리얼 `UCharacterMovementComponent` 의 자율 프록시(예측 → `ClientAdjustPosition` → 다시 이동)와 같은 자리다. 게임 스레드 하나가 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Network/Replication/ClientPrediction.h"
#include "Foundation/Network/Replication/NetClock.h"

namespace sw
{
    /**
     * @class NetInputAck
     * @brief 호스트: 원격 사람 하나의 입력에 실려 온 번호와, 그 입력이 걸린 뒤 흐른 시간입니다. 번호는 예측 틱이거나, 보낸 쪽이 예측 틱으로 되돌릴 수 있는 입력 차례입니다.
     * @details 클라이언트가 준 값이라 판정에 쓰지 않고 그대로 돌려주기만 한다.
     */
    class NetInputAck
    {
    public:
        NetInputAck()
            : _inputKey{ 0 }
            , _elapsedSeconds{ 0.0f }
            , _bReceived{ SW_FALSE }
        {
        }

        /** @brief 떠났거나 자리를 돌려준 사람의 것을 잊습니다. */
        void reset() { *this = NetInputAck{}; }
        /** @brief 번호 @p inputKey 가 실린 새 입력이 걸렸습니다. */
        void receive( uint32 inputKey )
        {
            _inputKey       = inputKey;
            _elapsedSeconds = 0.0f;
            _bReceived      = SW_TRUE;
        }
        /** @brief 걸린 입력으로 판이 @p frameTime 만큼 흘렀습니다. 받은 입력이 없으면 세지 않습니다. */
        void advance( GameSeconds frameTime ) { _elapsedSeconds += _bReceived == SW_TRUE ? frameTime.count() : 0.0f; }

        uint32 getInputKey() const { return _inputKey; }
        /** @brief 걸린 입력으로 흐른 틱 수입니다. */
        uint32 computeServedTicks() const { return MathUtil::roundToInt<uint32>( _elapsedSeconds / NetClock::kTickStep ); }
        /** @brief 번호가 예측 틱일 때, 지금 자리가 클라이언트의 어느 예측 틱 뒤의 자리인지입니다. 0 은 아직 입력을 받지 않았다는 뜻입니다. */
        uint32 computeTick() const { return _inputKey + computeServedTicks(); }

    private:
        uint32  _inputKey;
        float32 _elapsedSeconds;
        uint8   _bReceived;
    };

    /**
     * @class NetInputTickLog
     * @brief 클라이언트: 예측 틱 대신 차례로 보내는 입력이, 어느 예측 틱 뒤부터 쓰였는지의 기록입니다.
     * @details 틱마다 그 틱에 처음 보낸 차례 하나만 적는다. 한 틱에 몇 번을 보내든(높은 화면 프레임) 칸 수가 곧 시간이라 `ClientPrediction` 의 기록과 같은 길이를 덮는다.
     */
    class NetInputTickLog
    {
    public:
        static constexpr uint32 kCapacity = 128; ///< `ClientPrediction` 의 기록 수(60 Hz 에서 약 2 초)

        NetInputTickLog()
            : _listEntry{}
            , _latestSequence{ 0 }
        {
        }

        void reset() { *this = NetInputTickLog{}; }
        /** @brief 차례 @p sequence 의 입력을 예측 틱 @p tick 뒤부터 씁니다. 차례는 늘어나기만 하고, 되돌아가면 새 세션으로 보고 앞의 기록을 잊습니다. */
        void record( uint32 sequence, uint32 tick )
        {
            if ( sequence <= _latestSequence )
                _listEntry.clear();
            _latestSequence = sequence;
            if ( _listEntry.empty() || _listEntry.back()._tick != tick )
                _listEntry.push( Entry{ sequence, tick } );
        }
        /** @brief 차례 @p sequence 를 쓰기 앞의 예측 틱입니다. 보낸 적이 없거나 기록보다 오래됐으면 값이 없습니다. */
        optional<uint32> findTick( uint32 sequence ) const
        {
            if ( sequence > _latestSequence )
                return nullopt;
            for ( uint32 index = _listEntry.size(); index > 0; --index )
            {
                const Entry& entry = _listEntry[index - 1];
                if ( entry._firstSequence <= sequence )
                    return optional<uint32>{ entry._tick };
            }
            return nullopt;
        }

    private:
        struct Entry
        {
            uint32 _firstSequence{ 0 }; ///< 이 틱에 처음 보낸 차례
            uint32 _tick{ 0 };
        };

        RingBuffer<Entry, kCapacity> _listEntry;
        uint32                       _latestSequence;
    };

    /**
     * @class NetSelfPose
     * @brief 클라이언트: 내 몸의 예측 자리입니다. 이동 규칙은 호스트와 같은 함수를 @p simulate(`float2( const float2& position, const float2& move, float32 seconds )`)로 받습니다.
     * @code
     *     if ( bNewSample )
     *         self.reconcile( inputAck, servedPosition, simulate );                     // 새 표본마다
     *     input._tick = self.getTick();                                                 // 보낼 때
     *     self.update( frameTime, bPredict, tracked, servedPosition, sentMove, simulate ); // 보낸 뒤 프레임마다
     *     const float2 shown = self.computeShown( tracked );
     * @endcode
     */
    class NetSelfPose
    {
    public:
        static constexpr float32 kTolerance = 0.25f;       ///< 이 안의 차이는 맞은 예측으로 본다(m). 틱 반올림과 입력이 호스트의 프레임에 걸리는 차이를 덮는다(`SeatPawnReplicationClient` 와 같은 값)
        static constexpr uint32  kMaxAck    = 0x7fffffffu; ///< 받아들이는 가장 큰 확인 틱(60 Hz 로 약 1 년). 여기서 uint32 끝까지도 1 년이라 틱이 감기지 않는다

        NetSelfPose()
            : _position{ 0.0f, 0.0f }
            , _shownPosition{ 0.0f, 0.0f }
            , _tick{ 0 }
            , _startTick{ 0 }
            , _bPredicted{ SW_FALSE }
        {
        }

        /** @brief 예측 · 보정 · 틱을 비웁니다(새 판). */
        void reset() { *this = NetSelfPose{}; }
        /** @brief 자리의 기준이 바뀌어(다른 갑판으로 건너갔다) 앞의 예측과 남은 보정을 버립니다. 틱은 이어 셉니다. 다음 `update` 가 새 자리에서 다시 시작합니다. */
        void clearPrediction()
        {
            _prediction = ClientPrediction<float2, float2>{};
            _smoother   = PredictionSmoother{};
            _bPredicted = SW_FALSE;
        }

        /** @brief 지금 예측 틱입니다. 입력에 실으면 그 입력은 다음 틱부터 쓰인다. 예측하지 않는 동안에도 흐릅니다. */
        uint32 getTick() const { return _tick; }
        bool   isPredicted() const { return _bPredicted == SW_TRUE; }
        uint32 getCorrectionCount() const { return _prediction.getCorrectionCount(); }

        /** @brief 호스트가 예측 틱 @p inputAck 까지 치른 내 자리 @p served 를 받았습니다. 어긋났으면 거기서 남은 입력을 다시 돌리고 차이를 화면에서 녹입니다. 맞았으면 `Matched` 입니다. `kMaxAck` 을 넘는 확인은 버립니다. */
        template <typename TSimulate>
        PredictionReconcileResult reconcile( uint32 inputAck, const float2& served, TSimulate&& simulate )
        {
            const bool bBeforeStart = isPredicted() && inputAck <= _startTick; // 예측을 시작하기 전의 자리다
            if ( bBeforeStart )
                return PredictionReconcileResult::Matched;
            if ( inputAck > kMaxAck )
                return PredictionReconcileResult::TickAhead; // 정상 호스트는 보내지 않는다. 따라가면 틱이 uint32 끝에서 감겨 기록이 끊긴다
            if ( inputAck > _tick )
            {
                // 이쪽이 멈춘 동안의 시간을 버려 호스트보다 적게 셌다. 다시 맞추지 않으면 뒤의 확인도 늘 앞선다
                _tick = inputAck;
                if ( isPredicted() )
                    restart( _position, served );
                return PredictionReconcileResult::TickAhead;
            }
            if ( isPredicted() == false )
                return PredictionReconcileResult::Matched;
            const float2 before = _position;
            const auto   step   = [&simulate]( const float2& position, const float2& move )
            { return simulate( position, move, NetClock::kTickStep ); };
            const auto isClose = []( const float2& left, const float2& right )
            { return float2::getDistance( left, right ) <= kTolerance; };
            const PredictionReconcileResult result = _prediction.reconcile( inputAck, served, _position, step, isClose );
            if ( result == PredictionReconcileResult::TickOverwritten )
                restart( before, served ); // 기록보다 오래 밀렸다. 남은 입력이 없으므로 호스트의 자리를 쓴다
            if ( result == PredictionReconcileResult::Corrected )
            {
                _shownPosition = _shownPosition + ( _position - before ); // `update` 앞에 그려도 보정이 두 번 들지 않는다
                addCorrection( before, _position );
            }
            return result;
        }

        /**
         * @brief 프레임에 한 번 틱을 흘리고, @p bPredict 면 호스트에 보낸 이동 @p move 를 바로 적용합니다.
         * @param tracked 예측하지 않을 때 그릴 자리(표본을 이은 자리)입니다. 예측을 켜고 끌 때 여기와의 차이를 녹입니다.
         * @param served  호스트가 마지막으로 보낸 자리입니다. 예측은 여기서 시작합니다.
         */
        template <typename TSimulate>
        void update( GameSeconds frameTime, bool bPredict, const float2& tracked, const float2& served, const float2& move, TSimulate&& simulate )
        {
            if ( bPredict && isPredicted() == false )
            {
                restart( tracked, served );
                _bPredicted = SW_TRUE;
            }
            else if ( bPredict == false && isPredicted() )
            {
                addCorrection( _shownPosition, tracked );
                _bPredicted = SW_FALSE;
            }
            _smoother.update( frameTime.count() );
            const int32 tickCount = _timestep.consume( frameTime ).getCount();
            for ( int32 index = 0; index < tickCount; ++index )
            {
                ++_tick;
                if ( isPredicted() == false )
                    continue;
                _position = simulate( _position, move, NetClock::kTickStep );
                (void)_prediction.record( _tick, move, _position ); // 틱은 하나씩 이어지고 번호가 뛰면 `restart` 가 기록을 비운다
            }
            // 틱이 차지 않은 프레임에도 움직인다
            _shownPosition = isPredicted() ? simulate( _position, move, _timestep.getAccumulator() ) : tracked;
        }

        /** @brief 이번 프레임에 그릴 내 자리입니다. 예측하지 않으면 @p tracked 에 남은 보정만 더합니다. */
        float2 computeShown( const float2& tracked ) const
        {
            const float3& offset = _smoother.getOffset();
            return ( isPredicted() ? _shownPosition : tracked ) + float2{ offset._x, offset._z };
        }

    private:
        /** @brief 기록을 비우고 @p position 에서 다시 예측합니다. @p before 는 그 앞에 그리던 자리입니다(`_position` 을 넘기므로 값으로 받는다). */
        void restart( float2 before, const float2& position )
        {
            _prediction    = ClientPrediction<float2, float2>{};
            _position      = position;
            _shownPosition = position;
            _startTick     = _tick;
            addCorrection( before, position );
        }
        void addCorrection( const float2& before, const float2& after ) { _smoother.addCorrection( float3::fromHorizontal( before ), float3::fromHorizontal( after ) ); }

    private:
        ClientPrediction<float2, float2> _prediction{}; ///< 키는 예측 틱, 입력 칸은 그 틱의 이동
        PredictionSmoother               _smoother{};
        FixedTimestep                    _timestep{};
        float2                           _position;      ///< 마지막 틱의 자리
        float2                           _shownPosition; ///< 이번 프레임의 자리(보정 앞)
        uint32                           _tick;
        uint32                           _startTick; ///< 지금 예측을 시작한 틱. 그 앞의 확인은 견줄 기록이 없다
        uint8                            _bPredicted;
    };
} // namespace sw
