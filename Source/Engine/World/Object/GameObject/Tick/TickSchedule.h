/**
 * @file TickSchedule.h
 * @brief 컴포넌트 틱의 주기입니다 — 형식이 선언한 주기(`Component::kTickInterval`) · 서브틱 주기(`Component::registerSubTick`)가 이번 프레임에 몇 번 찼는지 셉니다.
 * @details 언리얼 `FTickFunction::TickInterval` 자리다. 언리얼은 틱 함수마다 남은 시간을 들고 식은 목록에서 깨우지만, 여기서는 남은 시간을 들지 않는다 —
 *          씬이 지나온 시간(`SceneTickScheduler`)과 컴포넌트 id 의 위상에서 바로 센다. 그래서 저장 · 상태 해시 · 워커 사이에 옮길 칸이 없고, 같은 시간 · 같은 id 면 어느 실행 ·
 *          어느 모드(파도 · 태스크 · 메인 · 스테이지)에서나 같은 프레임에 돈다. 위상은 id 로 흩어 같은 주기의 컴포넌트들이 한 프레임에 몰리지 않는다.
 *          꺼져 있거나 멈춘 동안 찬 주기는 세지 않는다(다시 켜진 뒤 몰아 돌지 않는다).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/TimeSeconds.h"

namespace sw
{
    /** @struct TickFrameTime @brief 틱 한 프레임의 시간입니다 — 프레임 델타와 씬이 지나온 시간의 이번 프레임 구간(`_startSeconds`, `_endSeconds`]. */
    struct TickFrameTime
    {
        float64     _startSeconds{ 0.0 };
        float64     _endSeconds{ 0.0 };
        GameSeconds _deltaTime{};
        bool        _bDone{ false }; ///< 이 시계는 이 걸음에 들지 않는다(`SceneTimeClocks::beginStep`) — 주기가 없는 틱도 돌지 않는다
    };

    /** @struct TickSchedule @brief 틱 하나가 이번 프레임에 돌 차례입니다. `_intervalCount` 가 0 이면 차례가 아니다(돌지 않는다). */
    struct TickSchedule
    {
        GameSeconds _deltaTime{};        ///< 틱에 넘길 시간 — 주기가 있으면 찬 주기 수만큼의 시간이다
        uint32      _intervalCount{ 0 }; ///< 이번 프레임에 찬 주기 수(주기가 없으면 1)

        // 틱 주기의 셈(파일 머리말)
        static constexpr uint32  kPhaseBitCount = 6;                    ///< 위상 칸 번호의 비트 수
        static constexpr uint32  kPhaseCount    = 1u << kPhaseBitCount; ///< 주기를 나누는 위상 칸 수. 60 fps 에서 1 초 주기까지 한 프레임에 한 칸꼴이다
        static constexpr uint32  kKeyBitCount   = 64;
        static constexpr float64 kSlotCenter    = 0.5; ///< 칸의 가운데

        /**
         * @brief 프레임 번호로 정하는 차례입니다(시간 예산이 아니라 결정적). 위상 @p phase 를 더해 같은 주기의 것이 한 프레임에 몰리지 않게 합니다.
         *        애니메이션 LOD 의 갱신 주기와 중요도 단계의 주기가 같이 씁니다.
         */
        static constexpr bool isOnFrame( uint64 frameIndex, uint32 phase, uint32 period ) { return period <= 1 || ( ( frameIndex + phase ) % period ) == 0; }

        /** @brief 주기 @p interval 인 틱이 이번 프레임에 돌 차례인지, 돌면 얼마만큼인지 셉니다. 주기가 0 이면 늘 한 번(프레임 델타)입니다. */
        static TickSchedule compute( Duration interval, uint64 tickKey, const TickFrameTime& time )
        {
            if ( time._bDone )
                return TickSchedule{};
            if ( interval <= Duration::zero() )
                return TickSchedule{ time._deltaTime, 1 };
            // 씬 시간은 float 델타의 누적이라 주기도 float32 초로 견준다(고정 스텝 델타와 같은 값이어야 프레임마다 한 번씩 찬다).
            const float32 intervalSeconds = interval.toSecondsFloat32();
            const float64 period          = static_cast<float64>( intervalSeconds );
            const float64 phase           = computePhase( tickKey );
            const float64 startIndex      = MathUtil::floor( time._startSeconds / period + phase );
            const float64 endIndex        = MathUtil::floor( time._endSeconds / period + phase );
            const uint32  filledCount     = endIndex > startIndex ? static_cast<uint32>( endIndex - startIndex ) : 0u;
            return TickSchedule{ GameSeconds{ intervalSeconds * static_cast<float32>( filledCount ) }, filledCount };
        }

        /**
         * @brief 길이 @p length 를 주기 @p interval 의 횟수로 바꿉니다. 반올림하며 최소 @p minCount, 최대 int32 최댓값입니다(주기로 세는 지연 · 간격). 주기는 0 보다 길어야 한다.
         * @details 데이터가 준 길이는 int64 나노초 안이지만 고정 스텝 횟수로는 int32 를 넘을 수 있다(1e8 초면 60 억 스텝). 감기면 음수가 되어 "사실상 영원" 이 한 스텝이 된다.
         */
        [[nodiscard]] static int32 computeIntervalCount( Duration interval, Duration length, int32 minCount )
        {
            const int64 period = interval.toNanoseconds();
            const int64 count  = ( length.toNanoseconds() + period / 2 ) / period; // 정수 나노초라 반올림이 기계마다 같다
            return static_cast<int32>( MathUtil::max<int64>( minCount, MathUtil::min<int64>( count, MathUtil::kMaxInt32 ) ) );
        }

    private:
        /**
         * @brief @p tickKey(컴포넌트 id + 서브틱 id)의 위상(주기에 대한 비율, 0 과 1 사이)입니다.
         * @details 잇따른 id 를 황금비로 흩어 어느 개수든 고르게 나뉜다. 칸의 가운데를 쓰므로 프레임 시간이 주기의 정수배여도(고정 스텝) 반올림이 칸 경계를 넘지 않는다.
         */
        static constexpr float64 computePhase( uint64 tickKey )
        {
            const uint64 slot = ( tickKey * RandomMix::kGoldenRatio64 ) >> ( kKeyBitCount - kPhaseBitCount ); // 피보나치 해싱: 곱의 위 비트가 잇따른 id 를 고르게 흩는다
            return ( static_cast<float64>( slot ) + kSlotCenter ) / static_cast<float64>( kPhaseCount );
        }
    };

    /**
     * @struct TickBatchCall
     * @brief 일괄 틱 한 번의 조건입니다 — 한 목록의 원소가 모두 같다. `_subTickID` 가 0 이면 주 틱(`onTick`), 아니면 그 서브틱(`onSubTick`)입니다.
     */
    struct TickBatchCall
    {
        TickFrameTime             _time{};
        uint32                    _subTickID{ 0 };
        Duration                  _interval{};      ///< 주기. 0 이면 매 프레임
        span<const TickFrameTime> _listClockTime{}; ///< 시계별 시간(`SceneTimeClocks`). 비면 모두 `_time`

        /** @brief 시계 @p clock 에 있는 컴포넌트 @p componentID 의 이번 프레임 차례입니다(`TickSchedule::compute`). */
        TickSchedule computeSchedule( uint64 componentID, uint16 clock ) const
        {
            return TickSchedule::compute( _interval, componentID + _subTickID, clock < _listClockTime.size() ? _listClockTime[clock] : _time );
        }
    };
} // namespace sw
