/**
 * @file FacingDirection.h
 * @brief 2D 캐릭터가 바라보는 4방향입니다. 킷들이 나눠 쓰는 한 벌입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 2D 액션 캐릭터가 바라보는 4방향입니다.
     * @details `ActionCombatRoom.h` 와 `TileStepLocomotion.h` 가 함께 씁니다. 킷마다 따로 선언하지 말 것 —
     *          둘 다 `namespace sw` 라서 두 킷의 헤더를 한 번역 단위에 넣으면 `redefinition of 'FacingDirection'` 로
     *          컴파일이 안 되고, 각 킷이 따로 빌드되는 동안은 드러나지 않습니다.
     */
    ENUM()
    enum class FacingDirection : uint8
    {
        Down = 0,
        Left,
        Right,
        Up
    };

    /** @brief `FacingDirection` 을 다루는 도움 함수입니다. */
    struct FacingDirectionInfo
    {
        static constexpr float32 kAxisDeadZone = 0.2f; ///< 축 입력이 이보다 작으면 바라보는 쪽을 바꾸지 않는다(패드 스틱의 떨림)

        /** @brief 가로 축 입력 @p axisX 로 좌우를 고릅니다. 데드존 안이면 @p inoutFacing 을 그대로 둡니다. */
        static void turnByAxisX( FacingDirection& inoutFacing, float32 axisX )
        {
            if ( axisX > kAxisDeadZone )
                inoutFacing = FacingDirection::Right;
            else if ( axisX < -kAxisDeadZone )
                inoutFacing = FacingDirection::Left;
        }
    };
} // namespace sw
