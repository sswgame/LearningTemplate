/**
 * @file VoxelLight.h
 * @brief 블록 광원 전파입니다. 하늘빛과 광원 블록(횃불)의 빛이 불투명하지 않은 칸으로 한 칸에 1씩 줄며 번집니다(0 ~ 15, 마인크래프트의 광량).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"

namespace sw
{
    class VoxelWorld;

    /**
     * @class VoxelLight
     * @brief 상자 하나의 광량입니다. 상태를 저장하지 않고 월드에서 다시 계산합니다(메싱 · 몹 생성).
     * @details 위가 트인 칸은 15, 광원 블록은 제 `light` 값입니다. 빛은 14칸 넘게 가지 못하므로 상자 밖으로 `kReach` 를 더 읽어 안쪽 값이 상자를 어떻게 잡든 같습니다.
     */
    class SW_KIT_API VoxelLight
    {
    public:
        static constexpr uint8 kMaxLevel = 15;
        static constexpr int32 kReach    = kMaxLevel; ///< 결과 상자 밖으로 더 읽는 칸

        VoxelLight();

        /** @brief 월드 x · z 가 [min, min + size) 인 기둥들의 광량을 계산합니다(높이는 전부). */
        void compute( const VoxelWorld& world, int32 minX, int32 minZ, int32 sizeX, int32 sizeZ );
        /** @brief 월드 칸의 광량입니다. 월드 높이 위아래와 계산한 상자 밖은 트인 하늘(15)입니다. */
        uint8 getLevel( int32 x, int32 y, int32 z ) const;

    private:
        int32 computeIndex( int32 localX, int32 y, int32 localZ ) const { return ( y * _sizeZ + localZ ) * _sizeX + localX; }

    private:
        vector<uint8> _listLevel;
        int32         _originX;
        int32         _originZ;
        int32         _sizeX;
        int32         _sizeZ;
    };
} // namespace sw
