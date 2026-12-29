/**
 * @file GroundDeformationGrid.h
 * @brief 깊은 눈 · 모래 — 상자 범위의 깊이를 월드에 고정된 CPU 격자로 들고, 지나간 자리를 파헤치며, 남은 깊이만큼 걷는 속도를 늦춥니다.
 * @details 게임플레이가 읽는 깊이의 정본은 이 격자다. 보이는 골은 `SurfaceDeformSubsystem` 도장(카메라를 따라가는 창, 전용 서버에는 없다)이고 판정에 읽지 않는다.
 *          범위(레벨 마스크)는 오브젝트의 로컬 XZ 상자 `_halfExtents` 다. 칸은 파인 깊이(cm)라 0 이 새 눈이고, `_refillSpeed` 로 다시 쌓인다(적설 · 모래 흘러내림).
 *          걷는 속도는 `CharacterControllerComponent::applyMoveScale`(여러 저항 중 가장 작은 값)로 넘긴다. 읽는 자리는 가는 쪽 몸 앞이라 자기가 낸 길에서는 덜 늦다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Environment/Surface/SurfaceStampDef.h"
#include "Engine/World/Object/Component/Component.h"

namespace sw
{
    struct VFXEffectDef;

    /** @brief 파인 깊이(cm) 격자의 계산입니다. 칸 배열은 주인이 들고 상태에 싣습니다. 점은 범위 가운데가 원점인 로컬 m 입니다. */
    struct SW_GAME_API GroundDeformationGrid
    {
        static constexpr float32 kStepsPerMeter = 100.0f; ///< 칸 깊이 한 단계 = 1 cm
        static constexpr float32 kMaxStepCount  = 255.0f; ///< 칸 한 바이트의 상한
        static constexpr float32 kMinCellSize   = 0.05f;

        uint32  _columnCount{ 0 };
        uint32  _rowCount{ 0 };
        float32 _cellSize{ 0.25f };

        /** @brief 반 크기(@p halfX, @p halfZ) 상자를 덮는 격자입니다. 한 변이 @p maxSide 칸을 넘으면 칸을 키워 상자 전체를 덮습니다. */
        [[nodiscard]] static GroundDeformationGrid make( float32 halfX, float32 halfZ, float32 cellSize, uint32 maxSide );
        /** @brief 되메움 잔량에 @p added (m) 를 더하고, 이번에 메울 칸 단계 수를 뺍니다. 잔량은 칸 상한에서 멈춰 오래 비운 뒤의 남는 몫이 새 자국을 지우지 않습니다. */
        [[nodiscard]] static uint8 takeRefillSteps( float32& inoutCarry, float32 added );
        /** @brief 점 (@p x, @p z) 의 칸 번호입니다. 범위 밖이면 `_columnCount * _rowCount` 입니다. */
        [[nodiscard]] uint32 findCell( float32 x, float32 z ) const;
        uint32               getCellCount() const { return _columnCount * _rowCount; }
        /** @brief 반지름 @p radius 안의 칸을 @p carveDepth (cm) 까지 팝니다(더 깊은 칸은 그대로). 덜 파였던(절반 미만) 칸을 판 수를 돌려줍니다 — 새 눈을 헤칠 때만 가루가 인다. */
        uint32 carve( vector<uint8>& inoutListCellDepth, float32 x, float32 z, float32 radius, uint8 carveDepth ) const;
        /** @brief 모든 칸을 @p amount (cm) 만큼 되메웁니다. */
        static void refill( vector<uint8>& inoutListCellDepth, uint8 amount );
        /** @brief 남은 깊이 @p remaining (m) 의 걷는 속도 계수입니다. 0 이면 1, @p fullDepth 이상이면 @p minScale. */
        [[nodiscard]] static float32 computeMoveScale( float32 remaining, float32 fullDepth, float32 minScale );
    };
} // namespace sw
