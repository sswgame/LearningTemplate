/**
 * @file VoxelBlueprint.h
 * @brief 영역 복사 · 설계도 붙여넣기입니다. 상자 안의 블록을 떠 두었다가 다른 자리에 같은 모양으로 놓습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"

namespace sw
{
    class VoxelWorld;

    /** @brief 설계도의 블록 하나입니다. 자리는 설계도의 기준 칸에서의 차이입니다. */
    struct VoxelBlueprintCell
    {
        VoxelCoord      _offset{};
        VoxelBlockIndex _block{ kVoxelAirBlock };
    };
} // namespace sw

namespace sw
{
    /**
     * @class VoxelBlueprint
     * @brief 떠 둔 블록들입니다. 공기는 담지 않아 붙여넣기가 빈 칸으로 남의 블록을 지우지 않습니다.
     */
    class SW_KIT_API VoxelBlueprint
    {
    public:
        VoxelBlueprint();

        /** @brief 기준 칸 @p anchor 에서 옆으로 @p radius, 위로 @p height 칸의 상자를 뜹니다. 앞서 뜬 것은 버립니다. 담은 블록 수를 돌려줍니다. */
        uint32 capture( const VoxelWorld& world, const VoxelCoord& anchor, int32 radius, int32 height );

        const vector<VoxelBlueprintCell>& getCells() const { return _listCell; }

    private:
        vector<VoxelBlueprintCell> _listCell;
    };
} // namespace sw
