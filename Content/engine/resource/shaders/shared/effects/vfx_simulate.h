/**
 * vfx_simulate.h — GPU 입자 시뮬레이션(vfx_simulate.hlsl · vfx_mesh_instance.hlsl · vfx_particle_sort.hlsl) · 입자 그리기(particle.hlsl)와 C++ `VFXGPUSimulation` 이 함께 읽는 계약이다.
 * C++ 가 그대로 include 하므로 숫자 #define 과 두 언어가 함께 받는 구조체(입자 원소 `GPUParticle` · `VFXParticleState` · 그리기 기록 `ParticleDrawData` · 힘장 `VFXForceField`), 루트 상수 비트의 담기 · 풀기만 둔다(shader_shared.h 뼈대). 모듈 식은 vfx_module_math.hlsli 다.
 *
 * 매개변수 버퍼(StructuredBuffer<uint4> g_VFXParams, t0)에 방출기마다 한 구간이 이어 붙고, 루트 상수 `_paramBase` 가 그 첫 행이다. 실수는 비트 그대로 담는다(asfloat).
 * 방출기들은 상태 · 렌더 입력 · 인자 버퍼 한 벌(페이지, C++ VFXEmitterBufferPool)을 나눠 쓴다. 각자의 시작 위치는 매개변수 행이 싣고(SW_VFX_PARAM_ROW_BUFFER · SW_VFX_SORT_ROW_HEADER ·
 * SW_VFX_MESH_ROW_BUFFER), 그리기는 `ParticleDrawData::_particleFirst` 다. 아래 SW_VFX_ARGS_WORD_* 는 그 방출기 인자 구간의 첫 단어 기준이다.
 * 행 번호는 구간 첫 행 기준이다. 해시 상수(splitmix64)와 충돌의 띄움 거리도 C++ 가 올린다 — 셰이더에 같은 값을 다시 적지 않는다.
 * 행렬은 행벡터 규약의 행 넷(C++ float4x4 의 _11.._14 가 첫 행)이다 — 점은 x·행0 + y·행1 + z·행2 + 행3.
 * 간접 인자 버퍼(g_VFXArgsRW, u2)는 32 비트 단어다 — [0..3] RHIDrawIndirectCommand, 그 뒤 살아 있는 수 · 지금 반쪽(다음 디스패치가 읽는다) ·
 * 풀이 차서 버린 입자의 누적 수(고정 SW_VFX_ARGS_WORD_COUNT 단어), 그 뒤 빈 인스턴스 칸 스택(풀 크기), 살아 있는 입자의 인스턴스 칸(풀 크기), 다중 그룹 칸이다.
 * 인스턴스 칸(`VFXParticleState::_particleIndex.w`, 0 ~ 풀 - 1)은 입자가 수명 내내 쥔다 — 태어날 때 빈 칸 스택 꼭대기에서 꺼내고 죽으면 돌려준다(언리얼 Niagara GPU 의
 * free ID 목록, 유니티 VFX Graph 의 dead list). 스택 깊이는 늘 풀 - 살아 있는 수라 따로 세지 않고, 꺼내기 · 돌려주기 자리는 압축의 접두사 합으로 정해 원자 연산 없이 결정적이다.
 * 파티클 라이트(VFXLightDef)는 라이트 버퍼(g_VFXLightsRW, u3 — 씬 라이트 목록과 같은 버퍼)의 GPU 구간에 쓴다. 방출기가 받은 슬롯 범위는 SW_VFX_PARAM_ROW_LIGHT 행이 알려 주고,
 * 슬롯 하나가 살아 있는 입자 하나다(앞의 슬롯 수 개). 입자가 모자란 슬롯은 반경 0 의 죽은 점광으로 덮어쓴다(그리드에 들지 않는다).
 */

#ifndef SW_ENGINE_VFX_SIMULATE_H
#define SW_ENGINE_VFX_SIMULATE_H

#include "shared/binding/binding_slots.h"
#include "shared/common/shader_shared.h"

