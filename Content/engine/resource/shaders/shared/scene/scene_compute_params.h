/**
 * scene_compute_params.h: GPU 장면 컴퓨트(컬링 · 인스턴스 정렬 · 인스턴스 애니메이션 · 메시 모프 · 메시 스킨)의 상수 버퍼 구조체. 셰이더와 C++ 가 이 선언 하나를 컴파일한다.
 *
 * 셰이더는 `cbuffer 이름 { 구조체 g_X; }` 로 받고, C++ 는 `sw::shadermath::GPU*Params` 를 채워 올린다. 굽기 크기 표(shaderslot::kArrGPUStructSize)는 C++ sizeof 로 채운다.
 * 상수 버퍼 배치 규칙(16 바이트 경계) 때문에 스칼라 배열을 두지 않는다. 배열 원소는 하나가 16 바이트 칸 하나라 C++ 배치와 어긋난다.
 * 벡터 · 행렬을 먼저 놓고 스칼라는 뒤에 넷씩 모은다. 두 언어의 오프셋이 같고 채움 칸이 남지 않는다.
 * 두 언어 갈래는 shader_shared.h 가 고른다(C++ 의 uint4 는 uint32[4]).
 */

#ifndef SW_ENGINE_SCENE_COMPUTE_PARAMS_H
#define SW_ENGINE_SCENE_COMPUTE_PARAMS_H

#include "shared/binding/binding_slots.h"
#include "shared/common/shader_shared.h"

// 디스패치 하나가 거르는 컬링 슬롯 수의 상한(C++ FrameGPUCulling::kMaxCullViewsPerDispatch). 뷰 표가 상수 버퍼라 GL 의 UBO 최소 상한(16 KB) 안에 든다.
#define SW_MAX_CULL_VIEWS 16

// 가닥 머리카락 상태 버퍼의 머리 원소 수(GPUStrandHairParams).
#define SW_STRAND_HAIR_HEADER_COUNT 2
// 그룸 하나를 밀어내는 몸 캡슐의 상한.
#define SW_STRAND_HAIR_CAPSULE_CAPACITY 16
// 가닥끼리 밀어내는 밀도 격자의 한 축 칸 수(그룸을 감싸는 정육면체).
#define SW_STRAND_HAIR_GRID_SIZE 32
// 시뮬레이션 디스패치 종류(GPUStrandHairParams::_strandHairMode).
#define SW_STRAND_HAIR_MODE_CLEAR 0
#define SW_STRAND_HAIR_MODE_SPLAT 1
#define SW_STRAND_HAIR_MODE_SOLVE 2

SW_SHADER_SHARED_BEGIN

/**
 * 컬링 뷰 표의 한 행(gpu_cull.hlsl). 디스패치 한 번이 거르는 슬롯마다 하나다. 행마다 다른 값(절두체 · HZB · 단계)만 여기 있다.
 * HZB 셋은 가림 판정이다(C++ HZBOcclusion::fillCullParams). 판정 발자국(_hzbControl.w)이 0 이면 셰이더가 나머지를 읽지 않는다.
 */
struct GPUCullView
{
    float4   _frustumPlanes[6];
    float4x4 _hzbViewProj; // HZB 의 깊이를 그린 뷰-투영(행 벡터 규약, Transform::computeClipPosition 과 같다)
    uint4    _hzbControl;  // xy HZB 를 지은 깊이 사각형(px), z 밉 수, w 판정 발자국(한 축 텍셀 수, 0 이면 가림 판정 끔)
    float4   _lodDepthRow; // 인스턴스 LOD 선택의 깊이 식 항(LODView::computeProjectionTerms). xyz 클립 w 를 만드는 열(m14 m24 m34), w = m44
    float4   _lodView;     // xyz 눈 위치, w 투영 y 배율 ÷ 허용 오차 NDC(MeshLODSettings::computeErrorNDC). 허용 월드 오차 = 깊이 / w
    // 아래 스칼라 열둘이 16 바이트 칸 셋을 채운다. 하나를 더하면 남는 세 칸을 채운다.
    float              _hzbDepthBias;                                               // HZB 깊이 치우침(NDC). 가장 가까운 깊이가 최대 깊이 + 이 값보다 멀어야 가렸다
    float              _sizeCullFactor;                                             // 화면 크기 문턱 ÷ 투영 y 배율: 경계 구 반지름 < 값 × 거리(원근은 눈까지, 직교는 _lodDepthRow.w)면 그리지 않는다(0 이면 끔)
    float              _lodRefineHysteresis;                                        // 고운 쪽 여유(MeshLODSettings::_refineHysteresis)
    uint               _lodFadeStep;                                                // 이번 프레임의 LOD 전환 진행량(0 ~ 255, 0 이면 바로 바꾸고 상태 버퍼를 읽지 않는다)
    uint               _bLODStateReset;                                             // 1 이면 LOD 전환 상태를 비운다
    uint               _cullPhase;                                                  // 0 한 단계 · 1 앞 단계(가려진 차례를 적는다) · 2 뒤 단계(적힌 차례만 다시 판정한다). gpu_cull.hlsl 머리말
    uint _statsElement SW_SHADER_SHARED_DEFAULT( constant::InvalidIndex::kUint32 ); // 빠진 수를 적는 간접 인자 원소(슬롯 구간 안, GPUScene::getCullStatsArgumentIndex). kInvalidIndex 면 세지 않는다
    uint               _passMask;                                                   // 이 행의 패스 비트(GPUInstance::Flag). 이 비트와 _viewMask 중 하나라도 인스턴스에 없으면 세지 않는다
    uint               _viewMask;                                                   // 이 행이 거르는 비트(GPUCullSlotVisibility::getViewBits — 카메라 행은 렌더 레이어, 그림자 행은 조명 채널)
    uint               _argsBase;                                                   // 슬롯 구간의 시작(GPUCullLayout): 간접 인자 원소
    uint               _visibleBase;                                                // 슬롯 구간의 시작: 가시 목록 칸
    uint               _lodStateBase;                                               // 슬롯 구간의 시작: LOD 전환 상태 칸
};

