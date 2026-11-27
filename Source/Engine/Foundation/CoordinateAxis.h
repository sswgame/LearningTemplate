/**
 * @file CoordinateAxis.h
 * @brief 월드 좌표의 축 하나(`CoordinateAxis`)와 축 둘이 이루는 평면(`WorldPlane`)입니다. 정렬 · 대칭 축과 격자 · 경로 평면이 같은 값을 쓴다.
 * @details 언리얼 `EAxis` 의 자리다. "없음" 이 있는 축(애니메이션 대칭 `AnimationMirrorAxis`)은 따로 둔다. 없음을 받지 않는 자리에 없음이 들어가지 않게 하려는 것이다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 축 하나입니다. 리플렉션 열거(캐릭터 편집기 대칭 규칙 파일이 이름 `X` · `Y` · `Z` 로 적는다)입니다. */
    ENUM()
    enum class CoordinateAxis : uint8
    {
        X = 0,
        Y,
        Z,
    };

    /** @brief 월드 자리를 내리는 평면입니다. 3D 는 XZ(위 = Y), 2D 는 XY(z = 0)입니다. */
    enum class WorldPlane : uint8
    {
        XZ = 0, ///< 3D 지면(y 가 높이). `NavGrid` 의 평면이다
        XY,     ///< 2D 화면(z = 0)
    };
} // namespace sw