// 그룹 하나 = 방출기 하나. 스레드가 입자를 이만큼씩 나눠 돈다(풀 크기에 상한이 없다 — 덩어리를 차례로 돈다).
#define SW_VFX_SIMULATE_THREAD_COUNT 256u
// 메시 인스턴스 쓰기(vfx_mesh_instance.hlsl)의 그룹 크기 — 풀 자리 하나가 스레드 하나다.
#define SW_VFX_MESH_INSTANCE_THREAD_COUNT 64u
// 입자 하나(띠는 마디 하나)의 정점 수 — particle.hlsl 이 SV_VertexID 로 모서리 여섯을 만든다. 간접 인자의 정점 수다.
#define SW_VFX_PARTICLE_VERTEX_COUNT 6u
// 디스패치 하나가 도는 단계의 상한. 렌더 스레드가 늦어 더 밀리면 남은 단계는 다음 프레임에 돈다.
#define SW_VFX_MAX_STEPS_PER_DISPATCH 32u

#define SW_VFX_PARAM_ROW_HEADER                  0u  // (풀 크기, 단계 수, 플래그 SW_VFX_FLAG_*, 입자 하나의 정점 수)
#define SW_VFX_PARAM_ROW_SEED                    1u  // (방출기 씨앗의 mix64 lo, hi, 황금비 lo, hi)
#define SW_VFX_PARAM_ROW_MIXER                   2u  // (splitmix64 첫 곱수 lo, hi, 둘째 곱수 lo, hi)
#define SW_VFX_PARAM_ROW_VELOCITY_MIN            3u  // (초기 속도 최소 xyz, 수명 최소)
#define SW_VFX_PARAM_ROW_VELOCITY_MAX            4u  // (초기 속도 최대 xyz, 수명 최대)
#define SW_VFX_PARAM_ROW_GRAVITY                 5u  // (중력 xyz, 단계 하나의 시간)
#define SW_VFX_PARAM_ROW_CURVE_SIZE_RED          6u  // (크기 커브의 첫 행, 키 수, 빨강 커브의 첫 행, 키 수)
#define SW_VFX_PARAM_ROW_CURVE_GREEN_BLUE        7u  // (초록 첫 행, 키 수, 파랑 첫 행, 키 수)
#define SW_VFX_PARAM_ROW_CURVE_ALPHA             8u  // (알파 첫 행, 키 수, 0, 0)
#define SW_VFX_PARAM_ROW_COLLISION               9u  // (반발 계수, 마찰, 띄움 거리, 깊이 두께) — 실수
#define SW_VFX_PARAM_ROW_DEPTH_INFO              10u // (깊이 히스토리 폭, 높이, RW 텍스처 번호 — 네이티브는 bindless UAV, 에뮬은 서수 0, 0)
#define SW_VFX_PARAM_ROW_DEPTH_EYE               11u // (히스토리 시점의 눈 위치 xyz, 0)
#define SW_VFX_PARAM_ROW_WORLD                   12u // 시뮬레이션 공간 → 월드 행렬 행 넷(12..15) — 로컬 공간은 방출기 행렬, 월드 공간은 기준 틀
#define SW_VFX_PARAM_ROW_INVERSE_WORLD           16u // 그 역 행 넷(16..19)
#define SW_VFX_PARAM_ROW_DEPTH_VIEW_PROJ         20u // 히스토리 시점의 뷰-투영 행 넷(20..23)
#define SW_VFX_PARAM_ROW_DEPTH_INVERSE_VIEW_PROJ 24u // 그 역 행 넷(24..27)
#define SW_VFX_PARAM_ROW_LIGHT                   28u // 파티클 라이트 (라이트 버퍼 안의 첫 슬롯 번호, 슬롯 수 — 0 이면 빛 없음, 월드 반경 실수, 세기 실수)
#define SW_VFX_PARAM_ROW_USER_TINT               29u // 사용자 파라미터 색 곱 RGBA 실수(VFXEmitterUserValues::_tint)
#define SW_VFX_PARAM_ROW_USER_SIZE               30u // 사용자 파라미터 크기 곱 실수, 0, 0, 0
#define SW_VFX_PARAM_ROW_SPAWN_SHAPE             31u // 생성 모양 (상자 반 크기 xyz 실수, 모양 번호 SW_VFX_SPAWN_SHAPE_*) — VFXSpawnShapeDef
#define SW_VFX_PARAM_ROW_EMITTER_TO_SIMULATION   32u // 새 입자의 위치 · 속도를 시뮬레이션 공간으로 옮기는 행렬 행 넷(32..35) — 로컬 공간은 단위, 월드 공간은 방출기 행렬 × 기준 틀의 역
#define SW_VFX_PARAM_ROW_SPAWN_RADIUS            36u // 생성 모양 (반지름, 반지름 두께, 원뿔 반각, 바깥쪽 속도) 실수
#define SW_VFX_PARAM_ROW_ROTATION                37u // 회전 (태어날 때 각 최소, 최대, 각속도 최소, 최대) 실수 — VFXRotationDef
#define SW_VFX_PARAM_ROW_FORCE                   38u // 힘 (항력, 난류 세기, 난류 주파수, 0) 실수 — VFXForceDef
#define SW_VFX_PARAM_ROW_WIND                    39u // (바람 속도 xyz — 월드, 바람을 따르는 비율 1/s) 실수 — VFXForceDef::_windResponse
#define SW_VFX_PARAM_ROW_FIELD_INFO              40u // (힘장 수, 힘장 배율 실수, 0, 0) — VFXForceDef::_fieldScale
#define SW_VFX_PARAM_ROW_FIELD_FIRST             41u // 힘장마다 SW_VFX_FIELD_ROWS 행: (중심, 방향) (반 크기, 모양) (축, 저항) (세기 0 · 0.5 · 1, 중력 배율) (흐름 0 · 0.5 · 1, 0)
#define SW_VFX_FIELD_ROWS                        5u
#define SW_VFX_MAX_FORCE_FIELD                   8u    // 방출기 · 천 하나가 받는 힘장 수(가까운 것부터)
#define SW_VFX_PARAM_ROW_BOIDS                   81u   // 군집 — (이웃 반지름, 분리 반지름, 분리 · 정렬 가중)(응집 가중, 최고 속력, 장애물 반지름, 장애물 가중)(장애물 중심 xyz — 방출기 공간, 0)
#define SW_VFX_BOIDS_CELL_COUNT                  1024u // 군집 격자의 해시 칸 수(2 의 거듭제곱)
#define SW_VFX_BOIDS_MAX_NEIGHBORS               32u   // 입자 하나가 보는 이웃 수
#define SW_VFX_PARAM_ROW_BUFFER                  84u   // 페이지 안의 시작 위치 (입자 상태 원소, 렌더 입력 원소, 인자 단어, 0)
#define SW_VFX_PARAM_ROW_FIRST_STEP              85u   // 단계마다 한 행 (만들 입자 수, 첫 입자 번호 lo, hi, 0) — 커브 키는 그 뒤

