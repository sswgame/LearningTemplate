/**
 * @file GPUCullShader.h
 * @brief 엔진 컴퓨트 셰이더의 매개변수 구조체입니다 — 셰이더 파일 하나(또는 커널 묶음)에 형식 하나, 이름은 셰이더의 선언 이름 그대로입니다.
 * @details PSO 저장소가 컴퓨트 PSO 를 만들 때 패스 종류의 표(`RenderPassTypeInfo::getComputeParameterTable`)로 이 표를 리플렉션에 풀고, 패스 몸통은
 *          `ComputeShaderParameters<형식>` 에 서수로 값을 채워 건다. 셰이더에 자원을 더하면 여기 줄을 더한다 — 빠뜨리면 PSO 생성이 이름과 함께 오류로 멈춘다.
 *          셰이더 메시지 링(`g_GPUMessageRW`, gpu_message.hlsli)은 표에 적지 않는다. 명령 컨텍스트가 PSO 를 걸 때 건다(`IRHICommandContext::bindGPUMessageRing`).
 */
#pragma once
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    namespace computeshader
    {
        // RW 텍스처 칸(에뮬 u4..u6 — g_SwRWSlot0..2)은 표에 적지 않는다. `IRHIPassCommandList::bindComputeRWTexture` 가 셰이더 형식의 칸 상수(`ComputeRWTextureSlot`)로 건다.
        using Type = ComputeShaderParameterType;
    } // namespace computeshader

    /** @brief gpu_cull.hlsl — 컬링과 같은 파일의 간접 인자 되돌리기 · 모으기 커널(`GPUCull` · `IndirectArgsReset` · `IndirectArgsCompact`)이 같은 표를 쓴다. */
    struct GPUCullShader
    {
        ENUM()
        enum Parameter : uint8
        {
            CullParams,
            Instances,
            BatchInfo,
            HZB,
            InstanceOrder,
            IndirectArgs,
            VisibleInstanceIDs,
            LODState,
            OccludedOrders,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {        CullParams, { shaderslot::cbname::kCull, computeshader::Type::ConstantBuffer }},
            {         Instances,                     { "g_Instances", computeshader::Type::Buffer }},
            {         BatchInfo,                     { "g_BatchInfo", computeshader::Type::Buffer }},
            {               HZB,                           { "g_HZB", computeshader::Type::Buffer }},
            {     InstanceOrder,                 { "g_InstanceOrder", computeshader::Type::Buffer }},
            {      IndirectArgs,                     { "g_IndirectArgs", computeshader::Type::UAV }},
            {VisibleInstanceIDs,               { "g_VisibleInstanceIDs", computeshader::Type::UAV }},
            {          LODState,                         { "g_LODState", computeshader::Type::UAV }},
            {    OccludedOrders,                   { "g_OccludedOrders", computeshader::Type::UAV }},
        } );
    };

    /** @brief meshlet_cull.hlsl — 가시 인스턴스 ID 는 컬링이 방금 쓴 UAV 를 그대로 읽는다(전이 없음). */
    struct MeshletCullShader
    {
        ENUM()
        enum Parameter : uint8
        {
            MeshletCullParams,
            Instances,
            Meshlets,
            HZB,
            IndirectArgs,
            VisibleInstanceIDs,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            { MeshletCullParams, { shaderslot::cbname::kMeshletCull, computeshader::Type::ConstantBuffer }},
            {         Instances,                            { "g_Instances", computeshader::Type::Buffer }},
            {          Meshlets,                             { "g_Meshlets", computeshader::Type::Buffer }},
            {               HZB,                                  { "g_HZB", computeshader::Type::Buffer }},
            {      IndirectArgs,                            { "g_IndirectArgs", computeshader::Type::UAV }},
            {VisibleInstanceIDs,                      { "g_VisibleInstanceIDs", computeshader::Type::UAV }},
        } );
    };

    /** @brief instance_sort.hlsl — 그룹 정렬(`InstanceSort`)과 여러 단계 정렬(`InstanceSortMultiPass`)이 같은 표를 쓴다. */
    struct InstanceSortShader
    {
        ENUM()
        enum Parameter : uint8
        {
            SortParams,
            Instances,
            BatchInfo,
            ViewRank,
            InstanceOrder,
            IndirectArgs,
            VisibleInstanceIDs,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {        SortParams, { shaderslot::cbname::kSort, computeshader::Type::ConstantBuffer }},
            {         Instances,                     { "g_Instances", computeshader::Type::Buffer }},
            {         BatchInfo,                     { "g_BatchInfo", computeshader::Type::Buffer }},
            {          ViewRank,                      { "g_ViewRank", computeshader::Type::Buffer }},
            {     InstanceOrder,                 { "g_InstanceOrder", computeshader::Type::Buffer }},
            {      IndirectArgs,                     { "g_IndirectArgs", computeshader::Type::UAV }},
            {VisibleInstanceIDs,               { "g_VisibleInstanceIDs", computeshader::Type::UAV }},
        } );
    };

    /** @brief instance_animation.hlsl */
    struct InstanceAnimationShader
    {
        ENUM()
        enum Parameter : uint8
        {
            AnimationParams,
            Instances,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {AnimationParams, { shaderslot::cbname::kAnimation, computeshader::Type::ConstantBuffer }},
            {      Instances,                           { "g_InstancesRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief mesh_morph.hlsl */
    struct MeshMorphShader
    {
        ENUM()
        enum Parameter : uint8
        {
            MorphParams,
            RestVertices,
            DeformPrograms,
            MorphVertices,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {   MorphParams, { shaderslot::cbname::kMorph, computeshader::Type::ConstantBuffer }},
            {  RestVertices,                   { "g_RestVertices", computeshader::Type::Buffer }},
            {DeformPrograms,                 { "g_DeformPrograms", computeshader::Type::Buffer }},
            { MorphVertices,                   { "g_MorphVerticesRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief mesh_skin.hlsl */
    struct MeshSkinShader
    {
        ENUM()
        enum Parameter : uint8
        {
            SkinParams,
            RestVertices,
            SkinWeights,
            SkinPalette,
            SkinInstances,
            MorphVertices,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {   SkinParams, { shaderslot::cbname::kSkin, computeshader::Type::ConstantBuffer }},
            { RestVertices,                  { "g_RestVertices", computeshader::Type::Buffer }},
            {  SkinWeights,                   { "g_SkinWeights", computeshader::Type::Buffer }},
            {  SkinPalette,                   { "g_SkinPalette", computeshader::Type::Buffer }},
            {SkinInstances,                 { "g_SkinInstances", computeshader::Type::Buffer }},
            {MorphVertices,                  { "g_MorphVerticesRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief strand_hair_simulate.hlsl */
    struct StrandHairSimulateShader
    {
        ENUM()
        enum Parameter : uint8
        {
            StrandHairParams,
            RestPoints,
            State,
            Density,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {StrandHairParams, { shaderslot::cbname::kStrandHair, computeshader::Type::ConstantBuffer }},
            {      RestPoints,                      { "g_StrandHairRest", computeshader::Type::Buffer }},
            {           State,                        { "g_StrandHairState", computeshader::Type::UAV }},
            {         Density,                      { "g_StrandHairDensity", computeshader::Type::UAV }},
        } );
    };

    /** @brief water/water_ripple_simulate.hlsl — 출력 텍스처는 RW 칸 0 이다(`bindComputeRWTexture` 가 건다. 표 밖). */
    struct WaterRippleSimulateShader
    {
        ENUM()
        enum Parameter : uint8
        {
            Sources,
            Previous,
            State,
            Count,
        };
        static constexpr ComputeRWTextureSlot kOutputSlot = ComputeRWTextureSlot::Slot0;
        static constexpr auto                 kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            { Sources,  { "g_WaterRippleSources", computeshader::Type::Buffer }},
            {Previous, { "g_WaterRipplePrevious", computeshader::Type::Buffer }},
            {   State,     { "g_WaterRippleStateRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief light_grid.hlsl */
    struct LightGridShader
    {
        ENUM()
        enum Parameter : uint8
        {
            Lights,
            Views,
            Grid,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {Lights, { "g_LightGridLights", computeshader::Type::Buffer }},
            { Views,  { "g_LightGridViews", computeshader::Type::Buffer }},
            {  Grid,        { "g_LightGridRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief hzb_build.hlsl — 깊이 히스토리는 RW 칸 0 이다(`bindComputeRWTexture` 가 건다. 표 밖). */
    struct HZBBuildShader
    {
        ENUM()
        enum Parameter : uint8
        {
            HZB,
            TileDepths,
            Count,
        };
        static constexpr ComputeRWTextureSlot kDepthHistorySlot = ComputeRWTextureSlot::Slot0;
        static constexpr auto                 kParameters       = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {       HZB,            { "g_HZBRW", computeshader::Type::UAV }},
            {TileDepths, { "g_OcclusionTilesRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief vfx_simulate.hlsl — 장면 깊이는 RW 칸 0 이다(`bindComputeRWTexture` 가 건다. 표 밖). */
    struct VFXSimulationShader
    {
        ENUM()
        enum Parameter : uint8
        {
            Params,
            State,
            Particles,
            Args,
            Lights,
            Count,
        };
        static constexpr ComputeRWTextureSlot kSceneDepthSlot = ComputeRWTextureSlot::Slot0;
        static constexpr auto                 kParameters     = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {   Params,   { "g_VFXParams", computeshader::Type::Buffer }},
            {    State,     { "g_VFXStateRW", computeshader::Type::UAV }},
            {Particles, { "g_VFXParticlesRW", computeshader::Type::UAV }},
            {     Args,      { "g_VFXArgsRW", computeshader::Type::UAV }},
            {   Lights,    { "g_VFXLightsRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief vfx_particle_sort.hlsl */
    struct VFXParticleSortShader
    {
        ENUM()
        enum Parameter : uint8
        {
            Params,
            Particles,
            Args,
            Order,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {   Params,    { "g_VFXParams", computeshader::Type::Buffer }},
            {Particles, { "g_VFXParticles", computeshader::Type::Buffer }},
            {     Args,      { "g_VFXArgs", computeshader::Type::Buffer }},
            {    Order,      { "g_VFXOrderRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief vfx_mesh_instance.hlsl */
    struct VFXMeshInstanceShader
    {
        ENUM()
        enum Parameter : uint8
        {
            Params,
            Particles,
            Args,
            Instances,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {   Params,    { "g_VFXParams", computeshader::Type::Buffer }},
            {Particles, { "g_VFXParticles", computeshader::Type::Buffer }},
            {     Args,      { "g_VFXArgs", computeshader::Type::Buffer }},
            {Instances,  { "g_VFXInstancesRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief scene_voxelize.hlsl */
    struct SceneVoxelizeShader
    {
        ENUM()
        enum Parameter : uint8
        {
            Jobs,
            Positions,
            Indices,
            VoxelGrid,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {     Jobs,      { "g_VoxelJobs", computeshader::Type::Buffer }},
            {Positions, { "g_VoxelPositions", computeshader::Type::Buffer }},
            {  Indices,   { "g_VoxelIndices", computeshader::Type::Buffer }},
            {VoxelGrid,           { "g_VoxelRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief probe_update.hlsl */
    struct ProbeUpdateShader
    {
        ENUM()
        enum Parameter : uint8
        {
            Lights,
            Params,
            VoxelGrid,
            History,
            Output,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {   Lights, { "g_ProbeLights", computeshader::Type::Buffer }},
            {   Params, { "g_ProbeParams", computeshader::Type::Buffer }},
            {VoxelGrid, { "g_ProbeVoxels", computeshader::Type::Buffer }},
            {  History, { "g_ProbeHistoryRW", computeshader::Type::UAV }},
            {   Output,     { "g_ProbeOutRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief canvas_marker.hlsl */
    struct CanvasMarkerShader
    {
        ENUM()
        enum Parameter : uint8
        {
            MarkerRows,
            MarkerInstances,
            Quads,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {     MarkerRows,      { "g_MarkerRows", computeshader::Type::Buffer }},
            {MarkerInstances, { "g_MarkerInstances", computeshader::Type::Buffer }},
            {          Quads,      { "g_MarkerQuadsRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief deferred_tile_classify.hlsl */
    struct DeferredTileClassifyShader
    {
        ENUM()
        enum Parameter : uint8
        {
            TileArgs,
            TileList,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            {TileArgs, { "g_DeferredTileArgsRW", computeshader::Type::UAV }},
            {TileList, { "g_DeferredTileListRW", computeshader::Type::UAV }},
        } );
    };

    /** @brief gpu_nan_check.hlsl */
    struct GPUNanCheckShader
    {
        ENUM()
        enum Parameter : uint8
        {
            Counts,
            Count,
        };
        static constexpr auto kParameters = EnumArray<Parameter, ComputeShaderParameterInfo>::makeKeyed( {
            { Counts, { "g_NanCountRW", computeshader::Type::UAV } },
        } );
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
