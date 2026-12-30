/**
 * @file VoxelFluid.h
 * @brief 흐르는 물 · 용암입니다. 원천은 블록만 있고, 흐른 칸은 원천에서의 거리(단계)를 따로 듭니다. 바뀐 칸 둘레만 고정 간격으로 계산합니다(마인크래프트의 블록 갱신).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/set.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class VoxelWorld;

    /**
     * @class VoxelFluid
     * @brief 흐르는 유체의 상태입니다. 월드는 인자로 받고 들지 않습니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API VoxelFluid
    {
    public:
        /** @brief 흐름에 쓰는 블록 번호입니다. `_lava` 가 공기면 용암이 없는 월드입니다. */
        struct Blocks
        {
            VoxelBlockIndex _water{ kVoxelAirBlock };
            VoxelBlockIndex _lava{ kVoxelAirBlock };
            VoxelBlockIndex _lavaWaterResult{ kVoxelAirBlock }; ///< 용암이 물에 닿으면 굳는 블록
        };

        REFLECT_BODY( DevReflect );
        static constexpr StateFormatDesc kStateFormat{ "VXFL" };
        static constexpr uint8           kWaterReach      = 7;    ///< 원천에서 옆으로 번지는 칸 수
        static constexpr uint8           kLavaReach       = 3;    ///< 용암이 옆으로 번지는 칸 수
        static constexpr uint32          kLavaStepPeriod  = 6;    ///< 용암은 이 걸음마다 한 번 흐른다
        static constexpr uint32          kMaxCellsPerStep = 2048; ///< 한 걸음의 상한. 넘은 칸은 다음 걸음이다

        VoxelFluid();

        void setBlocks( const Blocks& blocks ) { _blocks = blocks; }
        void clear();

        /** @brief 블록 @p coord 가 바깥에서 바뀌었습니다. 흐른 표시를 지우고(새 블록은 원천이거나 유체가 아니다) 둘레를 다시 계산하게 합니다. */
        void notifyEdit( const VoxelCoord& coord );
        /** @brief 한 걸음 흐릅니다. 바꾼 블록 수를 돌려줍니다. */
        uint32 step( VoxelWorld& world );

        /** @brief 흐른(원천이 아닌) 칸의 수입니다. */
        uint32 getFlowingCellCount() const { return static_cast<uint32>( _mapLevel.size() ); }

        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

    private:
        static uint64     makeKey( const VoxelCoord& coord );
        static VoxelCoord toCoord( uint64 key );
        void              wake( const VoxelCoord& coord );
        void              wakeAround( const VoxelCoord& coord );
        /** @brief 칸 하나를 계산합니다. 바꾼 블록 수를 돌려줍니다. */
        uint32 stepCell( VoxelWorld& world, const VoxelCoord& coord, bool bLavaStep );
        /** @brief 블록과 단계를 씁니다(단계 0 은 원천 · 유체 아님). */
        uint32 write( VoxelWorld& world, const VoxelCoord& coord, VoxelBlockIndex block, uint8 level );
        /** @brief 원천에서의 거리입니다. 원천이거나 유체가 아니면 0 입니다. */
        FUNCTION( TestCallable )
        uint8 getLevel( const VoxelCoord& coord ) const;

    private:
        unordered_map<uint64, uint8> _mapLevel;     ///< 흐른 칸 → 원천에서의 거리(1 부터)
        set<uint64>                  _setDirty;     ///< 다음 걸음에 볼 칸(열쇠 순이라 결정적이다). 옆 청크가 내려간 가장자리 칸은 올라올 때까지 남는다
        vector<uint64>               _listStepCell; ///< 이번 걸음에 볼 칸(걸음 그릇)
        Blocks                       _blocks;
        uint32                       _stepCount;
    };
} // namespace sw