// 힘장의 방향 · 모양 번호(VFXForceField)
#define SW_VFX_FIELD_DIRECTION_UNIFORM   0u
#define SW_VFX_FIELD_DIRECTION_TO_CENTER 1u
#define SW_VFX_FIELD_DIRECTION_SWIRL     2u
#define SW_VFX_FIELD_DIRECTION_RADIAL    3u // 3 차원 바깥(폭발). 세기가 음수면 흡인
#define SW_VFX_FIELD_SHAPE_BOX           0u
#define SW_VFX_FIELD_SHAPE_SPHERE        1u
#define SW_VFX_FIELD_SHAPE_CYLINDER      2u

// 생성 모양 번호 — C++ VFXSpawnShape 의 값과 같다(VFXGPUSimulation.cpp 의 static_assert).
#define SW_VFX_SPAWN_SHAPE_BOX    0u
#define SW_VFX_SPAWN_SHAPE_SPHERE 1u
#define SW_VFX_SPAWN_SHAPE_CONE   2u
#define SW_VFX_SPAWN_SHAPE_CIRCLE 3u
// 커브 키 하나의 행 수 — (시각, 값, 들어오는 접선, 나가는 접선), (상수면 1, 직선이면 1, 0, 0). 둘 다 0 이면 에르미트다(FloatCurve 와 같은 식).
#define SW_VFX_PARAM_ROWS_PER_KEY 2u

