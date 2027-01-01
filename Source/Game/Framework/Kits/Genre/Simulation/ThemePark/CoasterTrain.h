/**
 * @file CoasterTrain.h
 * @brief 롤러코스터 열차 물리(중력, 구름 저항, 공기 저항, 체인, 부스터, 브레이크)를 구현합니다. 승차 평가의 형식은 `CoasterTrack.h` 의 `CoasterRideStats` 이고 몸통은 이 짝의 .cpp 에 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CoasterStepTag;
    /** @brief 열차 적분의 고정 걸음 수입니다(한 걸음은 `CoasterPhysicsParams::_fixedStep`). 공원에서 열차는 끝없이 돌므로 시간을 float 로 쌓지 않는다. */
    using CoasterStepCount = StepCount<CoasterStepTag>;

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
        /** @brief 탑승자가 느끼는 G 입니다(중력 포함이며 1 은 서 있을 때). 수직은 좌석 위 방향이 +, 수평은 오른쪽이 + 입니다. */
        struct GForce
        {
            float32 _vertical{ 1.0f };
            float32 _lateral{ 0.0f };
            float32 _longitudinal{ 0.0f };
        };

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
        int32         getLapCount() const { return _lapCount; }
        const GForce& getGForce() const { return _gForce; }
        /** @brief 앞 차량의 좌표계를 반환합니다. */
        CoasterTrackFrame getFrame() const;
        /** @brief @p carIndex 번째 차량(0 이 맨 앞)의 좌표계를 반환합니다. 앞 차량에서 @p carSpacing x 번호만큼 뒤에 있습니다. */
        CoasterTrackFrame   getCarFrame( uint32 carIndex, float32 carSpacing ) const;
        const CoasterTrack* getTrack() const { return _pTrack; }

    private:
        void integrate( StepSeconds step );

    private:
        CoasterPhysicsParams _params;
        GForce               _gForce;
        float3               _previousVelocity;
        const CoasterTrack*  _pTrack;
        float32              _distance;
        float32              _speed;
        CoasterStepCount     _stepCount;
        FixedTimestep        _timestep;
        int32                _lapCount;
        uint8                _bHasPreviousVelocity;
    };
} // namespace sw