/** 컬링 디스패치 상수(gpu_cull.hlsl `CullParams`, b0). 앞 칸은 슬롯이 모두 같은 값(장면 크기)이고 뒤는 슬롯마다의 뷰 표다. */
struct GPUCullParams
{
    uint        _instanceCount;
    uint        _batchCount;
    uint        _visibleSlotCount;  // 슬롯당 가시 목록의 칸 수(가시 구간의 합). 쓰기 범위
    uint        _instanceSlotCount; // 칸 순 인스턴스 버퍼의 원소 수(GPUScene 칸 수). 차례가 가리킨 칸의 범위
    uint4       _viewCount;         // x 표에 쓴 행 수
    GPUCullView _views[SW_MAX_CULL_VIEWS];
};

/** @brief 차례 보존 압축의 블록 칸 자리입니다(gpu_cull.hlsl 머리말의 슬롯 구간 · C++ GPUCullLayout). */
struct GPUCullBlockLayout
{
    /// 블록 칸 수 W. @p visibleCount 는 가시 구간의 합이다.
    static uint computeWordCount( uint visibleCount, uint batchCount ) { return ( visibleCount >> SW_CULL_COMPACT_BLOCK_SHIFT ) + batchCount; }
    /// 가시 구간이 @p visibleBase 에서 시작하는 배치의 첫 블록 칸. 배치 번호를 더해 배치를 64 칸에 맞추지 않아도 겹치지 않는다.
    static uint computeStart( uint visibleBase, uint batchIndex ) { return ( visibleBase >> SW_CULL_COMPACT_BLOCK_SHIFT ) + batchIndex; }
};

/** 인스턴스 정렬 디스패치 상수(instance_sort.hlsl `SortParams`, b0). */
struct GPUSortParams
{
    float4 _cameraPosition; // xyz 월드 카메라 위치
    uint   _instanceCount;
    uint   _batchCount;
    uint   _bUseViewRank;        // 1 이면 t2 의 뷰 순번으로 정렬한다(추가 뷰), 0 이면 인스턴스 번호(주 시점 · 그림자)
    uint   _transparentTailBase; // 순번 표 0 번이 가리키는 인스턴스 번호
    uint4  _segment;             // 컬링 슬롯 구간의 시작(GPUCullLayout): x 간접 인자 원소, y 가시 목록 칸
};

/** 인스턴스 애니메이션 디스패치 상수(instance_animation.hlsl `AnimationParams`, b0). */
struct GPUAnimationParams
{
    float _time;       // 씬 시작부터의 절대 시간(초)
    float _baseSpeed;  // 기준 각속도(라디안/초)
    float _speedRange; // 시드가 만드는 속도 편차의 폭(라디안/초)
    uint  _instanceCount;
};

/** 메시 모프 디스패치 상수(mesh_morph.hlsl `MorphParams`, b0). */
struct GPUMorphParams
{
    float _time;      // 씬 시작부터의 절대 시간(초)
    float _amplitude; // 변형 크기(로컬 단위). 도형이 단위 크기라 0.5 를 넘으면 뭉개진다
    float _frequency; // 공간 주파수. 클수록 물결이 촘촘하다
    uint  _vertexCount;
};

