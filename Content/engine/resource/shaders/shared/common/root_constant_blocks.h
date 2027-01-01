/**
 * root_constant_blocks.h: 엔진이 C++ 에서 채우는 루트 상수 블록의 구조체. 셰이더와 C++ 가 이 선언 하나를 컴파일한다.
 *
 * 셰이더는 `SW_ROOT_CONSTANTS_BEGIN { 구조체 g_Root; }; SW_ROOT_CONSTANTS_END` 로 받고 `SW_ROOT( g_Root )._칸` 으로 읽는다. C++ 는 `sw::shadermath::*RootConstants` 를 채워 올린다.
 * 굽기 크기 표(shaderslot::kArrGPUStructSize)의 루트 상수 줄은 이 sizeof 로 채우고, 리플렉션은 구조체 하나로 감싼 블록을 한 겹 벗겨 마지막 칸 끝을 잰다.
 * 상수 버퍼 배치(16 바이트 경계)를 C++ 와 같게 두려고 스칼라 배열 대신 uint4 를 쓴다. 두 언어 갈래는 shader_shared.h 가 고른다(C++ 의 uint4 는 uint32[4]).
 * 블록을 데이터로 정하는 셰이더(compute_pass · post_compute · 머티리얼)와 단어 하나짜리 블록 · 에디터 셰이더(imgui.hlsl)는 여기 두지 않는다.
 */

#ifndef SW_ENGINE_ROOT_CONSTANT_BLOCKS_H
#define SW_ENGINE_ROOT_CONSTANT_BLOCKS_H

#include "shared/binding/binding_slots.h"
#include "shared/common/shader_shared.h"

SW_SHADER_SHARED_BEGIN

/** fsr1.hlsl(EASU · RCAS) — C++ FrameUpscale. */
struct FSRRootConstants
{
    uint _source              SW_SHADER_SHARED_VALUE_INIT; // 원본(EASU: 배율 크기 장면, RCAS: 중간 RT)의 bindless 번호(네이티브). 에뮬은 쓰지 않는다
    float _inputWidth         SW_SHADER_SHARED_VALUE_INIT; // EASU: 원본 픽셀 크기
    float _inputHeight        SW_SHADER_SHARED_VALUE_INIT;
    float _outputWidth        SW_SHADER_SHARED_VALUE_INIT; // EASU: 출력(중간 RT) 픽셀 크기. RCAS: 중간 RT(= 대상 뷰포트) 픽셀 크기 — UV 를 픽셀로 옮긴다
    float _outputHeight       SW_SHADER_SHARED_VALUE_INIT;
    float _inputTextureWidth  SW_SHADER_SHARED_VALUE_INIT; // EASU: 원본 텍스처 전체 크기 — 게더 UV 의 텍셀(입력 크기는 그 안의 뷰 사각형, 자동 렌더 배율)
    float _inputTextureHeight SW_SHADER_SHARED_VALUE_INIT;
    float _sharpness          SW_SHADER_SHARED_VALUE_INIT; // RCAS: 선명도를 줄이는 단계(0 = 가장 선명, 1 단계마다 절반 — AMD FsrRcasCon 의 sharpness)
    uint _quarterTurns        SW_SHADER_SHARED_VALUE_INIT; // RCAS: 미리 돌린 백버퍼에 쓸 때의 회전 수(fullscreen.hlsli). EASU 는 0
};