#define SW_VFX_FLAG_RESET          1u  // 이번 디스패치 전에 입자를 모두 지운다(재생 시작)
#define SW_VFX_FLAG_RIBBON         2u  // 띠 — 그릴 인스턴스는 이웃 입자 둘이 한 마디라 살아 있는 수보다 하나 적다
#define SW_VFX_FLAG_COLLIDE_BOUNCE 4u  // 깊이 충돌 — 닿으면 튄다
#define SW_VFX_FLAG_COLLIDE_KILL   8u  // 깊이 충돌 — 닿으면 사라진다
#define SW_VFX_FLAG_DEPTH_READY    16u // 이번 프레임에 깊이 히스토리가 있다(없으면 충돌을 보지 않는다 — 첫 프레임 · 크기가 바뀐 프레임)

// 정렬 일(vfx_particle_sort.hlsl) 하나의 구간 — 같은 매개변수 버퍼에 일마다 SW_VFX_SORT_ROWS 행이 이어 붙는다. 디스패치 하나가 일 여럿을 돌고 그룹 번호가 일 번호다(루트 상수 g_VFXSortParamBase 는 첫 일의 첫 행).
#define SW_VFX_SORT_ROW_HEADER 0u // (순서 첫 칸, 모드, 렌더 입력 시작 원소, 인자 시작 단어)
#define SW_VFX_SORT_ROW_WORLD  1u // 방출기 행렬의 열 0..2 (1..3)
#define SW_VFX_SORT_ROW_EYE    4u // (눈 xyz, 축 사용 1/0)
#define SW_VFX_SORT_ROW_AXIS   5u // (축 xyz, 0)
#define SW_VFX_SORT_ROWS       6u

// 메시 인스턴스 쓰기(vfx_mesh_instance.hlsl)의 구간 — 같은 매개변수 버퍼의 다른 구간이고, 루트 상수 g_VFXMeshParamBase 가 첫 행이다.
#define SW_VFX_MESH_ROW_HEADER     0u // (풀 크기, 0, 메시 반지름, 그 행렬의 최대 축 배율) — 뒤 둘은 실수
#define SW_VFX_MESH_ROW_WORLD      1u // 시뮬레이션 공간 → 월드 행렬 행 넷(1..4)
#define SW_VFX_MESH_ROW_BUFFER     5u // 페이지 안의 시작 위치 (렌더 입력 원소, 인자 단어, 0, 0)
#define SW_VFX_MESH_ROW_FIRST_SLOT 6u // 입자 인스턴스 칸(0 ~ 풀 - 1)마다 GPUScene 칸(행 하나에 넷, SW_VFX_INVALID_SLOT 이면 쓰지 않는다)
#define SW_VFX_INVALID_SLOT        0xFFFFFFFFu

// 입자 상태의 반쪽 수 — 단계마다 한쪽에서 읽어 다른 쪽에 압축한다(방출기의 상태 구간 = 풀 크기 × 이 수).
#define SW_VFX_STATE_HALF_COUNT 2u

