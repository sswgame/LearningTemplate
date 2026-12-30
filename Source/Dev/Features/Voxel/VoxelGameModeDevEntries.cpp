#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kVoxelField{};
        template <>
        constexpr PrivateField<&VoxelGameModeComponent::_fluid> kVoxelField<struct Fluid>{};
        template <>
        constexpr PrivateField<&VoxelGameModeComponent::_signal> kVoxelField<struct Signal>{};
        template <>
        constexpr PrivateField<&VoxelGameModeComponent::_islandSlot> kVoxelField<struct IslandSlot>{};
        template <>
        constexpr PrivateField<&VoxelGameModeComponent::_islandSaveCount> kVoxelField<struct IslandSaveCount>{};
    } // namespace

    /**
     * @struct VoxelGameModeDevEntries
     * @brief `VoxelGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct VoxelGameModeDevEntries final : DevEntryExtension<VoxelGameModeDevEntries, VoxelGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Voxel.Riding", Tooltip = "1 while the player rides the rail cart" )
        bool isRiding() const { return getTarget().getCart().isRidden(); }
        FUNCTION( Watch = "Voxel.CartCount", Tooltip = "Rail carts in the world (0 or 1)" )
        int32 getCartCount() const { return getTarget().getCart().isPlaced() ? 1 : 0; }
        FUNCTION( Watch = "Voxel.CartDistance", Tooltip = "Cells the rail cart has rolled" )
        float32 getCartDistance() const { return getTarget().getCart().getDistance(); }
        FUNCTION( Watch = "Voxel.MobCount", Tooltip = "Night mobs alive in the world" )
        int32 getMobCount() const { return getTarget().getMobs().getCount(); }
        FUNCTION( Watch = "Voxel.ResidentChunks", Tooltip = "Chunks loaded around the body" )
        uint32 getResidentChunkCount() const { return getTarget().getWorld().getResidentChunkCount(); }
        FUNCTION( Watch = "Voxel.FlowingCells", Tooltip = "Cells of flowing water or lava (sources are not counted)" )
        uint32 getFlowingCellCount() const { return kVoxelField<Fluid>.read( getTarget() ).getFlowingCellCount(); }
        FUNCTION( Watch = "Voxel.PoweredCells", Tooltip = "Switched-on levers, sensors, wires and pistons" )
        uint32 getPoweredCellCount() const { return kVoxelField<Signal>.read( getTarget() ).getPoweredCount(); }
        FUNCTION( Watch = "Voxel.IslandSlot", Tooltip = "Selected island slot (0-based); save and load use it" )
        int32 getIslandSlot() const { return kVoxelField<IslandSlot>.read( getTarget() ); }
        // 두 수는 로컬 저장소의 쓰기 · 읽기 완료(디스크 워커)를 따라 오른다 — 벽시계 감시 값이라 프레임 · 게임 초 시한으로 기다리면 시나리오 읽기 오류다. 활동 수는 없다(요청 하나가 곧 끝이다).
        FUNCTION( WallWatch = "Voxel.IslandSaves", Tooltip = "Islands written to the local store" )
        int32 getIslandSaveCount() const { return kVoxelField<IslandSaveCount>.read( getTarget() ); }
    };
} // namespace sw

#include "VoxelGameModeDevEntries.cpp.gen.inl"