/** auto_exposure.hlsl(히스토그램 컴퓨트 · 1x1 풀스크린) — C++ FrameAutoExposure. */
struct AutoExposureRootConstants
{
    uint _source       SW_SHADER_SHARED_VALUE_INIT;      // HDR 원본의 bindless 번호(네이티브). 에뮬은 엔진 텍스처 칸으로 읽는다
    uint _history      SW_SHADER_SHARED_VALUE_INIT;      // 지난 EV(1x1)의 bindless 번호(네이티브). 에뮬은 AutoExposure 칸
    float _minEv       SW_SHADER_SHARED_VALUE_INIT;      // 목표 EV 의 하한
    float _maxEv       SW_SHADER_SHARED_VALUE_INIT;      // 목표 EV 의 상한
    float _rateUp      SW_SHADER_SHARED_DEFAULT( 1.0f ); // 장면이 밝아질 때(목표 EV > 지난 EV) 이번 프레임에 다가가는 비율(0..1)
    float _rateDown    SW_SHADER_SHARED_DEFAULT( 1.0f ); // 장면이 어두워질 때 다가가는 비율(0..1)
    uint _sourceWidth  SW_SHADER_SHARED_VALUE_INIT;      // 원본에서 뷰 사각형이 덮는 크기(px) — 텍스처 전체가 아니다(자동 렌더 배율)
    uint _sourceHeight SW_SHADER_SHARED_VALUE_INIT;
    uint _output       SW_SHADER_SHARED_DEFAULT( constant::InvalidIndex::kUint32 ); // 이번 기록 칸의 RW 번호(히스토그램 컴퓨트). 풀스크린은 쓰지 않는다
};

/** hzb_build.hlsl — C++ HZBOcclusion. */
struct HZBBuildRootConstants
{
    uint _depthIndex  SW_SHADER_SHARED_VALUE_INIT; // 깊이 사본의 RW 텍스처 번호(네이티브) · RW 슬롯 서수(에뮬 — 0)
    uint _depthWidth  SW_SHADER_SHARED_VALUE_INIT; // 피라미드를 짓는 깊이 사각형(px) — 자동 렌더 배율이면 텍스처보다 작다
    uint _depthHeight SW_SHADER_SHARED_VALUE_INIT;
    uint _mip         SW_SHADER_SHARED_VALUE_INIT; // 이 디스패치가 짓는 밉
    uint _tileColumns SW_SHADER_SHARED_VALUE_INIT; // 가림 타일 격자(0 이면 타일을 쓰지 않는다 — 프레임 처음 짓기만 쓴다)
    uint _tileRows    SW_SHADER_SHARED_VALUE_INIT;
};

/** display_encode.hlsl(UI 합성 · 인코딩) — C++ FrameDisplayEncode. */
struct DisplayEncodeRootConstants
{
    uint _source        SW_SHADER_SHARED_VALUE_INIT; // 원본(UI 합성은 UI RT, 인코딩은 장면 RT)의 bindless 번호(네이티브). 에뮬은 쓰지 않는다
    float _sourceWidth  SW_SHADER_SHARED_VALUE_INIT; // 원본 픽셀 크기
    float _sourceHeight SW_SHADER_SHARED_VALUE_INIT;
    float _scale        SW_SHADER_SHARED_DEFAULT( 1.0f ); // UI 합성: UI 신호 → 장면 신호 배율, 인코딩: 출력 최대 휘도(nits)
    uint _quarterTurns  SW_SHADER_SHARED_VALUE_INIT;      // 인코딩이 미리 돌린 백버퍼에 쓸 때의 회전 수(fullscreen.hlsli), UI 합성은 0
};

/** deferred_tile_classify.hlsl — C++ `executeTiledLighting`(LightingPassExecutor.cpp). */
struct DeferredTileRootConstants
{
    uint _albedoIndex SW_SHADER_SHARED_DEFAULT( constant::InvalidIndex::kUint32 ); // G버퍼 알베도의 bindless SRV 번호(에뮬은 0 — 칸으로 읽는다)
    uint _width       SW_SHADER_SHARED_VALUE_INIT;                                 // 뷰 사각형 크기(px) — 자동 렌더 배율이면 첨부보다 작다
    uint _height      SW_SHADER_SHARED_VALUE_INIT;
    uint _capacity    SW_SHADER_SHARED_VALUE_INIT; // 종류 하나의 타일 목록 칸 수(풀 크기의 타일 수) — 종류 c 의 목록은 c × 칸 수에서 시작한다
    uint _mode        SW_SHADER_SHARED_VALUE_INIT; // SW_DEFERRED_TILE_MODE_CLEAR(간접 인자 지우기) · SW_DEFERRED_TILE_MODE_CLASSIFY(분류)
};