#define SW_VFX_ARGS_WORD_ALIVE   4u
#define SW_VFX_ARGS_WORD_HALF    5u
#define SW_VFX_ARGS_WORD_DROPPED 6u
// 다중 그룹 경로(풀이 SW_VFX_MULTI_GROUP_MIN_POOL 이상)의 단계 사이 값 — 같은 단어 뒤로 그룹마다 개수(나중엔 시작 위치)가 이어 붙는다.
#define SW_VFX_ARGS_WORD_SCRATCH_TOTAL 7u // 단계 하나의 압축 전 입자 수(살아 있던 수 + 새로 만든 수) — 압축 디스패치가 읽는다
#define SW_VFX_ARGS_WORD_COUNT         8u // 고정 단어 수
#define SW_VFX_ARGS_WORD_DEAD_FIRST    8u // 빈 인스턴스 칸 스택(풀 크기 단어) — [0, 풀 - 살아 있는 수) 가 빈 칸이고 끝이 꼭대기다
// 살아 있는 입자의 인스턴스 칸(렌더 입력 순서, 풀 크기 단어)의 첫 단어 — 메시 인스턴스 쓰기(vfx_mesh_instance.hlsl)가 읽는다.
#define SW_VFX_ARGS_WORD_ALIVE_SLOT_FIRST( poolSize ) ( SW_VFX_ARGS_WORD_DEAD_FIRST + ( poolSize ) )
// 다중 그룹 칸의 첫 단어 — 그룹 g 의 칸은 이 번호 + g. 다중 그룹 방출기만 그룹 수만큼 버퍼를 늘린다.
#define SW_VFX_ARGS_WORD_GROUP_FIRST( poolSize ) ( SW_VFX_ARGS_WORD_DEAD_FIRST + ( poolSize ) * 2u )

// 다중 그룹 경로: 풀 크기가 이 수 이상이면 단계마다 디스패치 셋(적분 · 접두사 합 · 압축)으로 돈다. 아니면 그룹 하나가 한 디스패치로 모든 단계를 돈다(두 경로는 같은 결과다).
#define SW_VFX_MULTI_GROUP_MIN_POOL 4096u
// 루트 상수 `_pass` 에 담는 패스 번호다(아래 비트, 단계 번호는 그 위 — 아래 VFXPassPacking).
#define SW_VFX_PASS_SINGLE     0u // 한 디스패치가 모든 단계와 렌더 입력까지(풀이 작을 때)
#define SW_VFX_PASS_BEGIN      1u // (그룹 1, 다중 그룹) 재생 시작이면 살아 있는 수 · 반쪽 · 버린 수를 지우고 인자를 비운다
#define SW_VFX_PASS_INTEGRATE  2u // (그룹 = 풀 / 스레드 수 올림) 단계의 생성 · 적분 · 생존 표시와 그룹별 살아 있는 수
#define SW_VFX_PASS_SCAN       3u // (그룹 1) 그룹별 수의 접두사 합 → 시작 위치, 살아 있는 수 · 반쪽 · 버린 수 · 간접 인자 갱신
#define SW_VFX_PASS_COMPACT    4u // (그룹 = 풀 / 스레드 수 올림) 그룹마다 자기 시작 위치로 안정 압축
#define SW_VFX_PASS_OUTPUT     5u // (그룹 = 풀 / 스레드 수 올림) 렌더 입력 · 파티클 라이트 쓰기
#define SW_VFX_PASS_GRID_LINK  6u // (그룹 = 풀 / 스레드 수 올림, 군집) 살아 있는 입자를 해시 칸의 임시 목록 머리에 원자 교환으로 건다(목록 순서는 실행마다 다르다)
#define SW_VFX_PASS_BOIDS      7u // (그룹 = 풀 / 스레드 수 올림, 군집) 이웃을 훑어 가속을 입자의 빈 칸에 적는다
#define SW_VFX_PASS_GRID_CLEAR 8u // (그룹 = 칸 수 / 스레드 수, 군집) 칸 머리와 임시 목록 머리를 비운다
#define SW_VFX_PASS_GRID_ORDER 9u // (그룹 = 풀 / 스레드 수 올림, 군집) 임시 목록을 훑어 번호 내림차순 연결 목록(칸 머리 · 다음 번호)을 쓴다 — 실행마다 같다
#define SW_VFX_PASS_STEP_SHIFT 8u
// 군집 방출기의 격자 — 그룹별 칸 뒤에 칸 머리(SW_VFX_BOIDS_CELL_COUNT) 그리고 입자마다 다음 번호(풀 크기). 이웃 패스가 읽는 번호 내림차순 목록이다.
#define SW_VFX_ARGS_WORD_GRID_FIRST( poolSize ) ( SW_VFX_ARGS_WORD_GROUP_FIRST( poolSize ) + ( ( poolSize ) + SW_VFX_SIMULATE_THREAD_COUNT - 1u ) / SW_VFX_SIMULATE_THREAD_COUNT )
// 그 뒤에 같은 크기의 임시 목록(칸 머리 · 다음 번호) — 값은 입자 번호 + 1 이고 0 이 끝이다(SW_VFX_PASS_GRID_LINK 가 쓰고 SW_VFX_PASS_GRID_ORDER 가 읽는다).
#define SW_VFX_ARGS_WORD_GRID_LINK_FIRST( poolSize ) ( SW_VFX_ARGS_WORD_GRID_FIRST( poolSize ) + SW_VFX_BOIDS_CELL_COUNT + ( poolSize ) )
// 군집 격자가 인자 버퍼에서 쓰는 단어 수(번호순 목록 + 임시 목록).
#define SW_VFX_BOIDS_GRID_WORD_COUNT( poolSize ) ( ( SW_VFX_BOIDS_CELL_COUNT + ( poolSize ) ) * 2u )