/**
 * 메시렛 하나(meshlet_cull.hlsl t1) — 메시 그릴 인덱스 흐름의 이어진 삼각형 구간과 메시 공간 경계. C++ MeshletSet 이 만든다.
 * 원뿔은 meshopt_computeClusterBounds 의 값이다: dot(중심 - 눈, 축) >= 값 × 거리 + 반지름이면 모든 삼각형이 뒷면이다(퇴화 메시렛은 값 1, 축 0).
 */
struct GPUMeshlet
{
    float3 _center;
    float  _radius;
    float3 _coneAxis;
    float  _coneCutoff;
    uint   _firstIndex; // 메시의 그릴 인덱스 흐름(LOD 0 뒤에 낮은 단계) 안 첫 인덱스
    uint   _indexCount;
    uint2  _pad;
};

/** 메시렛 컬링 디스패치 상수(meshlet_cull.hlsl `MeshletCullParams`, b0). 컬링 슬롯 하나(주 시점 또는 태양 캐스케이드)의 인자를 읽는다. */
struct GPUMeshletCullParams
{
    float4   _frustumPlanes[6];
    float4   _coneView;    // 원뿔 판정의 눈: w 1 이면 xyz 월드 눈 위치(원근), 2 면 xyz 시선 방향(직교 — 태양 그림자), 0 이면 판정하지 않는다
    float4x4 _hzbViewProj; // HZB 셋은 GPUCullView 와 같은 값이다(가림은 주 시점만 — 다른 슬롯은 _hzbControl.w 0)
    uint4    _hzbControl;
    float    _hzbDepthBias;
    uint     _bCountCulled; // 1 이면 빠진 메시렛을 센다
    uint     _statsElement; // 통계 원소(버퍼 처음부터)
    uint     _argsBase;     // 이 컬링 슬롯의 인자 시작 원소
};

/** 스킨 팔레트 · 메시 스킨 디스패치 상수(skin_palette.hlsl · mesh_skin.hlsl `SkinParams`, b0). */
struct GPUSkinParams
{
    uint  _skinVertexBase;        // 풀 안에서 스킨 구간이 시작하는 정점
    uint  _skinVertexCount;       // 스킨 구간의 정점 수(모든 인스턴스의 합)
    uint  _skinBoneCount;         // 팔레트의 본 수. 범위 밖 번호를 막는다
    uint  _skinInstanceCount;     // 인스턴스 표의 줄 수
    uint4 _skinFrameElementCount; // x 팔레트 버퍼의 본 행 뒤 프레임 값 원소(float4) 수
};

/**
 * 가닥 머리카락 시뮬레이션 상수(strand_hair_simulate.hlsl `StrandHairParams`, b0). 그룸 하나의 디스패치 종류(밀도 비우기 · 뿌리기 · 풀기)마다 하나다.
 * 상태 버퍼(float4)는 머리 SW_STRAND_HAIR_HEADER_COUNT 원소(0 색 · 거칠기, 1 x 뿌리 굵기 y 점 수 z 가닥 수), 이번 점(가닥 × 점), 지난 점(가닥 × 점)이다.
 */
struct GPUStrandHairParams
{
    float4x4 _strandHairWorld;
    float4   _strandHairColorRoughness;    // rgb 선형 색, w 거칠기
    float4   _strandHairAccelerationDelta; // xyz 가속도(중력 + 바람, m/s^2), w 이번 걸음(초, 0 이면 멈춤)
    float4   _strandHairHead;              // xyz 머리 구의 월드 중심, w 반지름
    float4   _strandHairControl;           // x 복원 비율, y 감쇠(둘 다 60 Hz 한 걸음 기준), z 속도 보정(이번 걸음 / 지난 걸음), w 뿌리 굵기(m)
    float4   _strandHairGrid;              // xyz 밀도 격자의 최소 모서리(월드), w 칸 한 변(m)
    uint     _strandHairStrandCount;
    uint     _strandHairPointCount;
    uint     _strandHairReset; // 1 이면 쉬는 모양에서 다시 시작한다
    uint     _strandHairMode;  // SW_STRAND_HAIR_MODE_*
    uint     _strandHairCapsuleCount;
    float    _strandHairRepulsion; // 걸음마다 붐비는 칸에서 벗어나는 거리(칸 한 변 비율). 0 이면 격자를 만들지 않는다
    uint2    _strandHairPad;
    float4   _arrStrandHairCapsuleStart[SW_STRAND_HAIR_CAPSULE_CAPACITY]; // xyz 월드 시작점, w 반지름
    float4   _arrStrandHairCapsuleEnd[SW_STRAND_HAIR_CAPSULE_CAPACITY];   // xyz 월드 끝점(구는 시작점과 같다)
};

SW_SHADER_SHARED_END

#endif // SW_ENGINE_SCENE_COMPUTE_PARAMS_H