/** instance_sort.hlsl 의 여러 패스 정렬(SW_SORT_MULTI_PASS) — C++ FrameGPUCulling::dispatchMultiPassSort. */
struct InstanceSortRootConstants
{
    uint _batch SW_SHADER_SHARED_VALUE_INIT; // 정렬할 배치
    uint _stage SW_SHADER_SHARED_VALUE_INIT; // SW_SORT_STAGE_*(C++ GPUSortStepType)
    uint _span  SW_SHADER_SHARED_VALUE_INIT; // 뒤집기 합치기의 블록 칸 수 · 펼치기의 거리
};

/** meshlet_cull.hlsl — 메시렛 컬링 대상 배치 하나. C++ FrameGPUCulling::dispatchMeshletCull. */
struct MeshletCullRootConstants
{
    uint _batch             SW_SHADER_SHARED_VALUE_INIT; // 배치(컬링 슬롯 인자 안 원소)
    uint _meshletBase       SW_SHADER_SHARED_VALUE_INIT; // t1 안 첫 메시렛
    uint _meshletCount      SW_SHADER_SHARED_VALUE_INIT;
    uint _capacity          SW_SHADER_SHARED_VALUE_INIT; // 배치의 그리는 칸 상한
    uint _argsElement       SW_SHADER_SHARED_VALUE_INIT; // 개수 원소. 그리기 인자는 다음 원소부터 _capacity × _meshletCount 개다
    uint _sectionFirstIndex SW_SHADER_SHARED_VALUE_INIT; // 배치 구간의 첫 인덱스(메시 그릴 인덱스 흐름)
    uint _step              SW_SHADER_SHARED_VALUE_INIT; // SW_MESHLET_STEP_*
};

/** canvas.hlsl — C++ CanvasRenderer. 텍스처 넷을 맨 앞 uint4 에 둬 16 바이트 칸 하나에 든다. */
struct CanvasRootConstants
{
    uint4 _textures     SW_SHADER_SHARED_VALUE_INIT; // 일괄 텍스처 넷 — DX12/Vulkan 은 bindless 전역 번호, DX11/GL 은 서수(t16..t19), 없으면 무효 번호
    uint _quadBase      SW_SHADER_SHARED_VALUE_INIT; // 이 일괄의 첫 사각형 — D3D 는 SV_InstanceID 에 시작 인스턴스를 더하지 않아 시작을 여기로 받는다
    float _targetWidth  SW_SHADER_SHARED_VALUE_INIT; // 대상 픽셀 크기
    float _targetHeight SW_SHADER_SHARED_VALUE_INIT;
    uint _colorVision   SW_SHADER_SHARED_VALUE_INIT; // 색각 보정 방식(0 끔 · 1 적색약 · 2 녹색약 · 3 청색약) — 주 출력만, 렌더 텍스처 대상은 0
    uint _linearMask    SW_SHADER_SHARED_VALUE_INIT; // 일괄 텍스처 칸마다 한 비트, 켜지면 샘플이 선형(C++ 가 Texture2D::isSampledLinear 로 정한다: sRGB 형식 · 선형 렌더 텍스처)
    uint _quarterTurns  SW_SHADER_SHARED_VALUE_INIT; // 대상이 미리 돌린 스왑체인 이미지면 시계 방향 90 도 회전 수(RHISurfaceRotation::getQuarterTurns), 텍스처 대상은 0
};

/** @brief 캔버스 루트 상수 `_linearMask` 의 칸 비트입니다. */
struct CanvasLinearMask
{
    static uint pack( uint textureSlot ) { return 1u << textureSlot; }
    /// 없는 칸(무효 번호)은 false 다.
    static bool has( uint linearMask, uint textureSlot ) { return textureSlot < 32u && ( ( linearMask >> textureSlot ) & 1u ) != 0u; }
};