// 아래 구조체는 C++ 가 같은 선언을 컴파일한다(sw::shadermath). 굽기 크기 표(shaderslot::kArrGPUStructSize)는 C++ sizeof 로 채운다.
SW_SHADER_SHARED_BEGIN

/** @brief 시뮬레이션 루트 상수 `_pass` 의 담기 · 풀기입니다 — 아래 SW_VFX_PASS_STEP_SHIFT 비트가 패스 번호(SW_VFX_PASS_*), 그 위가 단계 번호다. */
struct VFXPassPacking
{
    static uint pack( uint passType, uint stepIndex ) { return passType | ( stepIndex << SW_VFX_PASS_STEP_SHIFT ); }
    static uint unpackPassType( uint packed ) { return packed & ( ( 1u << SW_VFX_PASS_STEP_SHIFT ) - 1u ); }
    static uint unpackStepIndex( uint packed ) { return packed >> SW_VFX_PASS_STEP_SHIFT; }
};

/**
 * @brief 입자 그리기 루트 상수 `_flags` 의 담기 · 풀기입니다(particle.hlsl · C++ VFXParticleRenderer). 비트 자리는 binding_slots.h SW_PARTICLE_* 다.
 * @details 순서 시작은 순서 구간의 첫 칸 + 1 이고 0 이면 순서가 없다. 루트 상수 16 칸이 다 차서 플래그와 함께 싣는다.
 */
struct ParticleFlagPacking
{
    /// @p styleFlags 는 SW_PARTICLE_FLAG_* 의 합이다.
    static uint pack( uint styleFlags, uint alignment, uint orderStart )
    {
        return styleFlags | ( ( alignment & SW_PARTICLE_ALIGNMENT_MASK ) << SW_PARTICLE_ALIGNMENT_SHIFT ) | ( orderStart << SW_PARTICLE_ORDER_SHIFT );
    }
    static uint unpackAlignment( uint flags ) { return ( flags >> SW_PARTICLE_ALIGNMENT_SHIFT ) & SW_PARTICLE_ALIGNMENT_MASK; }
    static uint unpackOrderStart( uint flags ) { return flags >> SW_PARTICLE_ORDER_SHIFT; }
    /// 순서 시작이 플래그 칸의 남은 비트에 들어가는지.
    static bool canPackOrderStart( uint orderStart ) { return orderStart <= ( 0xFFFFFFFFu >> SW_PARTICLE_ORDER_SHIFT ); }
};

/** @brief 입자 모듈 식 · 힘장의 벡터입니다. C++ 에서는 `sw::float3` 의 별칭이라 변환이 없다. */
#if defined( __cplusplus )
using VFXModuleVector = ::sw::float3;
#else
struct VFXModuleVector
{
    float _x;
    float _y;
    float _z;
};
#endif

