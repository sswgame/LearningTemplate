/**
 * @file GPUCullShader.h
 * @brief 엔진 컴퓨트 셰이더의 매개변수 구조체입니다 — 셰이더 파일 하나(또는 커널 묶음)에 형식 하나, 칸의 글은 셰이더의 선언 이름 그대로입니다.
 * @details PSO 저장소가 컴퓨트 PSO 를 만들 때 패스 종류의 표(`RenderPassTypeInfo::getComputeParameterTable`)로 이 칸들을 리플렉션에 풀고, 패스 몸통은
 *          `ComputeShaderParameters<형식>` 의 칸에 값을 넣어 건다. 셰이더에 자원을 더하면 여기 칸 한 줄을 더한다 — 빠뜨리면 PSO 생성이 이름과 함께 오류로 멈춘다.
 *          셰이더 메시지 링(`g_GPUMessageRW`, gpu_message.hlsli)은 칸으로 적지 않는다. 명령 컨텍스트가 PSO 를 걸 때 건다(`IRHICommandContext::bindGPUMessageRing`).
 *          RW 텍스처 칸(에뮬 u4..u6 — g_SwRWSlot0..2)도 칸으로 적지 않는다. `IRHIPassCommandList::bindComputeRWTexture` 가 셰이더 형식의 칸 상수(`ComputeRWTextureSlot`)로 건다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    /** @brief gpu_cull.hlsl — 컬링과 같은 파일의 간접 인자 되돌리기 · 모으기 커널(`GPUCull` · `IndirectArgsReset` · `IndirectArgsCompact`)이 같은 표를 쓴다. */
    struct GPUCullShader
    {
        ComputeShaderConstantBuffer _cullParams{ shaderslot::cbname::kCull };
        ComputeShaderBuffer         _instances{ "g_Instances" };
        ComputeShaderBuffer         _batchInfo{ "g_BatchInfo" };
        ComputeShaderBuffer         _hzb{ "g_HZB" };
        ComputeShaderBuffer         _instanceOrder{ "g_InstanceOrder" };
        ComputeShaderUAV            _indirectArgs{ "g_IndirectArgs" };
        ComputeShaderUAV            _visibleInstanceIDs{ "g_VisibleInstanceIDs" };
        ComputeShaderUAV            _lodState{ "g_LODState" };
        ComputeShaderUAV            _occludedOrders{ "g_OccludedOrders" };
    };

    /** @brief meshlet_cull.hlsl — 가시 인스턴스 ID 는 컬링이 방금 쓴 UAV 를 그대로 읽는다(전이 없음). */
    struct MeshletCullShader
    {
        ComputeShaderConstantBuffer _meshletCullParams{ shaderslot::cbname::kMeshletCull };
        ComputeShaderBuffer         _instances{ "g_Instances" };
        ComputeShaderBuffer         _meshlets{ "g_Meshlets" };
        ComputeShaderBuffer         _hzb{ "g_HZB" };
        ComputeShaderUAV            _indirectArgs{ "g_IndirectArgs" };
        ComputeShaderUAV            _visibleInstanceIDs{ "g_VisibleInstanceIDs" };
    };

    /** @brief instance_sort.hlsl — 그룹 정렬(`InstanceSort`)과 여러 단계 정렬(`InstanceSortMultiPass`)이 같은 표를 쓴다. */
    struct InstanceSortShader
    {
        ComputeShaderConstantBuffer _sortParams{ shaderslot::cbname::kSort };
        ComputeShaderBuffer         _instances{ "g_Instances" };
        ComputeShaderBuffer         _batchInfo{ "g_BatchInfo" };
        ComputeShaderBuffer         _viewRank{ "g_ViewRank" };
        ComputeShaderBuffer         _instanceOrder{ "g_InstanceOrder" };
        ComputeShaderUAV            _indirectArgs{ "g_IndirectArgs" };
        ComputeShaderUAV            _visibleInstanceIDs{ "g_VisibleInstanceIDs" };
    };

    /** @brief instance_animation.hlsl */
    struct InstanceAnimationShader
    {
        ComputeShaderConstantBuffer _animationParams{ shaderslot::cbname::kAnimation };
        ComputeShaderUAV            _instances{ "g_InstancesRW" };
    };

    /** @brief mesh_morph.hlsl */
    struct MeshMorphShader
    {
        ComputeShaderConstantBuffer _morphParams{ shaderslot::cbname::kMorph };
        ComputeShaderBuffer         _restVertices{ "g_RestVertices" };
        ComputeShaderBuffer         _deformPrograms{ "g_DeformPrograms" };
        ComputeShaderBuffer         _dynamicPositions{ "g_DynamicPositions" };
        ComputeShaderUAV            _morphVertices{ "g_MorphVerticesRW" };
    };

    /** @brief skin_palette.hlsl */
    struct SkinPaletteShader
    {
        ComputeShaderConstantBuffer _skinParams{ shaderslot::cbname::kSkin };
        ComputeShaderBuffer         _skinPose{ "g_SkinPose" };
        ComputeShaderBuffer         _skinInstances{ "g_SkinInstances" };
        ComputeShaderBuffer         _restVertices{ "g_RestVertices" };
        ComputeShaderUAV            _skinPalette{ "g_SkinPaletteRW" };
    };

    /** @brief mesh_skin.hlsl */
    struct MeshSkinShader
    {
        ComputeShaderConstantBuffer _skinParams{ shaderslot::cbname::kSkin };
        ComputeShaderBuffer         _restVertices{ "g_RestVertices" };
        ComputeShaderBuffer         _skinWeights{ "g_SkinWeights" };
        ComputeShaderBuffer         _skinPalette{ "g_SkinPalette" };
        ComputeShaderBuffer         _skinInstances{ "g_SkinInstances" };
        ComputeShaderUAV            _morphVertices{ "g_MorphVerticesRW" };
    };

    /** @brief strand_hair_simulate.hlsl */
    struct StrandHairSimulateShader
    {
        ComputeShaderConstantBuffer _strandHairParams{ shaderslot::cbname::kStrandHair };
        ComputeShaderBuffer         _restPoints{ "g_StrandHairRest" };
        ComputeShaderUAV            _state{ "g_StrandHairState" };
        ComputeShaderUAV            _density{ "g_StrandHairDensity" };
    };

    /** @brief water/water_ripple_simulate.hlsl — 출력 텍스처는 RW 칸 0 이다(`bindComputeRWTexture` 가 건다. 표 밖). */
    struct WaterRippleSimulateShader
    {
        static constexpr ComputeRWTextureSlot kOutputSlot = ComputeRWTextureSlot::Slot0;

        ComputeShaderBuffer _sources{ "g_WaterRippleSources" };
        ComputeShaderBuffer _previous{ "g_WaterRipplePrevious" };
        ComputeShaderUAV    _state{ "g_WaterRippleStateRW" };
    };

    /** @brief surface/surface_deform_simulate.hlsl — 출력 텍스처는 RW 칸 0 이다(`bindComputeRWTexture` 가 건다. 표 밖). */
    struct SurfaceDeformSimulateShader
    {
        static constexpr ComputeRWTextureSlot kOutputSlot = ComputeRWTextureSlot::Slot0;

        ComputeShaderBuffer _jobs{ "g_SurfaceDeformJobs" };
        ComputeShaderUAV    _state{ "g_SurfaceDeformStateRW" };
    };

    /** @brief light_grid.hlsl */
    struct LightGridShader
    {
        ComputeShaderBuffer _lights{ "g_LightGridLights" };
        ComputeShaderBuffer _views{ "g_LightGridViews" };
        ComputeShaderUAV    _grid{ "g_LightGridRW" };
    };

    /** @brief hzb_build.hlsl — 깊이 히스토리는 RW 칸 0 이다(`bindComputeRWTexture` 가 건다. 표 밖). */
    struct HZBBuildShader
    {
        static constexpr ComputeRWTextureSlot kDepthHistorySlot = ComputeRWTextureSlot::Slot0;

        ComputeShaderUAV _hzb{ "g_HZBRW" };
        ComputeShaderUAV _tileDepths{ "g_OcclusionTilesRW" };
    };

    /** @brief vfx_simulate.hlsl — 장면 깊이는 RW 칸 0 이다(`bindComputeRWTexture` 가 건다. 표 밖). */
    struct VFXSimulationShader
    {
        static constexpr ComputeRWTextureSlot kSceneDepthSlot = ComputeRWTextureSlot::Slot0;

        ComputeShaderBuffer _params{ "g_VFXParams" };
        ComputeShaderUAV    _state{ "g_VFXStateRW" };
        ComputeShaderUAV    _particles{ "g_VFXParticlesRW" };
        ComputeShaderUAV    _args{ "g_VFXArgsRW" };
        ComputeShaderUAV    _lights{ "g_VFXLightsRW" };
    };

    /** @brief vfx_particle_sort.hlsl */
    struct VFXParticleSortShader
    {
        ComputeShaderBuffer _params{ "g_VFXParams" };
        ComputeShaderBuffer _particles{ "g_VFXParticles" };
        ComputeShaderBuffer _args{ "g_VFXArgs" };
        ComputeShaderUAV    _order{ "g_VFXOrderRW" };
    };

    /** @brief vfx_mesh_instance.hlsl */
    struct VFXMeshInstanceShader
    {
        ComputeShaderBuffer _params{ "g_VFXParams" };
        ComputeShaderBuffer _particles{ "g_VFXParticles" };
        ComputeShaderBuffer _args{ "g_VFXArgs" };
        ComputeShaderUAV    _instances{ "g_VFXInstancesRW" };
    };

    /** @brief scene_voxelize.hlsl */
    struct SceneVoxelizeShader
    {
        ComputeShaderBuffer _jobs{ "g_VoxelJobs" };
        ComputeShaderBuffer _positions{ "g_VoxelPositions" };
        ComputeShaderBuffer _indices{ "g_VoxelIndices" };
        ComputeShaderUAV    _voxelGrid{ "g_VoxelRW" };
    };

    /** @brief probe_update.hlsl */
    struct ProbeUpdateShader
    {
        ComputeShaderBuffer _lights{ "g_ProbeLights" };
        ComputeShaderBuffer _params{ "g_ProbeParams" };
        ComputeShaderBuffer _voxelGrid{ "g_ProbeVoxels" };
        ComputeShaderUAV    _history{ "g_ProbeHistoryRW" };
        ComputeShaderUAV    _output{ "g_ProbeOutRW" };
    };

    /** @brief reflection_filter.hlsl */
    struct ReflectionFilterShader
    {
        ComputeShaderBuffer _jobs{ "g_ReflectionFilterJobs" };
        ComputeShaderUAV    _output{ "g_ReflectionFilterRW" };
    };

    /** @brief canvas_marker.hlsl */
    struct CanvasMarkerShader
    {
        ComputeShaderBuffer _markerRows{ "g_MarkerRows" };
        ComputeShaderBuffer _markerInstances{ "g_MarkerInstances" };
        ComputeShaderUAV    _quads{ "g_MarkerQuadsRW" };
    };

    /** @brief deferred_tile_classify.hlsl */
    struct DeferredTileClassifyShader
    {
        ComputeShaderUAV _tileArgs{ "g_DeferredTileArgsRW" };
        ComputeShaderUAV _tileList{ "g_DeferredTileListRW" };
    };

    /** @brief gpu_nan_check.hlsl */
    struct GPUNanCheckShader
    {
        ComputeShaderUAV _counts{ "g_NanCountRW" };
    };

    /**
     * @brief 파이프라인 XML 의 컴퓨트 패스(compute_pass.hlsli)와 풀스크린 패스의 컴퓨트 구현(post_compute.hlsli)의 RW 칸 — 출력이 칸 0, 입력이 칸 1 · 2 다.
     * @details 매개변수 표는 없다. 첨부는 `bindComputeRWTexture` 가 이 칸으로 걸고 돌려준 번호를 루트 상수로 넘긴다.
     */
    struct ComputePassShader
    {
        static constexpr ComputeRWTextureSlot kOutputSlot     = ComputeRWTextureSlot::Slot0;
        static constexpr ComputeRWTextureSlot kArrInputSlot[] = { ComputeRWTextureSlot::Slot1, ComputeRWTextureSlot::Slot2 };
    };
} // namespace sw
