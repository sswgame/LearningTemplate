/**
 * scene_draw_args.hlsli — 씬 배치의 간접 드로우 인자 하나(SceneDrawArgs)의 바이트 배치. 컬링(gpu_cull)과 투명 정렬(instance_sort)이 이 파일 하나를 쓴다.
 *
 * C++ `RHIDrawIndexedIndirectCommand`(Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h)와 바이트 배치가 같아야 한다(4 바이트 다섯 칸, 20 바이트 — D3D12 · Vulkan 의 인덱스 간접 인자).
 * 컴퓨트가 쓰는 것은 instanceCount 뿐이다 — startIndexLocation 은 인덱스 풀 안 배치의 시작, baseVertexLocation 은 메시의 정점 풀 시작,
 * startInstanceLocation 은 배치의 가시 구간 시작(인스턴스 슬롯 스트림의 원소를 그만큼 건너뛴다).
 *
 * 버퍼는 모든 백엔드에서 원시 버퍼(RWByteAddressBuffer)다. D3D11 은 DRAWINDIRECT_ARGS 버퍼에 BUFFER_STRUCTURED 를 줄 수 없고 ALLOW_RAW_VIEWS 는 준다
 * (C++ `IRHIDevice::isValidBufferDesc` 가 간접 인자 버퍼를 원시 꼴로만 받는다). 칸은 원소 번호와 칸 자리로 주소를 구해 읽고 쓴다(`SceneDrawArgs::address`).
 */

#ifndef SW_ENGINE_SCENEDRAWARGS_HLSLI
#define SW_ENGINE_SCENEDRAWARGS_HLSLI

/// 원소 하나의 바이트 수와 칸의 바이트 자리. 8 startIndexLocation, 12 baseVertexLocation(int), 16 startInstanceLocation 은 컴퓨트가 옮기기만 한다.
/// 메시렛 컬링(meshlet_cull)만 자기 인자 구간에 다섯 칸을 모두 쓰고, 통계 원소의 8 번 칸에 빠진 메시렛을 센다.
static const uint kSceneDrawArgsStride              = 20u;
static const uint kSceneDrawArgsIndexCountOffset    = 0u; // indexCountPerInstance
static const uint kSceneDrawArgsInstanceCountOffset = 4u; // instanceCount
static const uint kSceneDrawArgsStartIndexOffset    = 8u; // startIndexLocation

struct SceneDrawArgs
{
    static uint address( uint argsIndex, uint fieldOffset );
};

/** @brief 원소 @p argsIndex 의 칸 @p fieldOffset 이 원시 버퍼 안에서 놓인 바이트 주소입니다. */
static uint SceneDrawArgs::address( uint argsIndex, uint fieldOffset )
{
    return argsIndex * kSceneDrawArgsStride + fieldOffset;
}

#endif // SW_ENGINE_SCENEDRAWARGS_HLSLI