/** particle.hlsl — C++ VFXParticleRenderer. 방출기 행렬의 열은 실수 비트(C++ VFXGPUSimulation::writeWorldColumns)라 셰이더가 asfloat 으로 읽는다. */
struct ParticleRootConstants
{
    uint _draw      SW_SHADER_SHARED_VALUE_INIT;                 // 이 방출기의 그리기 기록 번호(g_SwParticleDraws)
    uint _texture   SW_SHADER_SHARED_VALUE_INIT;                 // DX12/Vulkan 은 bindless 전역 번호, DX11/GL 은 서수 0(머티리얼 텍스처 슬롯 t16)
    uint _flags     SW_SHADER_SHARED_VALUE_INIT;                 // 비트 0 · 1 은 SW_PARTICLE_FLAG_*, 비트 2 · 3 은 정렬(kParticleAlignment*), 위 비트는 순서 구간의 첫 칸 + 1(0 = 순서 없음). 담기는 vfx_simulate.h ParticleFlagPacking
    uint _drawCount SW_SHADER_SHARED_VALUE_INIT;                 // 그리기 기록 수 — 기록 번호를 그 안으로 자른다(SW_MATERIAL 의 클램프와 같은 까닭)
    uint4           _worldColumn[3] SW_SHADER_SHARED_VALUE_INIT; // 방출기 행렬(행벡터 규약)의 열 0..2 — 월드 = dot( float4( 로컬, 1 ), 열 )
};

/** vfx_simulate.hlsl — C++ VFXGPUSimulation::recordEmitterPasses. */
struct VFXSimulateRootConstants
{
    uint _paramBase SW_SHADER_SHARED_VALUE_INIT; // 이 방출기 매개변수 구간의 첫 행
    uint _pass      SW_SHADER_SHARED_VALUE_INIT; // 패스 번호(SW_VFX_PASS_*)와 단계 번호 — vfx_simulate.h VFXPassPacking
};

/** gpu_nan_check.hlsl — C++ GPUNanCheck(개발 도구). */
struct NanCheckRootConstants
{
    uint _textureIndex SW_SHADER_SHARED_VALUE_INIT; // 감시할 텍스처의 bindless 번호
    uint _width        SW_SHADER_SHARED_VALUE_INIT; // 텍스처 크기(px)
    uint _height       SW_SHADER_SHARED_VALUE_INIT;
    uint _slot         SW_SHADER_SHARED_VALUE_INIT; // 카운터 슬롯
};

/** water/water_ripple_simulate.hlsl — C++ WaterRippleRenderer. */
struct WaterRippleRootConstants
{
    float _windowMinX  SW_SHADER_SHARED_VALUE_INIT; // 이번 창의 최소 모서리(월드 x · z, m)
    float _windowMinZ  SW_SHADER_SHARED_VALUE_INIT;
    float _texelSize   SW_SHADER_SHARED_VALUE_INIT; // 텍셀 한 변(m)
    float _deltaTime   SW_SHADER_SHARED_VALUE_INIT; // 이번 걸음의 길이(초, 0 보다 크다)
    float _propagation SW_SHADER_SHARED_VALUE_INIT; // 전파 계수 c²(WaterRippleMath::computePropagation)
    float _heightKeep  SW_SHADER_SHARED_VALUE_INIT; // 걸음마다 남는 높이 · 속도 비율(감쇠)
    float _foamKeep    SW_SHADER_SHARED_VALUE_INIT; // 걸음마다 남는 거품 비율
    int _shiftX        SW_SHADER_SHARED_VALUE_INIT; // 지난 창에서 이번 창까지 옮긴 텍셀 수(창이 시점을 따라간다)
    int _shiftZ        SW_SHADER_SHARED_VALUE_INIT;
    uint _sourceCount  SW_SHADER_SHARED_VALUE_INIT; // 원천 버퍼에 든 원천 수(SW_WATER_RIPPLE_SOURCE_CAPACITY 이하)
    uint _reset        SW_SHADER_SHARED_VALUE_INIT; // 1 이면 지난 상태를 0 으로 읽는다(처음 · 쉬었다 다시 시작 · 씬이 바뀜)
    uint _outputIndex  SW_SHADER_SHARED_VALUE_INIT; // 출력 텍스처의 RW 번호(네이티브) · RW 슬롯 서수(에뮬 — 0)
};

