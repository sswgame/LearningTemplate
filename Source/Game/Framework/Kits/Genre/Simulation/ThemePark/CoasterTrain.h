/**
 * @file CoasterTrain.h
 * @brief 롤러코스터 열차 물리(중력, 구름 저항, 공기 저항, 체인, 부스터, 브레이크)와 승차 평가(흥분, 강도, 멀미)를 구현합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) 물리 매개변수
    // ------------------------------------------------------------------------------
    // 열차 물리 상수(`CoasterPhysicsParams`)와 평가 계수(`CoasterRatingWeights`)는 규칙 자산이라 코스터 레이아웃 카탈로그 곁(CoasterTrack.h)에 있다(감사 K-4).
} // namespace sw

namespace sw
{
    struct CoasterStepTag;
    /** @brief 열차 적분의 고정 걸음 수입니다(한 걸음은 `CoasterPhysicsParams::_fixedStep`). 공원에서 열차는 끝없이 돌므로 시간을 float 로 쌓지 않는다. */
    using CoasterStep = StepCount<CoasterStepTag>;

    /** @brief 탑승자가 느끼는 G 입니다(중력 포함이며 1 은 서 있을 때). 수직은 좌석 위 방향이 +, 수평은 오른쪽이 + 입니다. */
    struct CoasterGForce
    {
        float32 _vertical{ 1.0f };
        float32 _lateral{ 0.0f };
        float32 _longitudinal{ 0.0f };
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) 열차
    // ------------------------------------------------------------------------------
    /**
     * @class CoasterTrain
     * @brief 트랙 위 거리 `s` 와 속도 `v` 하나로 도는 열차입니다. 차량은 같은 속도로 뒤따릅니다(`getCarFrame`).
     * @details 적분은 고정 간격의 반암시적 오일러이다. `a = -g·forward.y - μg·sign(v) - k·v|v|` 로 가속한 다음, 구간 표시(체인, 부스터, 브레이크, 스테이션)가
     *          속도를 고친다. 속도가 음수가 될 수 있다(언덕을 못 넘으면 뒤로 굴러 내려오며, 실제 코스터의 롤백과 같다). G 는 속도 벡터의 차분과 중력으로 구한다.
     *          트랙은 빌려 쓰므로 열차보다 오래 살아야 한다.
     */
    class SW_KIT_API CoasterTrain
    {
    public:
        /** @brief 세이브에서 받는 속도의 절댓값 상한(m/s)입니다. 가장 빠른 실제 코스터(약 67 m/s)의 세 배쯤이고, 이보다 빠른 저장 값은 거절한다. */
        static constexpr float32 kMaxSavedSpeed = 200.0f;

        CoasterTrain();

        /**
         * @brief 트랙과 매개변수를 정하고 @p startDistance 에 멈춘 채로 둡니다.
         * @return 적분 간격이 1/2000..1/30 초 밖이거나 중력이 0 이하(G 의 분모다)이거나 다른 상수가 음수이면 오류를 남기고 false 입니다(가까운 값으로 자르지 않는다). 그러면 열차는 그대로입니다.
         */
        [[nodiscard]] bool initialize( const CoasterTrack* pTrack, const CoasterPhysicsParams& params, float32 startDistance = 0.0f );
        /** @brief @p deltaTime 만큼 진행합니다(고정 간격으로 나눠 돕니다). */
        void step( GameSeconds frameTime );

        /** @brief 위치를 바꿉니다(속도는 그대로이고 바퀴 수는 0 이 됩니다). */
        void setDistance( float32 distance );
        void setSpeed( float32 speed ) { _speed = speed; }

        float32 getDistance() const { return _distance; }
        float32 getSpeed() const { return _speed; }
        float32 getElapsedTime() const { return _stepCount.getElapsed( StepSeconds{ _params._fixedStep } ).count(); }
        /** @brief 시작점을 앞으로 지난 횟수를 반환합니다(닫힌 회로). 뒤로 지나면 하나 줄어듭니다. */
        int32                getLapCount() const { return _lapCount; }
        const CoasterGForce& getGForce() const { return _gForce; }
        /** @brief 앞 차량의 좌표계를 반환합니다. */
        CoasterTrackFrame getFrame() const;
        /** @brief @p carIndex 번째 차량(0 이 맨 앞)의 좌표계를 반환합니다. 앞 차량에서 @p carSpacing x 번호만큼 뒤에 있습니다. */
        CoasterTrackFrame   getCarFrame( uint32 carIndex, float32 carSpacing ) const;
        const CoasterTrack* getTrack() const { return _pTrack; }

    private:
        void integrate( StepSeconds step );

    private:
        CoasterPhysicsParams _params;
        CoasterGForce        _gForce;
        float3               _previousVelocity;
        const CoasterTrack*  _pTrack;
        float32              _distance;
        float32              _speed;
        CoasterStep          _stepCount;
        FixedStepTimer       _stepTimer;
        int32                _lapCount;
        uint8                _bHasPreviousVelocity;
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 3) 승차 평가: 롤러코스터 타이쿤의 세 평가 축
    // ------------------------------------------------------------------------------
    /**
     * @brief 한 바퀴를 탄 결과입니다. 평가 셋은 0..10 이며 롤러코스터 타이쿤과 같은 축(흥분, 강도, 멀미)입니다. 식은 단순하게 따로 정했습니다.
     * @details 에어타임은 수직 G 가 0 아래인 시간이고, 뒤집힘은 좌석 위가 땅을 향했다가 돌아온 횟수이며, 낙하는 2 m 넘게 내려간 구간 수이다.
     */
    struct SW_KIT_API CoasterRideStats
    {
        float32 _lapTime{ 0.0f };
        float32 _length{ 0.0f };
        float32 _maxSpeed{ 0.0f };
        float32 _averageSpeed{ 0.0f };
        float32 _maxHeight{ 0.0f };
        float32 _maxDropHeight{ 0.0f };
        float32 _maxVerticalG{ 1.0f };
        float32 _minVerticalG{ 1.0f };
        float32 _maxLateralG{ 0.0f };
        float32 _airtime{ 0.0f };
        float32 _excitement{ 0.0f };
        float32 _intensity{ 0.0f };
        float32 _nausea{ 0.0f };
        uint32  _dropCount{ 0 };
        uint32  _inversionCount{ 0 };
        uint8   _bCompleted{ SW_FALSE }; ///< 한 바퀴를 돌아 시작점을 지났는지 나타낸다
        uint8   _bStalled{ SW_FALSE };   ///< 어디선가 멈춰 버렸는지 나타낸다(언덕을 못 넘은 경우)

        /**
         * @brief 열차를 거리 0 · 속도 0 에서 띄워 한 바퀴를 실시간 열차와 같은 물리로 돌리고 결과를 냅니다(타이쿤의 "테스트 운행").
         * @details @p maxTime 초 안에 한 바퀴를 못 돌거나 멈추면 `_bCompleted` 가 꺼진 채 끝난다.
         */
        static CoasterRideStats analyze( const CoasterTrack& track, const CoasterPhysicsParams& params, float32 maxTime = 600.0f );
        /** @brief 측정값으로 세 평가를 채웁니다. `analyze` 가 호출하며, 측정을 따로 모은 쪽도 쓸 수 있게 공개합니다. */
        static void computeRatings( CoasterRideStats& inoutStats, const CoasterRatingWeights& weights );
    };
} // namespace sw
