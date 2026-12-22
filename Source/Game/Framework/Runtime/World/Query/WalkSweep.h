/**
 * @file WalkSweep.h
 * @brief 바디 없이 자리만 옮기는 몸(점 이동 디렉터의 사람 · 농부)의 한 걸음을 씬의 막는 바디에 맞춥니다.
 * @details 몸 반지름의 구를 평면으로 쓸어 닿는 데까지 걷고 남은 걸음은 벽을 따라 미끄러진다(언리얼 `SweepSingle` + `SlideAlongSurface`).
 *          캐릭터 컨트롤러를 쓰는 몸은 그쪽이 같은 일을 하므로 쓰지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;

    class GameObjectManager;

    /** @struct WalkSweep @brief 파일 머리말 참고. 물리를 묻는 함수라 게임 스레드에서만 부릅니다. */
    struct SW_GAME_API WalkSweep
    {
        static constexpr float32 kSkin = 0.02f; ///< 벽 · 땅에 닿은 채로 쓸지 않게 남기는 틈(m) — 몸의 구 가운데는 땅에서 반지름 + 이 값 위에 둔다

        /**
         * @brief 구 가운데 @p center(씬 로컬)에서 평면으로 @p delta(x · z) 만큼 걸어 닿는 구 가운데입니다.
         * @details 막는 바디가 없는 씬이면 그대로 걷는다. 벽에서 멀어지는 걸음은 겹친 채 시작해도 막지 않는다(빠져나온다).
         */
        static float3 slide( const GameObjectManager& manager, const float3& center, const float2& delta, float32 radius );
        /**
         * @brief 발이 절대 자리 @p foot 에 선 몸이 평면으로 @p delta 만큼 걸어 실제로 간 걸음입니다(`slide` 의 땅 위 몸).
         * @param pManager 씬이 없는 몸(테스트가 씬 없이 만든 디렉터)이면 nullptr 를 적는다 — 그때 막는 바디가 없다.
         */
        static float2 walkOnGround( const GameObjectManager* pManager, const AbsolutePosition& foot, const float2& delta, float32 radius );
        /** @brief 땅 높이 0 의 절대 자리 @p ground(x · z)에 선 몸이 @p delta 만큼 걸어(`walkOnGround`) 닿은 자리를 [@p min, @p max] 로 자른 새 자리입니다. 점 이동 디렉터의 플레이어 한 걸음이다. */
        static float2 walkWithin( const GameObjectManager* pManager, const float2& ground, const float2& delta, float32 radius, const float2& min, const float2& max );
    };

    /**
     * @struct GroundWalkSettings
     * @brief 점 이동 디렉터(JRPG · 몬스터 수집 · 몬스터 사냥)의 플레이어가 걷는 설정입니다 — 빠르기 · 몸 반지름 · 걸을 수 있는 네모.
     * @details 설정만 든다. 자리(RuntimeState)와 입력 축(Transient)은 싣는 역할이 달라 디렉터 칸으로 둔다 — 한 구조체에 섞으면 설정이 세이브에 실리거나 자리가 빠진다.
     *          네모의 기본값은 디렉터마다 달라 디렉터가 칸 기본값으로 준다.
     */
    REFLECT()
    struct SW_GAME_API GroundWalkSettings
    {
        REFLECT_BODY();

        // 네모가 앞이라 디렉터는 `{ min, max }` 만 적고 빠르기 · 반지름은 아래 기본값을 받는다.
        PROPERTY( DisplayName = "Min", Tooltip = "Lowest ground-plane corner the player can walk to" )
        float2 _min{ 0.0f, 0.0f };
        PROPERTY( DisplayName = "Max", Tooltip = "Highest ground-plane corner the player can walk to" )
        float2 _max{ 0.0f, 0.0f };
        PROPERTY( DisplayName = "Move Speed", Min = 0.0, Units = "m/s" )
        float32 _moveSpeed{ 4.0f };
        PROPERTY( DisplayName = "Body Radius", Tooltip = "Radius of the walking body against the static bodies of the scene", Min = 0.05, Units = m )
        float32 _bodyRadius{ 0.3f };

        /** @brief 땅 위 절대 자리 @p ground 에서 입력 축 @p move 로 @p deltaTime 초 걸어(`WalkSweep::walkWithin`) 닿은 새 자리입니다. */
        float2 walk( const GameObjectManager* pManager, const float2& ground, const float2& move, float32 deltaTime ) const
        {
            return WalkSweep::walkWithin( pManager, ground, move * ( _moveSpeed * deltaTime ), _bodyRadius, _min, _max );
        }

        /** @brief @p inoutGround 를 `walk` 로 옮기고 간 거리를 걸음(@p stepLength m) 단위로 @p inoutStride 에 쌓아 이번에 찬 걸음 수를 냅니다(걸음 조우). */
        [[nodiscard]] int32 walkSteps( const GameObjectManager* pManager, float2& inoutGround, const float2& move, float32 deltaTime, float32 stepLength, RateAccumulator& inoutStride ) const
        {
            const float2 before = inoutGround;
            inoutGround         = walk( pManager, before, move, deltaTime );
            inoutStride.add( float2::getDistance( before, inoutGround ) / stepLength );
            return inoutStride.takeWhole();
        }
    };
} // namespace sw
