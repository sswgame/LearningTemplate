/**
 * @file FacingDirection.h
 * @brief 2D 캐릭터가 바라보는 4방향입니다. 킷들이 나눠 쓰는 한 벌입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 2D 액션 캐릭터가 바라보는 4방향입니다.
     * @details `ActionCombatRoom.h` 와 `OverworldTileMover.h`(`TileStepLocomotion`)가 함께 씁니다. 킷마다 따로 선언하지 말 것 —
     *          둘 다 `namespace sw` 라서 두 킷의 헤더를 한 번역 단위에 넣으면 `redefinition of 'FacingDirection'` 로
     *          컴파일이 안 되고, 각 킷이 따로 빌드되는 동안은 드러나지 않습니다.
     */
    ENUM()
    enum class FacingDirection : uint8
    {
        Down = 0,
        Left,
        Right,
        Up,
    };

    /** @brief `FacingDirection` 의 값 도우미입니다. 화면 위가 -y 다(타일 맵 행 · 룸 평면이 같다). */
    struct FacingDirectionInfo
    {
        static constexpr int32   kStepBackward = -1;   ///< 축의 음 방향 한 칸(왼쪽 · 위)
        static constexpr int32   kStepForward  = 1;    ///< 축의 양 방향 한 칸(오른쪽 · 아래)
        static constexpr float32 kAxisDeadZone = 0.2f; ///< 축 입력이 이보다 작으면 바라보는 쪽을 바꾸지 않는다(패드 스틱의 떨림)

        /** @brief 바라보는 쪽으로 한 칸 갈 때의 x 변위입니다. */
        static constexpr int32 getStepX( FacingDirection facing )
        {
            if ( facing == FacingDirection::Left )
                return kStepBackward;
            return facing == FacingDirection::Right ? kStepForward : 0;
        }
        /** @brief 바라보는 쪽으로 한 칸 갈 때의 y 변위입니다. */
        static constexpr int32 getStepY( FacingDirection facing )
        {
            if ( facing == FacingDirection::Up )
                return kStepBackward;
            return facing == FacingDirection::Down ? kStepForward : 0;
        }
        /** @brief 평면 변위 (@p deltaX, @p deltaY) 가 가리키는 쪽입니다. 가로가 세로 이상이면 좌우, 아니면 위아래이고 변위가 0 이면 오른쪽입니다. */
        static constexpr FacingDirection fromOffset( float32 deltaX, float32 deltaY )
        {
            if ( MathUtil::abs( deltaX ) >= MathUtil::abs( deltaY ) )
                return deltaX < 0.0f ? FacingDirection::Left : FacingDirection::Right;
            return deltaY < 0.0f ? FacingDirection::Up : FacingDirection::Down;
        }
        /** @brief 가로 축 입력 @p axisX 로 좌우를 고릅니다. 데드존 안이면 @p inoutFacing 을 그대로 둡니다. */
        static void turnByAxisX( FacingDirection& inoutFacing, float32 axisX )
        {
            if ( axisX > kAxisDeadZone )
                inoutFacing = FacingDirection::Right;
            else if ( axisX < -kAxisDeadZone )
                inoutFacing = FacingDirection::Left;
        }

        /**
         * @brief 방향마다 따로 둔 스프라이트 애니메이션의 이름을 줄기 @p inoutName 뒤에 맺습니다 — `<줄기>_<방향의 열거자 이름>`(`walk` → `walk_Down`).
         * @details 스프라이트 클립 데이터의 애니메이션 이름이 이 꼴 하나를 따른다. 방향 애니메이션을 트는 뷰(`DirectionalSpriteComponent` · `OverworldWalkerViewComponent`)가 이름을 따로 짓지 않는다.
         */
        static void appendAnimationSuffix( string& inoutName, FacingDirection facing )
        {
            inoutName += '_';
            inoutName += EnumNameCache::getEnumName( facing );
        }
        /** @brief (방향, 움직임) 짝의 번호입니다. 방향 애니메이션을 트는 뷰가 프레임마다 이름을 짓고 견주지 않게 지금 트는 것을 이 번호로 든다. */
        static constexpr int32 makeAnimationKey( FacingDirection facing, bool bMoving ) { return static_cast<int32>( facing ) * 2 + ( bMoving ? 1 : 0 ); }
    };
} // namespace sw
