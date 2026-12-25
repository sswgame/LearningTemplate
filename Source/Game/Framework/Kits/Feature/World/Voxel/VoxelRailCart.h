/**
 * @file VoxelRailCart.h
 * @brief 레일 블록을 따라 구르는 수레입니다. 레일 칸에서 앞 · 왼쪽 · 오른쪽의 같은 높이, 한 칸 위, 한 칸 아래에 있는 레일로 이어집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class VoxelWorld;

    /** @brief 수레의 빠르기 규칙입니다. 값은 데이터(`VoxelGameModeComponent` 의 `_cartRules`)에 있습니다. */
    REFLECT()
    struct SW_KIT_API VoxelRailCartRules
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0.1 )
        float32 _maxSpeed{ 0.0f }; ///< 초당 칸
        PROPERTY( Required, Min = 0.0 )
        float32 _pushAcceleration{ 0.0f }; ///< 탄 사람이 밀 때
        PROPERTY( Required, Min = 0.0 )
        float32 _friction{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _slopeAcceleration{ 0.0f }; ///< 내리막은 더하고 오르막은 뺀다
    };

    /**
     * @class VoxelRailCart
     * @brief 월드의 수레 하나입니다. 위치는 레일 칸의 바닥 가운데 사이를 잇는 선분 위입니다.
     * @details shortcut: 수레는 월드에 하나이고 서로 부딪치지 않는다, 여럿이 필요해지면 목록으로 바꾼다.
     */
    class SW_KIT_API VoxelRailCart
    {
    public:
        static constexpr StateFormatDesc kStateFormat{ "VXRC" };
        static constexpr float32         kHalfWidth = 0.45f;
        static constexpr float32         kHeight    = 0.7f;

        VoxelRailCart();

        /** @brief 수레를 걷고 규칙을 겁니다. */
        void initialize( const VoxelRailCartRules& rules );

        /** @brief 레일 칸 @p cell 에 수레를 놓습니다. 이미 있거나 레일이 아니면 false 입니다. */
        [[nodiscard]] bool place( const VoxelWorld& world, VoxelBlockIndex rail, const VoxelCoord& cell );
        /** @brief 수레를 걷습니다. 없으면 false 입니다. */
        [[nodiscard]] bool remove();
        /** @brief 수레에 탑니다. 없거나 이미 타고 있으면 false 입니다. */
        [[nodiscard]] bool board();
        void               dismount() { _bRidden = SW_FALSE; }

        /**
         * @brief 한 걸음 굴립니다.
         * @param drive 탄 사람이 미는 수평 방향입니다(월드). 길이가 0 이면 밀지 않습니다. 가는 방향의 반대로 밀면 멈췄다가 돌아섭니다.
         */
        void update( const VoxelWorld& world, VoxelBlockIndex rail, const float3& drive, float32 deltaTime );

        /** @brief 광선이 수레에 맞는 거리입니다. 맞지 않으면 값이 없습니다. */
        [[nodiscard]] optional<float32> findHitDistance( const float3& origin, const float3& direction, float32 reach ) const;
        /** @brief 수레 바닥의 위치입니다. */
        float3 getPosition() const;
        /** @brief 내려설 발 위치입니다. 옆의 설 수 있는 칸을 고르고 없으면 수레 자리입니다. */
        float3 findDismountPosition( const VoxelWorld& world ) const;
        /** @brief 광선이 겨눈 블록이 수레가 걸친 레일이면 true 입니다. */
        bool isOnCell( const VoxelCoord& cell ) const { return isPlaced() && ( cell == _from || cell == _to ); }

        bool    isPlaced() const { return _bPlaced != SW_FALSE; }
        bool    isRidden() const { return _bRidden != SW_FALSE; }
        float32 getSpeed() const { return _speed; }
        /** @brief 지금까지 구른 칸 수입니다(저장하지 않는다). */
        float32 getDistance() const { return _distance; }

        SW_DECLARE_STATE_IO();

    private:
        /** @brief 레일 칸 @p cell 에서 @p heading 쪽으로 이어지는 다음 칸과 그때의 방향입니다. */
        struct Step
        {
            VoxelCoord _cell{};
            int32      _heading{ 0 };
        };

        /** @brief @p forward 가 있으면 그쪽 성분이 있는 레일만 고릅니다. */
        static optional<Step> findNext( const VoxelWorld& world, VoxelBlockIndex rail, const VoxelCoord& cell, int32 heading, const float3* pForward );
        /** @brief 선 수레를 @p drive 쪽 레일로 출발시킵니다. */
        void depart( const VoxelWorld& world, VoxelBlockIndex rail, const float3& drive );
        /** @brief 선분의 양 끝을 바꿔 돌아섭니다. */
        void reverse();
        void stop();

    private:
        VoxelRailCartRules     _rules;
        VoxelCoord             _from;
        VoxelCoord             _to; ///< 선 수레는 `_from` 과 같다
        float32                _progress;
        float32                _speed;
        float32                _distance;
        int32                  _heading; ///< 0 +x, 1 +z, 2 -x, 3 -z
        uint8                  _bPlaced  : 1;
        uint8                  _bRidden  : 1;
        [[maybe_unused]] uint8 _reserved : 6;
    };
} // namespace sw
