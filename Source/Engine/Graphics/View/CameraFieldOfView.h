/**
 * @file CameraFieldOfView.h
 * @brief 세로 화각의 허용 범위입니다. 카메라 컴포넌트 · 카메라 프리셋 렌즈 · 시퀀스 렌즈 키가 이 범위 하나를 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    /**
     * @struct CameraFieldOfView
     * @brief 세로 화각 범위입니다. 도 상수는 `PROPERTY( Min · Max )` 가 이름으로 읽고(`Radians` 칸의 범위는 도 단위다), 라디안 상수는 코드가 씁니다.
     * @details 0 이하 · π 이상이면 투영 행렬이 뒤집히거나 무한이 된다. 언리얼 CineCameraComponent 의 화각 ClampMin · ClampMax 자리다.
     */
    struct CameraFieldOfView
    {
        // 도 상수는 float64 다: 생성기가 상수를 double 로 읽어 가장 짧은 글로 스키마에 적으므로, float32 면 5.7 이 5.699999809265137 로 적혀 스키마 해시가 바뀐다.
        static constexpr float64 kMinDegrees = 5.7;
        static constexpr float64 kMaxDegrees = 179.9;
        static constexpr float32 kMinRadians = static_cast<float32>( kMinDegrees ) * MathUtil::kDegreeToRadian;
        static constexpr float32 kMaxRadians = static_cast<float32>( kMaxDegrees ) * MathUtil::kDegreeToRadian;

        /** @brief @p radians 가 범위 안이면 true 입니다(NaN 은 밖). */
        static constexpr bool isInRange( float32 radians ) { return kMinRadians <= radians && radians <= kMaxRadians; }
    };
} // namespace sw