/**
 * @brief 힘장 원천 하나입니다(월드 공간). 지역 물리 필드 · 방사형 충격이 게시하고(`ForceFieldSubsystem`) 입자 · 천이 읽는다.
 * @details 세기 · 흐름은 깊이(0 = 가장자리, 1 = 중심) 0 · 0.5 · 1 의 값(x · y · z)이고 그 사이는 직선이다 — 데이터의 식(`6 * zoneDepth01`)은 GPU 가 풀 수 없어 게시할 때 찍는다.
 *        shortcut: 상자는 월드 축에 맞춘다(볼륨 회전을 보지 않는다). 회전한 상자 지역이 입자를 밀어야 하면 축 둘을 더한다.
 */
struct VFXForceField
{
    VFXModuleVector _center;
    uint            _direction;   // SW_VFX_FIELD_DIRECTION_*
    VFXModuleVector _halfExtents; // 구 · 원기둥의 반지름은 x, 원기둥의 반 높이는 y
    uint            _shape;       // SW_VFX_FIELD_SHAPE_*
    VFXModuleVector _axis;        // Uniform 의 방향(단위)
    float           _drag;        // 흐름과의 속도 차를 줄이는 비율(1/s)
    VFXModuleVector _strength;    // 가속(m/s2)
    float           _gravityScale;
    VFXModuleVector _flow; // 흐름 속도(m/s)
    float           _padding;
};

/** @brief 입자 하나의 렌더 입력입니다(C++ 는 Engine/Rendering/VFX/GPUParticle.h 가 `sw::GPUParticle` 로 꺼낸다). 시뮬레이션이 쓰고 그리기 · 정렬 · 메시 인스턴스 쓰기가 읽는다. */
struct GPUParticle
{
    float4 _positionSize; // xyz = 시뮬레이션 공간 위치(VFXSimulationSpace, 그리기의 행렬이 월드로 옮긴다), w = 크기(월드 변 길이, 그 행렬의 배율이 곱해진다)
    float4 _color;        // 선형 RGBA
    float4 _rotationLife; // x = 회전(라디안), y = 수명 비율(0 = 갓 태어남, 1 = 사라짐), zw = 비어 있음
    float4 _velocity;     // xyz = 시뮬레이션 공간 속도(m/s, 속도 늘임 정렬이 읽는다), w = 비어 있음
};

/** @brief 입자 하나의 시뮬레이션 상태입니다(vfx_simulate.hlsl). C++ 는 원소 크기만 쓴다(VFXGPUSimulation 의 상태 버퍼). */
struct VFXParticleState
{
    float4 _positionAge;      // xyz 시뮬레이션 공간 위치, w 나이(초)
    float4 _velocityLifetime; // xyz 속도, w 수명(초)
    uint4  _particleIndex;    // xy 입자 번호(64 비트, x 가 아래), z 다중 그룹의 생존 표시, w 인스턴스 칸(빈 칸 스택에서 꺼냈다)
    float4 _rotation;         // x 태어날 때의 각, y 각속도(그릴 때의 각은 x + y × 나이), zw 비어 있음
};

/** @brief 방출기 하나의 그리기 기록입니다(particle.hlsl 의 g_SwParticleDraws). C++ VFXParticleRenderer 가 방출기마다 한 칸 채운다. */
struct ParticleDrawData
{
    uint  _particleFirst;    // 이 방출기 렌더 입력의 첫 원소(방출기들이 한 버퍼를 나눠 쓴다)
    uint  _particleCount;    // 이 방출기 렌더 입력의 원소 수. 범위 밖 입자를 막는다(loadParticle)
    uint  _subImageColumns;  // 플립북 열 수(1 = 플립북 없음)
    uint  _subImageRows;     // 플립북 행 수
    float _velocityStretch;  // 속도 늘임(초): 늘어나는 길이 = 속력 × 이 값
    float _softFadeDistance; // 소프트 파티클 거리(m). 0 이면 끈다
    uint  _subImageBlend;    // 1 이면 다음 프레임과 섞는다
    float _advancedSeconds;  // 이번 프레임에 시뮬레이션이 나아간 시간(초). 화면 속도의 지난 위치 = 지금 위치 - 속도 × 이 값
};

SW_SHADER_SHARED_END

#endif // SW_ENGINE_VFX_SIMULATE_H
