/**
 * @file GPUCullShader.h
 * @brief 엔진 컴퓨트 셰이더의 매개변수 구조체입니다 — 셰이더 파일 하나(또는 커널 묶음)에 형식 하나, 이름은 셰이더의 선언 이름 그대로입니다.
 * @details PSO 저장소가 컴퓨트 PSO 를 만들 때 패스 종류의 표(`RenderPassKindInfo::getComputeParameterTable`)로 이 표를 리플렉션에 풀고, 패스 몸통은
 *          `ComputeShaderParameters<형식>` 에 서수로 값을 채워 건다. 셰이더에 자원을 더하면 여기 줄을 더한다 — 빠뜨리면 PSO 생성이 이름과 함께 오류로 멈춘다.
 *          셰이더 메시지 링(`g_GPUMessageRW`, gpu_message.hlsli)은 메시지 변형 PSO 에만 있다 — 변형이 아니면 걸지 않는다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    namespace computeshader
    {
        // RW 텍스처 칸(에뮬 u5..u7 — g_SwRWSlot0..2)은 표에 적지 않는다. `IRHIPassCommandList::bindComputeRWTexture` 가 셰이더 형식의 칸 상수(`ComputeRWTextureSlot`)로 건다.
        using Kind = ComputeShaderParameterKind;
        /**
         * @brief 셰이더가 RW 텍스처를 고르는 번호를 기록 전에 정합니다. 네이티브 bindless 는 RW 배열 번호 @p uav, 에뮬은 칸의 서수입니다(`Bindless::loadRwTexture2D`).
         * @details `bindComputeRWTexture` 가 돌려주는 값과 같은 규칙이다. 번호를 매개변수 버퍼에 먼저 적는 자리(VFX 시뮬레이션)만 쓰고, 나머지는 거는 호출이 돌려준 값을 쓴다.
         */
        [[nodiscard]] inline uint32 getRWTextureIndex( ComputeRWTextureSlot slot, bool bNativeBindless, RHIUnorderedAccessIndex uav )
        {
            return bNativeBindless ? static_cast<uint32>( uav ) : static_cast<uint32>( slot );
        }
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
            GPUMessages,
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {        CullParams, { shaderslot::cbname::kCull, computeshader::Kind::ConstantBuffer }},
            {         Instances,                     { "g_Instances", computeshader::Kind::Buffer }},
            {         BatchInfo,                     { "g_BatchInfo", computeshader::Kind::Buffer }},
            {               HZB,                           { "g_HZB", computeshader::Kind::Buffer }},
            {     InstanceOrder,                 { "g_InstanceOrder", computeshader::Kind::Buffer }},
            {      IndirectArgs,                     { "g_IndirectArgs", computeshader::Kind::UAV }},
            {VisibleInstanceIDs,               { "g_VisibleInstanceIDs", computeshader::Kind::UAV }},
            {          LODState,                         { "g_LODState", computeshader::Kind::UAV }},
            {    OccludedOrders,                   { "g_OccludedOrders", computeshader::Kind::UAV }},
            {       GPUMessages, { shaderslot::resname::kGPUMessageRing, computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            { MeshletCullParams, { shaderslot::cbname::kMeshletCull, computeshader::Kind::ConstantBuffer }},
            {         Instances,                            { "g_Instances", computeshader::Kind::Buffer }},
            {          Meshlets,                             { "g_Meshlets", computeshader::Kind::Buffer }},
            {               HZB,                                  { "g_HZB", computeshader::Kind::Buffer }},
            {      IndirectArgs,                            { "g_IndirectArgs", computeshader::Kind::UAV }},
            {VisibleInstanceIDs,                      { "g_VisibleInstanceIDs", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {        SortParams, { shaderslot::cbname::kSort, computeshader::Kind::ConstantBuffer }},
            {         Instances,                     { "g_Instances", computeshader::Kind::Buffer }},
            {         BatchInfo,                     { "g_BatchInfo", computeshader::Kind::Buffer }},
            {          ViewRank,                      { "g_ViewRank", computeshader::Kind::Buffer }},
            {     InstanceOrder,                 { "g_InstanceOrder", computeshader::Kind::Buffer }},
            {      IndirectArgs,                     { "g_IndirectArgs", computeshader::Kind::UAV }},
            {VisibleInstanceIDs,               { "g_VisibleInstanceIDs", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {AnimationParams, { shaderslot::cbname::kAnimation, computeshader::Kind::ConstantBuffer }},
            {      Instances,                           { "g_InstancesRW", computeshader::Kind::UAV }},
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
            GPUMessages,
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {   MorphParams, { shaderslot::cbname::kMorph, computeshader::Kind::ConstantBuffer }},
            {  RestVertices,                   { "g_RestVertices", computeshader::Kind::Buffer }},
            {DeformPrograms,                 { "g_DeformPrograms", computeshader::Kind::Buffer }},
            { MorphVertices,                   { "g_MorphVerticesRW", computeshader::Kind::UAV }},
            {   GPUMessages,  { shaderslot::resname::kGPUMessageRing, computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {   SkinParams, { shaderslot::cbname::kSkin, computeshader::Kind::ConstantBuffer }},
            { RestVertices,                  { "g_RestVertices", computeshader::Kind::Buffer }},
            {  SkinWeights,                   { "g_SkinWeights", computeshader::Kind::Buffer }},
            {  SkinPalette,                   { "g_SkinPalette", computeshader::Kind::Buffer }},
            {SkinInstances,                 { "g_SkinInstances", computeshader::Kind::Buffer }},
            {MorphVertices,                  { "g_MorphVerticesRW", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {StrandHairParams, { shaderslot::cbname::kStrandHair, computeshader::Kind::ConstantBuffer }},
            {      RestPoints,                      { "g_StrandHairRest", computeshader::Kind::Buffer }},
            {           State,                        { "g_StrandHairState", computeshader::Kind::UAV }},
            {         Density,                      { "g_StrandHairDensity", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr ComputeRWTextureSlot kOutputSlot = ComputeRWTextureSlot::Slot0;
        static constexpr auto                 kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            { Sources,  { "g_WaterRippleSources", computeshader::Kind::Buffer }},
            {Previous, { "g_WaterRipplePrevious", computeshader::Kind::Buffer }},
            {   State,     { "g_WaterRippleStateRW", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {Lights, { "g_LightGridLights", computeshader::Kind::Buffer }},
            { Views,  { "g_LightGridViews", computeshader::Kind::Buffer }},
            {  Grid,        { "g_LightGridRW", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr ComputeRWTextureSlot kDepthHistorySlot = ComputeRWTextureSlot::Slot0;
        static constexpr auto                 kParameters       = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {       HZB,            { "g_HZBRW", computeshader::Kind::UAV }},
            {TileDepths, { "g_OcclusionTilesRW", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr ComputeRWTextureSlot kSceneDepthSlot = ComputeRWTextureSlot::Slot0;
        static constexpr auto                 kParameters     = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {   Params,   { "g_VFXParams", computeshader::Kind::Buffer }},
            {    State,     { "g_VFXStateRW", computeshader::Kind::UAV }},
            {Particles, { "g_VFXParticlesRW", computeshader::Kind::UAV }},
            {     Args,      { "g_VFXArgsRW", computeshader::Kind::UAV }},
            {   Lights,    { "g_VFXLightsRW", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {   Params,    { "g_VFXParams", computeshader::Kind::Buffer }},
            {Particles, { "g_VFXParticles", computeshader::Kind::Buffer }},
            {     Args,      { "g_VFXArgs", computeshader::Kind::Buffer }},
            {    Order,      { "g_VFXOrderRW", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {   Params,    { "g_VFXParams", computeshader::Kind::Buffer }},
            {Particles, { "g_VFXParticles", computeshader::Kind::Buffer }},
            {     Args,      { "g_VFXArgs", computeshader::Kind::Buffer }},
            {Instances,  { "g_VFXInstancesRW", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {     Jobs,      { "g_VoxelJobs", computeshader::Kind::Buffer }},
            {Positions, { "g_VoxelPositions", computeshader::Kind::Buffer }},
            {  Indices,   { "g_VoxelIndices", computeshader::Kind::Buffer }},
            {VoxelGrid,           { "g_VoxelRW", computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {   Lights, { "g_ProbeLights", computeshader::Kind::Buffer }},
            {   Params, { "g_ProbeParams", computeshader::Kind::Buffer }},
            {VoxelGrid, { "g_ProbeVoxels", computeshader::Kind::Buffer }},
            {  History, { "g_ProbeHistoryRW", computeshader::Kind::UAV }},
            {   Output,     { "g_ProbeOutRW", computeshader::Kind::UAV }},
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
            GPUMessages,
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {     MarkerRows,                    { "g_MarkerRows", computeshader::Kind::Buffer }},
            {MarkerInstances,               { "g_MarkerInstances", computeshader::Kind::Buffer }},
            {          Quads,                    { "g_MarkerQuadsRW", computeshader::Kind::UAV }},
            {    GPUMessages, { shaderslot::resname::kGPUMessageRing, computeshader::Kind::UAV }},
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
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            {TileArgs, { "g_DeferredTileArgsRW", computeshader::Kind::UAV }},
            {TileList, { "g_DeferredTileListRW", computeshader::Kind::UAV }},
        } );
    };

    /** @brief gpu_nan_check.hlsl */
    struct GPUNanCheckShader
    {
        ENUM()
        enum Parameter : uint8
        {
            Counts,
            Count
        };
        static constexpr auto kParameters = makeKeyedEnumTable<Parameter, ComputeShaderParameterInfo>( {
            { Counts, { "g_NanCountRW", computeshader::Kind::UAV } },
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