/** surface/surface_deform_simulate.hlsl — C++ SurfaceDeformLayer. */
struct SurfaceDeformRootConstants
{
    uint _mode           SW_SHADER_SHARED_VALUE_INIT; // SW_SURFACE_DEFORM_MODE_*
    uint _resolution     SW_SHADER_SHARED_VALUE_INIT; // 창 한 변의 칸 수(출력 텍스처 크기)
    uint _outputIndex    SW_SHADER_SHARED_VALUE_INIT; // 출력 텍스처의 RW 번호(네이티브) · RW 슬롯 서수(에뮬 — 0)
    float _texelSize     SW_SHADER_SHARED_VALUE_INIT; // 칸 한 변(m)
    float _depthRange    SW_SHADER_SHARED_VALUE_INIT; // 텍스처가 담는 높이 범위(m)
    uint _rippleBase     SW_SHADER_SHARED_VALUE_INIT; // 상태 버퍼에서 물결이 시작하는 원소(타일 풀 뒤)
    uint _ringX          SW_SHADER_SHARED_VALUE_INIT; // 창의 첫 칸이 물결 격자에서 차지하는 자리(창 칸 번호를 한 변으로 감은 나머지)
    uint _ringZ          SW_SHADER_SHARED_VALUE_INIT;
    uint _rippleHalf     SW_SHADER_SHARED_VALUE_INIT; // 이번 높이가 든 벌(0 · 1). 걸음은 다른 벌에 쓴다
    uint _rippleOn       SW_SHADER_SHARED_VALUE_INIT; // 0 이면 수면이 잔잔하다(상태를 읽지 않는다)
    uint _reset          SW_SHADER_SHARED_VALUE_INIT; // 1 이면 남은 물결을 버리고 잔잔한 수면에서 시작한다
    int _shiftX          SW_SHADER_SHARED_VALUE_INIT; // 지난 창에서 이번 창까지 옮긴 칸 수
    int _shiftZ          SW_SHADER_SHARED_VALUE_INIT;
    uint _pressBegin     SW_SHADER_SHARED_VALUE_INIT; // 작업 버퍼에서 이번에 누를 물결의 첫 원소와 수
    uint _pressCount     SW_SHADER_SHARED_VALUE_INIT;
    float _keepScale     SW_SHADER_SHARED_VALUE_INIT; // 물결 한 걸음의 계수(SurfaceDeformMath::computeRipple*Scale)
    float _previousScale SW_SHADER_SHARED_VALUE_INIT;
    float _neighborScale SW_SHADER_SHARED_VALUE_INIT;
};

/** rhi_contract.hlsl — C++ RHIContractCheck(개발 도구). */
struct RHIContractRootConstants
{
    float4 _color      SW_SHADER_SHARED_VALUE_INIT;
    uint _textureIndex SW_SHADER_SHARED_VALUE_INIT; // 엔진 텍스처 칸(WaterRipple)의 번호. 걸지 않은 그리기는 무효 번호다
};

/**
 * @brief 층 굽기(layer_bake.hlsl) 루트 상수의 회전 · 깃발 칸(g_SwBakeRotationFlags)입니다. C++ TextureLayerBakeConstants 가 담는다.
 * @details 아래 16 비트는 회전(unorm16 — PackUtil), 16 · 17 은 섞기(SW_LAYER_BAKE_BLEND_*), 18 은 배치, 19 는 대칭이다.
 */
struct LayerBakePacking
{
    static uint packRotationFlags( uint rotationStep, uint blend, bool bPlaced, bool bMirror )
    {
        return rotationStep | ( ( blend & 0x3u ) << 16u ) | ( bPlaced ? SW_LAYER_BAKE_FLAG_PLACED : 0u ) | ( bMirror ? SW_LAYER_BAKE_FLAG_MIRROR : 0u );
    }
    static uint unpackBlend( uint rotationFlags ) { return ( rotationFlags >> 16u ) & 0x3u; }
    static bool isPlaced( uint rotationFlags ) { return ( rotationFlags & SW_LAYER_BAKE_FLAG_PLACED ) != 0u; }
    static bool isMirrored( uint rotationFlags ) { return ( rotationFlags & SW_LAYER_BAKE_FLAG_MIRROR ) != 0u; }
};

SW_SHADER_SHARED_END

#endif // SW_ENGINE_ROOT_CONSTANT_BLOCKS_H
