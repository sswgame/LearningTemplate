/**
 * binding_slots.h — 셰이더 바인딩 계약의 **유일한 정본**.
 *
 * 이 파일은 순수 전처리기 정의만 담는다(#define 정수 + 주석). 그래서 HLSL 과 C++ 가 **같은 파일을
 * include** 한다 — C++ 쪽은 Source/Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h 가 이 파일을 include 해
 * 같은 값을 constexpr 로 노출하고, 4개 백엔드(DX11/DX12/Vulkan/GL)는 그 상수로만 바인딩한다.
 * ShaderBindingValidator::validate 가 쿠킹된 바이너리의 리플렉션을 이 표와 대조한다.
 *
 * 규칙: 이 파일에는 #define 과 주석만 둔다 (C++ 컴파일러가 그대로 읽는다). 산술식·함수형 매크로 금지. 값은 숫자 리터럴(정수 · `u` · `f` 접미)만.
 *
 * 번호 지도 (그래픽스 셰이더, space0 — 절 번호는 이 파일의 1~10 절):
 *   b0 PassCB · b1 MaterialCB(픽스처) · b2 루트 상수 에뮬(DX11/GL) · b3 ViewCB · b4 FrameCB | b0 space2 루트 상수(DX12 · Vulkan 푸시 상수) — 1 절
 *   t0 · t1 비어 있음 · t2 물 잔물결 상태(에뮬 물 픽셀) · t3 입자 순서(입자 그리기) · t4 인스턴스 · t5 머티리얼 데이터 · t6 가시 인스턴스 ID · t7 모프 정점 · t8 라이트 ·
 *   t9 배치 테이블 · t10 VAT · t11 패스 전용(캔버스 사각형 · 입자 · 그림자 타일 표) · t12 라이트 그리드 · t13 라이트 프로브 | t14 빈 자리(띠 안) | t15 G버퍼 머티리얼(에뮬) |
 *   t16..t31 머티리얼 텍스처(에뮬 — DX11 · GL 만, 띠 밖) — 2 절
 *   컴퓨트는 따로: b0 · t0..t3 읽기 버퍼 · u0..u3 쓰기 버퍼(셰이더 소유) · u4..u6 RW 텍스처(에뮬) · u7 셰이더 메시지 링(그래픽스 단계도 같은 u7, DX11 11_1 장치의 그래픽스 단계만 u8) — 3 절
 *   s0..s6 정적 샘플러 · s7 그림자 비교(DX12 · Vulkan) | DX11 은 s0..s3 엔진 슬롯 결합 샘플러 + s9..s15 정적 세트 — 4 절
 *   t0 space1 / u0 space1 bindless 텍스처 배열(DX12), Vulkan 은 set 1 binding 0..3 — 5 절
 *   그 밖: Vulkan set 0 시프트(6) · GL SSBO · 이미지 유닛(7) · 라이트 타입(8) · 패스 플래그(9) · 버퍼 배치 상수(10) · 볼륨 안개(11) · 패스별 입력 행 · 식 상수(12).
 *   에뮬 슬롯(엔진 텍스처 t32.. · 머티리얼 t16..t31)이 bindless 를 어떻게 흉내 내는지는 binding.hlsli 0 절(bindless 입문).
 *
 * 모델 (언리얼 GPUScene 식): 셰이더 선언은 네 백엔드에서 **같다** — register(b#/t#/u#) 하나로 쓰고, 백엔드는
 * 그 번호를 각자의 방식으로 건다. 드로우마다 바뀌는 데이터는 바인딩을 갈아 끼우지 않고 **큰 버퍼에서 인덱스로 읽는다**
 * (인스턴스 g_SwInstances[t4], 머티리얼 g_SwMaterials[t5]) — 그래서 드로우 사이에 바뀌는 바인딩이 없고 슬롯 번호는
 * 리플렉션이 준다. 텍스처만 백엔드가 갈린다: DX12/Vulkan 은 무제한 배열(g_SwBindlessTexture2D[]), DX11/GL 은 고정 슬롯.
 *
 *   레지스터 → 백엔드 바인딩 자리
 *   ┌────────────────────┬──────────────┬─────────────────────┬─────────────────────┬──────────────────┐
 *   │ 논리 리소스        │ HLSL         │ DX12                │ Vulkan (set 0)      │ OpenGL           │
 *   ├────────────────────┼──────────────┼─────────────────────┼─────────────────────┼──────────────────┤
 *   │ PassCB / 컴퓨트 CB │ b0           │ 루트 CBV            │ UBO  binding 0      │ UBO 0            │
 *   │ MaterialCB (픽스처)│ b1           │ 루트 CBV            │ UBO  binding 1      │ UBO 1            │
 *   │ ViewCB · FrameCB   │ b3 · b4      │ 루트 CBV            │ UBO  binding 3 · 4  │ UBO 3 · 4        │
 *   │ 엔진 텍스처 칸     │ t32..(에뮬)  │ (없음)              │ (없음)              │ 텍스처 유닛 32.. │
 *   │ 인스턴스 구조버퍼  │ t4           │ t 테이블            │ SSBO binding 16+4   │ SSBO 4           │
 *   │ 머티리얼 데이터    │ t5           │ t 테이블            │ SSBO binding 16+5   │ SSBO 5           │
 *   │ 머티리얼 텍스처    │ t16..t31(에뮬)│ (없음)             │ (없음)              │ 텍스처 유닛 16..31│
 *   │ 컴퓨트 읽기 버퍼   │ t0..t3       │ t 테이블            │ SSBO binding 16+#   │ SSBO #           │
 *   │ 컴퓨트 쓰기 버퍼   │ u0..u3 · u7  │ u 테이블            │ SSBO binding 32+#   │ SSBO 16+#        │
 *   │ bindless 텍스처    │ t0 space1    │ 테이블 (힙 전체)    │ set 1 binding 0     │ (없음)           │
 *   │ 정적 샘플러        │ s0           │ 정적 샘플러         │ set 1 binding 1     │ (결합 샘플러)    │  DX11: s9..s15 샘플러 상태(머티리얼 텍스처도 이것으로 읽는다)
 *   │ 루트 상수          │ b0 space2    │ 32비트 루트 상수    │ 푸시 상수           │ (UBO 에뮬)       │
 *   └────────────────────┴──────────────┴─────────────────────┴─────────────────────┴──────────────────┘
 *   - DX12: b# 는 루트 CBV(GPU 주소), t#/u# 슬롯은 디스크립터 테이블(오프라인 힙의 뷰를 드로우 직전 온라인 블록에 복사 — 언리얼
 *     FD3D12DescriptorCache), 텍스처 배열은 힙 시작을 가리키는 테이블. 루트 예산은 5*2 + 3*1 + 16 = 29/64 dword (ShaderBindingSlots.h dx12).
 *   - Vulkan: set 0 은 "슬롯 세트" — 레지스터 종류별 시프트(DXC -fvk-b/t/u-shift)로 binding 이 정해진다. 드로우/디스패치
 *     직전에 바인딩 상태가 바뀌었으면 세트를 새로 할당해 쓴다(언리얼 Vulkan RHI 와 같은 방식). set 1 은 텍스처 배열.
 *   - OpenGL: DescriptorSet 을 무시하고 binding 만 본다 — b# 가 곧 UBO #, t# 가 곧 텍스처 유닛/SSBO #, u# 는 SSBO 16+#.
 *   - DX11(SM5.0): space 를 모르고 리소스 배열 동적 인덱싱이 없다 — 텍스처는 고정 슬롯이다.
 *   - 머티리얼 텍스처 칸은 16 개다(언리얼 머티리얼 샘플러 한도와 같다). 네 백엔드가 같은 수를 받는다: DX12 · Vulkan 은 bindless 라
 *     칸이 머티리얼 데이터의 인덱스일 뿐이고, DX11 · GL 은 t16..t31 고정 슬롯이다. 그 슬롯은 Vulkan t 밴드(t0..t15) 전체의 **뒤**라, SRV 띠가
 *     밴드 끝까지 자라도 머티리얼 슬롯은 움직이지 않는다(라이트 그리드 t12 를 넣으며 띠와 머티리얼 슬롯을 갈랐다).
 *     DX11 은 샘플러 슬롯이 16 개뿐이라 머티리얼 슬롯에 샘플러를 짝으로 두지 않고 정적 세트의 머티리얼 샘플러(s9 + 0)로 읽는다.
 *     GL 은 텍스처 유닛 16..31 의 결합 샘플러라 프래그먼트 텍스처 유닛이 32 개 이상이어야 한다(디바이스 초기화가 확인한다 — 데스크톱 드라이버는 32).
 */

#ifndef SW_ENGINE_BINDING_SLOTS_H
#define SW_ENGINE_BINDING_SLOTS_H

// ------------------------------------------------------------------------------
// 1) 상수버퍼 (b#, space0)
// ------------------------------------------------------------------------------
// 엔진 상수 버퍼는 갱신 빈도로 셋이다(언리얼 View 유니폼 버퍼 · 패스 유니폼 버퍼, 유니티 SRP UnityPerFrame · UnityPerCamera 와 같은 나눔).
//   FrameCB b4: 프레임마다 한 번 올린다(키 라이트 · 하늘 · 안개 · 전역 머티리얼 값). 모든 뷰 · 패스가 같은 슬롯을 건다.
//   ViewCB  b3: 뷰마다 한 번 올린다(뷰-투영 · 지터 · 방향광 캐스케이드 · 카메라 후처리). 그 뷰의 패스가 같은 슬롯을 건다.
//   PassCB  b0: 패스마다 올린다(패스 플래그 · 엔진 텍스처 번호 · 구조 버퍼 수 · 풀스크린 패스 칸). 드로우마다 바뀌는 값은 루트 상수 · 인스턴스 버퍼에 있다.
// 칸이 어느 버퍼에 드는지는 목록 engine_constants.h 가 정한다. 셰이더의 버퍼 몸통(binding.hlsli 1 절)과 C++ 열거 · 표(shaderslot::kArrEngineConstant)가 그 목록에서 나온다.
#define SW_SLOT_PASS_CB     0
#define SW_SLOT_MATERIAL_CB 1
#define SW_SLOT_VIEW_CB     3
#define SW_SLOT_FRAME_CB    4
#define SW_SLOT_COMPUTE_CB  0
#define SW_CB_SLOT_COUNT    5 // b0..b4. b2 는 DX11/GL 루트 상수 에뮬 자리(SW_SLOT_ROOT_CB_EMULATION). 한도: D3D11 14 · GLES 3.0 단계당 12 · Vulkan 동적 UBO 8 · WebGPU 단계당 12

// 루트/푸시 상수 — DX12 b0 space2 (32비트 루트 상수), Vulkan 푸시 상수, DX11/GL 은 UBO 에뮬. setComputeRootConstants 전용.
#define SW_SLOT_ROOT_CB  0
#define SW_SPACE_ROOT_CB 2
// 32 dword = Vulkan maxPushConstantsSize 최솟값 128 B(Godot 가 그리기마다 128 B 푸시 상수를 쓰는 자리). 그리기마다 바뀌는 행렬 · 첫 원소를 여기 싣는다(binding.hlsli 2 절).
// 그리기 표(프레임당 버퍼 + 루트 색인 하나)는 웹의 단계당 저장 버퍼 8 이 이미 차 있어 고르지 않았다. DX12 루트 시그니처는 10 + 3 + 32 = 45 dword 로 64 안이다.
#define SW_ROOT_DWORD_COUNT       32
#define SW_SLOT_ROOT_CB_EMULATION 2 // DX11/GL: 루트 상수를 담는 상수버퍼 슬롯 (SW_DECLARE_ROOT_CONSTANTS)
// ------------------------------------------------------------------------------
// 2) SRV (t#, space0). t4..t13 — 인스턴스·머티리얼 데이터·씬 표들·패스 전용 버퍼·라이트 그리드(네 백엔드의 띠). t0 · t1 은 비어 있고 t2 물 잔물결 상태 · t3 입자 순서는 띠 밖의 낱개다
//    (예전 에뮬 엔진 텍스처 공유 칸 — 띠를 내리면 DX12 테이블 · Vulkan 범위 · GL SSBO 번호가 함께 움직여 따로 한다).
//    띠는 Vulkan t 밴드(t0..t15)까지 자랄 수 있다. t16..t31 — 머티리얼 텍스처(에뮬, DX11 · GL 만). 밴드 뒤라 DX12 테이블 · Vulkan t 밴드에 들지 않는다.
// ------------------------------------------------------------------------------

// 엔진 텍스처 역할의 첫 칸(에뮬 — DX11 · GL · WebGPU). 역할마다의 칸은 목록 engine_texture_roles.h 하나가 정한다(이 파일은 함수형 매크로를 두지 않아 목록이 따로 있다).
// HLSL 레지스터는 DX11 t32..(SRV 128 칸 — t 띠 · 머티리얼 칸 위), GL 텍스처 유닛은 레지스터 번호 그대로 32..(머티리얼 16..31 과 같은 규칙 —
// 유닛 번호는 결합 유닛 수 안이면 되고 프래그먼트 한도 32 는 한 셰이더가 실제로 쓰는 유닛 수에 걸린다).
// DX11 은 샘플러 슬롯이 16 개뿐이라 짝이 없고 셰이더가 정적 세트의 엔진 텍스처 샘플러로 읽는다. GL 은 엔진이 그 유닛에 엔진 텍스처 샘플러를 건다.
#define SW_SLOT_ENGINE_TEXTURE0 32

// 아래 띠의 칸에 엔진이 거는 구조 버퍼(이름 · 칸 · 원소 크기 · PassCB 번호 칸)는 목록 engine_structured_buffers.h 하나가 정한다. 여기는 칸 번호만 둔다.
// GPUScene 인스턴스 구조버퍼 (per-instance world/material). 네 백엔드 공통.
#define SW_SLOT_INSTANCE_SRV 4

// GPUScene 머티리얼 데이터 구조버퍼 (StructuredBuffer<MaterialData> g_SwMaterials) — 인스턴스의 materialIndex 로 읽는다.
// 머티리얼 셰이더 타입마다 버퍼 하나(원소 = 그 셰이더의 머티리얼 구조체). 네 백엔드 공통.
#define SW_SLOT_MATERIAL_BUFFER 5

// GPU 컬링이 만든 **가시 인스턴스 ID 목록** (StructuredBuffer<uint> g_SwVisibleInstanceIDs).
// 정점 셰이더가 g_SwVisibleInstanceIDs[인스턴스 슬롯] 으로 자기 인스턴스 번호를 찾는다(슬롯은 입력 어셈블러가 주는 SW_INSTANCESLOT —
// 간접 인자의 startInstance + 서수) — 언리얼 FInstanceCullingContext 의 InstanceIDBuffer 와 같은 자리. 안 걸려 있으면(kInvalidIndex)
// 슬롯이 곧 인스턴스 번호다(컬링 없음 경로).
#define SW_SLOT_VISIBLE_INSTANCE_SRV 6

// GPU 가 변형한 정점 (StructuredBuffer<float4> g_SwMorphVertices — 정점당 float4 셋). 정점 셰이더가
// g_SwMorphVertices[(배치.morphVertexBase + 로컬 정점 번호) * 2] 로 **입력 스트림 대신** 위치를 읽는다 —
// 언리얼 GPU Skin Cache 가 컴퓨트 결과를 정점 스트림으로 물리는 자리와 같은 목적이고, 방법만
// 정점 풀링이다(이 엔진은 인스턴스·머티리얼·가시 목록이 이미 전부 구조버퍼라 그 결이 맞고,
// DX11 의 "구조버퍼는 정점 버퍼가 될 수 없다" 제약과 DX12 의 UPLOAD 힙 제약을 아예 비켜 간다).
// 안 걸려 있으면(kInvalidIndex) 입력 스트림을 그대로 쓴다.
#define SW_SLOT_MORPH_VERTEX_SRV 7

// 씬의 라이트 목록 (StructuredBuffer<LightData> g_SwLights). 방향광·점광이 한 버퍼에 섞여 들어가고,
// 포워드와 디퍼드가 **같은 버퍼를 같은 루프로** 읽는다 — 조명 식이 두 벌이면 둘은 반드시 갈라진다.
// 인스턴스·머티리얼과 같은 이유로 상수버퍼가 아니라 구조버퍼다: 개수가 씬마다 다르고, 패스당 한 번
// 걸면 드로우 사이에 바인딩이 바뀌지 않는다(이 엔진의 규약). 언리얼의 라이트 데이터 버퍼와 같은 자리.
#define SW_SLOT_LIGHT_SRV 8

// 씬 배치 표 (StructuredBuffer<BatchData> g_SwBatches). 배치마다 인스턴스 시작·모프 풀 시작·정점 풀 시작.
// 정점 셰이더가 **자기 배치 번호**로 읽는다 — DX12 는 커맨드 시그니처가 루트 상수로 주입, Vulkan·GL 은 DrawIndex 내장
// 변수 + 그룹 첫 번호, DX11 은 배치마다 루트 상수. 배치마다 바뀌는 값이 전부 이 표에 있으므로 같은 PSO·머티리얼의
// 배치들을 멀티 드로우 하나로 낼 수 있다(언리얼 GPUScene 의 프리미티브/인스턴스 데이터 버퍼와 같은 자리).
// 컬링 컴퓨트도 같은 버퍼를 t1 로 읽는다 — gpu_cull.hlsl 의 GPUBatchInfo 와 레이아웃이 같다.
#define SW_SLOT_BATCH_SRV 9

// 정점 애니메이션(VAT) 표 (StructuredBuffer<float4> g_SwVertexAnimation). 먼 군중의 메시마다 머리 원소 + 프레임 × 정점.
// 정점 셰이더가 배치 표의 vertexAnimationBase 와 인스턴스의 시각 오프셋으로 읽는다(binding.hlsli InstanceData::loadAnimatedVertex).
#define SW_SLOT_VERTEX_ANIMATION_SRV 10

// 패스 전용 구조버퍼 — 한 그리기가 자기 원소를 (루트 상수의 시작 + SV_InstanceID) 번째로 읽고 SV_VertexID 로 모서리를 만든다(동적 정점 버퍼 없음).
// 패스마다 거는 것이 다르다: 캔버스 패스는 사각형(StructuredBuffer<CanvasQuad> g_SwCanvasQuads, canvas.hlsl),
// 투명 패스의 입자 그리기는 입자(StructuredBuffer<GPUParticle> g_SwParticles, particle.hlsl), 그림자 패스는 타일 표(StructuredBuffer<ShadowTileView> g_SwShadowTiles,
// binding.hlsli — 인스턴스의 컬링 슬롯으로 원소를 고른다). 셋은 같은 패스에서 겹치지 않는다.
#define SW_SLOT_PASS_SRV 11

// 입자 순서 목록 (StructuredBuffer<uint> g_SwParticleOrder, particle.hlsl) — 정렬 모드가 있는 방출기가 (루트 상수의 구간 + SV_InstanceID) 번째 칸에서 입자 번호를 읽는다.
// 비어 있던 t0..t3 의 칸 하나다(네 백엔드의 t 띠 · DX12 테이블 · Vulkan 범위 안이라 띠를 옮기지 않는다). 투명 패스의 입자 그리기만 건다.
#define SW_SLOT_PARTICLE_ORDER_SRV 3

// 지금 뷰의 라이트 그리드 (StructuredBuffer<uint> g_SwLightGrid) — 클러스터드 라이팅의 빛 목록(배치는 10 절 SW_LIGHT_GRID_*).
// 뷰마다 그리드 하나가 이 버퍼에 이어 붙고, PassCB g_SwLightGridBase 가 지금 뷰의 첫 단어다. 만드는 쪽은 둘이다 — CPU(LightGrid, 동적 버퍼)와
// GPU 컴퓨트(light_grid.hlsl, 기본 힙 UAV). 셰이더는 어느 쪽이 만들었는지 모른다(lighting.hlsli LightGrid::loadWord 하나만 읽는다).
#define SW_SLOT_LIGHT_GRID_SRV 12

// 라이트 프로브의 SH9 (StructuredBuffer<float4> g_SwLightProbes) — 프로브 하나가 float4 SW_LIGHT_PROBE_FLOAT4_COUNT 개(C++ SH9Color::makeGPUElement 배치).
// 볼륨은 라이트 목록(g_SwLights)의 SW_LIGHT_TYPE_PROBE_VOLUME 원소이고 그 원소가 이 버퍼의 첫 프로브를 가리킨다. 읽는 함수는 lighting.hlsli LightProbe::load 하나다.
#define SW_SLOT_LIGHT_PROBE_SRV 13

// 스킨 칸 → 결과 시작 표 (StructuredBuffer<uint4> g_SwSkinResultOffsets) — 칸(유닛 · 군중 묶음마다 게임 스레드가 준 오래 가는 번호, 인스턴스의 _skinSlot)마다
// 모프 풀(g_SwMorphVertices) 안 그 스킨 결과의 이번 · 지난 프레임 첫 원소(C++ GPUSkinResultOffset). 풀에 못 든 칸은 kInvalidIndex 다. 읽는 함수는 binding.hlsli MorphPool::loadSkinResultOffset 하나다.
#define SW_SLOT_SKIN_RESULT_OFFSET_SRV 14

// 인스턴스마다의 지난 월드 행렬 (StructuredBuffer<InstancePreviousWorld> g_SwPreviousInstanceWorlds) — 인스턴스 번호 순서(g_SwInstances 와 같은 번호). 렌더 쪽 움직임 기록(GPUInstanceMotionHistory)이 쓴다.
// 기록이 없는 칸은 모두 0(_44 가 0)이고 정점 셰이더가 이번 행렬로 읽는다. 읽는 함수는 binding.hlsli InstanceData::loadPreviousWorld 하나다.
#define SW_SLOT_PREVIOUS_INSTANCE_WORLD_SRV 15

#define SW_SRV_SLOT_COUNT 16 // t0..t15 — DX12 t 테이블 크기 = Vulkan set 0 의 t 밴드 폭(16). 더 늘리려면 밴드를 넓혀야 한다(머티리얼 슬롯은 밴드 뒤라 밀리지 않는다)

// 머티리얼 텍스처 고정 슬롯 t16..t31(16 칸). DX11/GL 은 bindless 가 없어 머티리얼이 준 전역 인덱스를 풀 수 없으므로
// 엔진이 텍스처를 이 슬롯에 걸고 머티리얼 데이터에는 **서수(0..N-1)** 를 넣는다. DX12/Vulkan 은 전역 인덱스라 이 슬롯을 선언하지 않는다.
// 첫 칸은 Vulkan t 밴드 폭(SW_VK_SLOT_RANGE_SIZE)과 같다 — SRV 띠가 밴드 끝까지 자라도 겹치지 않는다(ShaderBindingSlots.h 가 확인한다).
// 레지스터는 리터럴이어야 해서(register( SW_CONCAT( t, slot ) )) 칸마다 번호를 적는다 — 연속인지는 ShaderBindingSlots.h 가 확인한다.
#define SW_SLOT_MATERIAL_TEXTURE0      16
#define SW_SLOT_MATERIAL_TEXTURE1      17
#define SW_SLOT_MATERIAL_TEXTURE2      18
#define SW_SLOT_MATERIAL_TEXTURE3      19
#define SW_SLOT_MATERIAL_TEXTURE4      20
#define SW_SLOT_MATERIAL_TEXTURE5      21
#define SW_SLOT_MATERIAL_TEXTURE6      22
#define SW_SLOT_MATERIAL_TEXTURE7      23
#define SW_SLOT_MATERIAL_TEXTURE8      24
#define SW_SLOT_MATERIAL_TEXTURE9      25
#define SW_SLOT_MATERIAL_TEXTURE10     26
#define SW_SLOT_MATERIAL_TEXTURE11     27
#define SW_SLOT_MATERIAL_TEXTURE12     28
#define SW_SLOT_MATERIAL_TEXTURE13     29
#define SW_SLOT_MATERIAL_TEXTURE14     30
#define SW_SLOT_MATERIAL_TEXTURE15     31
#define SW_MATERIAL_TEXTURE_SLOT_COUNT 16
// 머티리얼 데이터의 텍스처 번호에 얹는 표지. 켜지면 그 텍스처는 표시 신호를 담은 렌더 타깃(월드 UI Canvas 대상 · 위젯 컴포넌트)이라 샘플한 뒤 sRGB 를 푼다.
// 번호(bindless 번호 · 에뮬 칸 서수)는 이 비트 아래에 든다. 배열 칸 수(아래 5)가 2^30 보다 작아 Bindless::textureSlot 의 마스크가 비트를 지운다.
// C++ 는 Texture2D::isSampledLinear 로 정하고(ShaderBindingSlots.h kMaterialTextureDisplaySignalBit), 셰이더는 MaterialTexture 가 푼다(binding_texture.hlsli).
#define SW_MATERIAL_TEXTURE_DISPLAY_SIGNAL_BIT 0x40000000u

// 캔버스(UI) 배치 하나가 쓰는 텍스처 수 — 머티리얼 텍스처 슬롯의 앞 넷을 빌려 쓴다(에뮬 백엔드). 루트 상수 블록(SW_ROOT_DWORD_COUNT) 안에 들어야 해서
// 머티리얼 칸 수와 따로 둔다(canvas.hlsl 의 SwRootConstants: 시작 · 텍스처 넷 · 대상 너비 · 높이 · 색각 보정).
#define SW_CANVAS_TEXTURE_COUNT 4

// ------------------------------------------------------------------------------
// 3) 컴퓨트 — CB 는 b0, 읽기 버퍼 t0..t3, 쓰기 슬롯 u0..u7 (space0)
// ------------------------------------------------------------------------------
#define SW_COMPUTE_SRV_SLOT_COUNT 4
#define SW_COMPUTE_UAV_SLOT_COUNT 8

// 쓰기 슬롯은 셋으로 나뉜다 — u0..u3 은 컴퓨트 셰이더가 제 버퍼로 쓰고(셰이더 소유, 최대 4 개 — vfx_simulate 가 4 개를 다 쓴다), u4..u6 은 RW 텍스처, u7 은 어느 셰이더든 같은 번호로 쓰는
// 셰이더 메시지 링(gpu_message.hlsli — SW_GPU_PRINT_TEXT · SW_GPU_LOG · SW_GPU_ASSERT)이다. 그래서 메시지를 가진 컴퓨트도 쓰기 버퍼를 4 개까지 가질 수 있고 슬롯이 겹치지 않는다.
// 겹침은 ShaderBindingSlots.h 의 static_assert 와 ShaderBindingValidator(쿠킹된 바이너리의 u7 을 g_GPUMessageRW 만 쓰는지)가 본다. 여덟 칸은 기능 수준 11_0 의 UAV 한도다(DX11 은 단계마다, DX12 Tier 1 은 모든 단계를 합쳐).
// 그래픽스 단계도 모두 같은 u7 을 쓴다 — DX12 · Vulkan 은 u 테이블 · 슬롯 세트가 모든 단계에 보이고, GL 은 SSBO 번호가 단계를 가리지 않는다. DX11 은 OM 에 건 UAV 를 정점 ~ 픽셀 단계가 함께 보고 u 번호가
// 렌더 타깃 칸과 같은 자리(UAVStartSlot >= 렌더 타깃 수)다. 기능 수준 11_1 장치는 UAV 가 64 칸이라 그래픽스 단계의 링만 렌더 타깃 여덟 칸 바로 뒤 u8 에 두고(셰이더 define
// SW_GPU_MESSAGES_BEHIND_TARGETS), 11_0 장치는 여덟 칸뿐이라 u7 에 남아 렌더 타깃 일곱 장까지 걸린다. 다른 백엔드까지 u8 로 옮기지 않는 까닭은 위의 DX12 Tier 1 한도다.
// 출처: https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-omsetrendertargetsandunorderedaccessviews ·
//   https://learn.microsoft.com/en-us/windows/win32/direct3d11/direct3d-11-1-features (UAV 를 모든 단계에서 쓰기) ·
//   https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ns-d3d11-d3d11_feature_data_d3d11_options ("64 UAV bind slots instead of 8") ·
//   https://learn.microsoft.com/en-us/windows/win32/direct3d12/hardware-support (Tier 1 의 UAV 수)
// SRV t 띠(t4..t15)는 꽉 차 있어 메시지 링은 t 가 아니라 u 다.
#define SW_COMPUTE_SHADER_UAV_SLOT_COUNT       4
#define SW_SLOT_GPU_MESSAGE_UAV                7
#define SW_SLOT_GPU_MESSAGE_UAV_BEHIND_TARGETS 8

// 컴퓨트 RW 텍스처 — DX11/GL 은 고정 슬롯 u4..u6(g_SwRWSlot#), DX12/Vulkan 은 무제한 배열(g_SwBindlessRWTexture2D, 아래 5)을
// 인덱스로 고른다. 셰이더는 Bindless::storeRwTexture2D( index, texelPosition, value ) 로만 쓴다 — 에뮬 백엔드에서 index 는 슬롯 서수(0..2). 서수 0 만 쓰이고 있다(깊이 히스토리).
#define SW_SLOT_COMPUTE_TEXTURE_UAV0      4
#define SW_SLOT_COMPUTE_TEXTURE_UAV1      5
#define SW_SLOT_COMPUTE_TEXTURE_UAV2      6
#define SW_COMPUTE_TEXTURE_UAV_SLOT_COUNT 3

// ------------------------------------------------------------------------------
// 4) 정적 샘플러 (s#, space0)
// ------------------------------------------------------------------------------
//    DX12: 루트 시그니처 정적 샘플러 s0..s7. Vulkan: set 1 binding SW_VK_SAMPLER_BINDING 의 immutable sampler 배열(0..6) +
//    binding SW_VK_SHADOW_SAMPLER_BINDING 의 비교 샘플러. 셰이더는 g_SwSamplers[SW_SAMPLER_*] / g_SwSamplerShadowCmp 로 쓴다.
//    비교 샘플러는 HLSL 타입이 달라(SamplerComparisonState) 배열에 못 들어가므로 마지막 번호다.
#define SW_STATIC_SAMPLER_COUNT       8
#define SW_STATIC_SAMPLER_ARRAY_COUNT 7 // g_SwSamplers[0..6] — 비교 샘플러 제외

#define SW_SAMPLER_LINEAR_WRAP   0
#define SW_SAMPLER_LINEAR_CLAMP  1
#define SW_SAMPLER_POINT_WRAP    2
#define SW_SAMPLER_POINT_CLAMP   3
#define SW_SAMPLER_LINEAR_MIRROR 4
#define SW_SAMPLER_ANISO_WRAP    5
#define SW_SAMPLER_POINT_BORDER  6
#define SW_SAMPLER_SHADOW_CMP    7

// 슬롯 종류마다 읽는 샘플러(위 SW_SAMPLER_* 번호) — 네 백엔드가 같은 값을 쓴다. 네이티브 bindless(DX12/Vulkan)는 셰이더가 이 번호로
// 고르고, 슬롯 결합 샘플러(DX11/GL)는 엔진이 그 슬롯에 같은 샘플러를 건다.
//   엔진 텍스처 칸 (풀스크린 입력 · G버퍼 · 깊이 · 그림자 맵): 선형 · 클램프(1) — 화면 가장자리의 탭이 반대편을 읽지 않는다.
//   머티리얼 텍스처 t16..t31: 선형 · 랩(0). DX11 은 슬롯에 걸지 않고 셰이더가 정적 세트의 이 번호로 읽는다(샘플러 슬롯이 16 개뿐이다).
#define SW_ENGINE_TEXTURE_SAMPLER   1
#define SW_MATERIAL_TEXTURE_SAMPLER 0

// DX11(SM5.0) 정적 샘플러 세트 자리 s9..s15 — 엔진 슬롯 결합 샘플러(s0..s3, t# 와 같은 번호)와 겹치지 않는다. 엔진이 디바이스
// 초기화 때 한 번 걸어 두고 셰이더는 Bindless::sampleIndexWith 의 samplerID 로 고른다(SM5.0 은 샘플러 배열 동적 인덱싱이 없어 리터럴 분기).
// 언리얼 D3D11 RHI 는 슬롯마다 엔진이 고른 샘플러를 걸 뿐 셰이더가 고르는 세트가 없다 — 여기서는 DX12/Vulkan 과 같은
// SW_SAMPLER_* 를 DX11 도 존중하게 한 것이다. GL 은 결합 샘플러뿐(ARB_gl_spirv 는 분리 샘플러를 못 쓴다)이라 세트가 없다.
#define SW_DX11_STATIC_SAMPLER0        9
#define SW_DX11_STATIC_SAMPLER1        10
#define SW_DX11_STATIC_SAMPLER2        11
#define SW_DX11_STATIC_SAMPLER3        12
#define SW_DX11_STATIC_SAMPLER4        13
#define SW_DX11_STATIC_SAMPLER5        14
#define SW_DX11_STATIC_SAMPLER6        15
#define SW_DX11_MAX_SAMPLER_SLOT_COUNT 16 // D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT

// ------------------------------------------------------------------------------
// 5) 네이티브 bindless 텍스처 배열 (DX12/Vulkan) — 슬롯 리소스와 다른 자리에 둔다.
//    DX12: Texture2D g_SwBindlessTexture2D[] : register(t0, space1) 와 RWTexture2D g_SwBindlessRWTexture2D[] : register(u0, space1)
//          — 루트 시그니처의 유일한 테이블(범위 둘, 둘 다 힙 시작에서 무제한).
//    Vulkan: set 1 binding 0 (COMBINED_IMAGE_SAMPLER[]), binding 1 = immutable sampler 배열, binding 2 = 비교 샘플러,
//            binding 3 = STORAGE_IMAGE[] (RW 텍스처).
// ------------------------------------------------------------------------------
#define SW_SPACE_BINDLESS_TEXTURE    1
#define SW_VK_TEXTURE_SET            1
#define SW_VK_TEXTURE_BINDING        0
#define SW_VK_SAMPLER_BINDING        1
#define SW_VK_SHADOW_SAMPLER_BINDING 2
#define SW_VK_RW_TEXTURE_BINDING     3
// 배열의 칸 수 — 모두 2 의 거듭제곱이다. 셰이더는 첨자를 (칸 수 - 1) 로 마스크해 늘 배열 안을 가리킨다(binding.hlsli Bindless::textureSlot).
// DX12 는 셰이더 가시 힙 하나(CBV · SRV · UAV 공용)라 텍스처 · RW 텍스처가 같은 칸 수를 쓴다.
#define SW_DX12_DESCRIPTOR_HEAP_SIZE       524288
#define SW_VK_BINDLESS_TEXTURE_COUNT       4096
#define SW_VK_BINDLESS_STORAGE_IMAGE_COUNT 1024

// ------------------------------------------------------------------------------
// 6) Vulkan 슬롯 세트(set 0) — binding = 레지스터 종류별 시프트 + 번호. DXC 에 -fvk-b-shift/-fvk-t-shift/-fvk-u-shift 로
//    넘기고(ShaderCompiler.cpp), 파이프라인 레이아웃(VulkanRHIDeviceDescriptor.cpp)이 같은 번호에 바인딩을 만든다.
//    b0..b15 → 0..15 (UBO), t0..t15 → 16..31 (SSBO), u0..u15 → 32..47 (SSBO).
// ------------------------------------------------------------------------------
#define SW_VK_B_SHIFT            0
#define SW_VK_T_SHIFT            16
#define SW_VK_U_SHIFT            32
#define SW_VK_SLOT_RANGE_SIZE    16
#define SW_VK_SLOT_BINDING_COUNT 48

// ------------------------------------------------------------------------------
// 7) OpenGL SSBO 번호 — t# 는 binding #, u# 는 binding SW_GL_UAV_BINDING0 + # (DXC -fvk-u-shift 가 이 값이다).
//    둘을 나누지 않으면 gpu_cull 의 g_Instances(t0) 와 g_IndirectArgs(u0) 가 같은 SSBO 자리를 다툰다.
// ------------------------------------------------------------------------------
#define SW_GL_UAV_BINDING0 16
// OpenGL 이미지 유닛 — 컴퓨트 RW 텍스처 u4..u6 → 이미지 유닛 0..2 (SSBO 와 다른 이름공간, common.hlsli 가 명시 binding 으로 적는다).
#define SW_GL_IMAGE_UNIT0 0
#define SW_GL_IMAGE_UNIT1 1
#define SW_GL_IMAGE_UNIT2 2

// ------------------------------------------------------------------------------
// 8) 라이트 타입 — g_SwLights 원소의 `directionType.w` 에 들어가는 값.
//    슬롯 번호는 아니지만 **C++ 와 셰이더가 같아야 하는 숫자**라 정본을 여기 둔다(이 파일이 양쪽에서 include 된다).
//    값을 두 군데 두면 언젠가 갈라진다 — 그때 증상은 "빛 하나가 조용히 엉뚱하게 계산된다" 다.
//    종류마다 받는 처리(조명 고리 · 점 근사 · 프로브 · 안개 · 그림자 …)는 C++ 표 LightTypeTable(GPULight.h) 하나가 정하고 셰이더는 그 마스크 SW_LIGHT_TYPE_*_MASK 를 받는다.
// ------------------------------------------------------------------------------
#define SW_LIGHT_TYPE_DIRECTIONAL 0
#define SW_LIGHT_TYPE_POINT       1
#define SW_LIGHT_TYPE_SPOT        2
// 2D 빛 — 빛 받는 스프라이트(sprite_2d_lit.hlsl)만 읽는다. 3D 조명 식(Lighting::shadeLights)은 건너뛴다.
#define SW_LIGHT_TYPE_POINT2D    3 // 점 · 스폿(원뿔) 2D 빛 — 안 · 바깥 반경, 감쇠 지수, 노멀 맵 높이
#define SW_LIGHT_TYPE_GLOBAL2D   4 // 전역 2D 빛 — 빛 받는 스프라이트의 바탕 밝기
#define SW_LIGHT_TYPE_FREEFORM2D 5 // 자유 모양 2D 빛 — 다각형 안은 1, 밖은 감쇠 거리까지 줄어든다. 변은 바로 뒤의 FREEFORM2D_EDGE 원소들이다
// 사각형 면광원(언리얼 Rect Light). 조명 식이 LTC 로 적분한다(lighting.hlsli LightData::evaluateRectLight). 그림자는 아직 없다(_params.x 는 늘 0).
// 원소: positionRadius = (사각형 중심 xyz, 경계 구 반경 = 감쇠 반경 + 반 대각선) · colorIntensity = (색 rgb, 세기) · directionType = (빛이 나가는 면 노멀 xyz, 이 타입) ·
//       params = (0, 반 높이 m, 양면이면 1, LTC 표의 첫 원소 — 프로브 버퍼 t13, 없으면 -1) · extra = (너비 축 × 반 너비 m 의 xyz, 확장 원소 번호). 높이 축은 cross( 노멀, 너비 축 )이다.
//       반 너비는 extra.xyz 의 길이다. extra.w 를 3D 빛 모두의 확장 원소 번호로 쓰려고 축과 길이를 한 벡터에 싣는다.
#define SW_LIGHT_TYPE_RECT  6
#define SW_LIGHT_TYPE_COUNT 7
// 빛이 아니라 3D 빛 하나의 확장 원소(빛별 옵션: 조명 채널 · 쿠키 · IES 프로필). 옵션을 쓴 3D 빛 원소 바로 뒤에 하나 붙고, 그 빛의 extra.w 가 이 원소의 번호다(0 이면 확장 없음).
// 받는 종류는 처리 마스크 SW_LIGHT_TYPE_EXTENSION_MASK(C++ LightTypeTable 의 Extension)가 정한다. 옵션이 없는 빛은 원소를 붙이지 않아 조명 고리가 읽는 양이 그대로다.
// 원소: positionRadius = (조명 채널 비트(2^24 안의 정수 실수), IES 프로필의 첫 원소(프로브 버퍼 t13, 없으면 SW_LIGHT_NO_PROFILE), 0, 0) ·
//       colorIntensity = (빛의 로컬 +Z(빛 축) xyz, 0) · directionType = (빛의 로컬 +X xyz(쿠키 +U, IES 수평각 0°. 빛 축과 직각인 단위 벡터), 이 타입) · params = 예약(0) ·
//       extra = (0, 0, 0, 쿠키 아틀라스 칸, 없으면 SW_LIGHT_NO_COOKIE_CELL).
//       쿠키 칸을 2D 빛과 같은 extra.w 에 두어 쿠키 아틀라스(C++ LightCookieAtlas::assignCells)가 원소 종류를 묻지 않고 칸을 적는다. 색온도는 C++ 이 빛 색에 곱해 넣으므로 칸이 없다.
//       점광 쿠키는 빛 로컬 방향을 옥타헤드럴로 접어(Octahedral::encode) 칸 하나에서 읽는다. 큐브 여섯 칸보다 아틀라스 칸과 모바일 대역폭이 적다(유니티 HDRP 도 점광 쿠키를 옥타헤드럴로 아틀라스에 담는다).
// 언리얼은 빛마다 묶은 몇 칸(FLightShaderParameters)에 IES · 채널을 싣고, 유니티 URP 는 빛 번호로 읽는 별도 배열(_AdditionalLightsLayerMasks 등)을 둔다.
// 여기는 원소 크기(80 바이트)를 늘리지 않고 옵션을 쓴 빛만 원소 하나를 더 낸다. 옵션 없는 빛이 대부분이라 대역폭이 늘지 않는다.
#define SW_LIGHT_TYPE_EXTENSION 11
#define SW_LIGHT_NO_PROFILE     -1
// 조명 채널(언리얼 Lighting Channels · 유니티 HDRP Light Layers · Godot light cull_mask)은 12 절의 SW_LIGHTING_CHANNEL_* 비트다. 빛과 받는 쪽의 비트가 겹치면 비춘다.
// 확장 원소가 없는 빛은 채널 0 이다.
// LTC 표(면광원) — 지각 거칠기 × sqrt(1 - N·V) 가 SW_LTC_TABLE_SIZE² 칸이고, 칸 하나가 float4 SW_LTC_FLOAT4_PER_CELL 개다(C++ LTCTable.h 머리 주석).
// 프로브 버퍼(t13)에 반사 프로브 텍셀처럼 붙는다. 엔진 텍스처 칸을 늘리지 않으려는 것이다(웹 포워드는 단계 텍스처 한도 16 에 거의 찼다).
#define SW_LTC_TABLE_SIZE      64u
#define SW_LTC_FLOAT4_PER_CELL 2u
// IES 광도 표(C++ IESProfile::bakeTable). 수직각(0° = 빛 축 ~ 180°, 양 끝 포함) SW_LIGHT_PROFILE_VERTICAL_COUNT 칸 × 수평각(0° ~ 360°, 끝 뺌) SW_LIGHT_PROFILE_HORIZONTAL_COUNT 칸이고
// 값은 가장 큰 광도로 나눈 0 ~ 1 이다. float4 하나에 수직 칸 넷을 담고 수평 줄 차례로 놓는다. LTC 표처럼 프로브 버퍼(t13)에 붙는다(언리얼은 IES 를 텍스처로 굽는다).
#define SW_LIGHT_PROFILE_VERTICAL_COUNT   32u
#define SW_LIGHT_PROFILE_HORIZONTAL_COUNT 16u
// 빛이 아니라 자유 모양 2D 빛의 변 하나(그 빛 원소 바로 뒤에 extra.z 개가 붙는다). 등록부의 빛 종류가 아니라 COUNT 밖이다.
#define SW_LIGHT_TYPE_FREEFORM2D_EDGE 12
// 자유 모양 2D 빛 하나의 변 수 상한 — 셰이더 루프의 끝이다. C++ FreeformLight2DComponent::setPoints 가 넘는 다각형을 받지 않는다.
#define SW_LIGHT2D_MAX_FREEFORM_EDGES 64
// 2D 빛의 섞는 방식(extra.y) — 유니티 Light 2D 의 Blend Style 자리. 더하기 · 빼기를 모두 더한 뒤 곱하기를 곱하므로 빛의 순서와 무관하다.
#define SW_LIGHT2D_BLEND_ADDITIVE    0
#define SW_LIGHT2D_BLEND_MULTIPLY    1
#define SW_LIGHT2D_BLEND_SUBTRACTIVE 2
// 빛 쿠키 아틀라스(2D · 3D 빛 공용, 패스 역할 텍스처 `LightCookieAtlas`, PassCB g_LightCookieAtlasIndex). 한 변 SW_LIGHT_COOKIE_ATLAS_SIZE 텍셀, 한 줄에 SW_LIGHT_COOKIE_CELLS_PER_ROW 칸.
// 2D 빛은 빛 원소, 3D 빛은 확장 원소의 extra.w 가 칸 번호이고 SW_LIGHT_NO_COOKIE_CELL 이면 쿠키가 없다. C++ LightCookieAtlas 가 칸을 나눠 그린다.
#define SW_LIGHT_COOKIE_ATLAS_SIZE    1024
#define SW_LIGHT_COOKIE_CELLS_PER_ROW 4
#define SW_LIGHT_NO_COOKIE_CELL       -1
// 부드러운 2D 그림자의 표본 수 — 빛 원천(반경 = extra.x)을 가로지르는 점마다 가림막을 한 번 더 본다.
#define SW_LIGHT2D_SOFT_SHADOW_SAMPLES 5
// 빛이 아니라 2D 그림자 가림막 토막 하나(빛 목록 뒤에 붙는다). 등록부의 빛 종류가 아니라 COUNT 밖이다.
#define SW_LIGHT_TYPE_SHADOW2D 15
// 빛이 아니라 라이트 프로브 볼륨 하나. 3D 라이트 뒤, 2D 그림자 토막 앞에 붙고 라이트 그리드가 경계 구로 클러스터에 넣는다.
// 원소: positionRadius = (상자 중심 xyz, 상자 대각선 반) · colorIntensity = (첫 프로브 위치 xyz, 0) · directionType = (축마다 간격 xyz, 이 타입) ·
//       params = (축마다 프로브 수 xyz, g_SwLightProbes 의 첫 프로브 번호) · extra = (가시성 모먼트의 첫 원소 번호, 모먼트가 있으면 1 · 없으면 0, 0, 0)
//       — 수와 번호는 정확한 정수 실수(2^24 안)다. 모먼트는 실시간 볼륨만 있다(갱신 컴퓨트 probe_update.hlsl 이 쓴다. 베이크는 0 — 체비쇼프 가시성 없이 뒷면 가중만 본다).
#define SW_LIGHT_TYPE_PROBE_VOLUME 14
// 프로브 하나의 g_SwLightProbes 원소 수(SH9 RGB 를 조도 / π 로 접은 float4 일곱 개).
#define SW_LIGHT_PROBE_FLOAT4_COUNT 7u
// 프로브 가시성(DDGI 의 거리 모먼트 — 빛샘 막기) — 프로브마다 옥타헤드럴 한 변 SW_PROBE_VISIBILITY_RESOLUTION 텍셀, 텍셀 하나가 (평균 거리, 거리²의 평균) float2,
// float4 하나에 텍셀 둘(xy 가 짝수 텍셀, zw 가 홀수 텍셀)이라 프로브 하나가 SW_PROBE_VISIBILITY_FLOAT4_COUNT 원소다. 텍셀 순서는 행 → 열, 방향은 반사 프로브와 같은 접기
// (probe_visibility.hlsli ProbeVisibility::encodeDirection). 거리²의 평균이 0 인 텍셀은 아직 광선이 닿지 않은 것이라 보이는 것으로 친다.
// 볼륨의 모먼트 묶음은 g_SwLightProbes 안 SH9 원소 뒤에 붙고 그 첫 원소가 볼륨 원소의 extra.x 다(C++ LightProbeElementBuilder::appendRealtimeVolume).
#define SW_PROBE_VISIBILITY_RESOLUTION   8u
#define SW_PROBE_VISIBILITY_FLOAT4_COUNT 32u
// 실시간 프로브 갱신에서 광선이 닿은 면을 비추는 라이트의 상한(라이트 목록 앞에서부터 — probe_update.hlsl computeDirectLight, C++ RealtimeProbeUpdater::makeInputRows).
#define SW_PROBE_MAX_DIRECT_LIGHTS 8u
// 빛이 아니라 반사 프로브 하나. 프로브 볼륨처럼 경계 구로 그리드에 들고, 옥타헤드럴 텍셀(선형 RGB, 텍셀 하나가 float4 하나)은
// g_SwLightProbes(t13)에 SH9 원소와 함께 이어 붙는다 — 텍스처 슬롯을 쓰지 않아 네 백엔드가 같은 길로 읽는다. 읽는 함수는 lighting.hlsli LightData::sampleReflectionProbe 하나다.
// 원소: positionRadius = (상자 중심 xyz, 상자 대각선 반) · colorIntensity = (상자 반 크기 xyz, 경계에서 섞는 폭 m) · directionType = (찍은 위치 xyz, 이 타입) ·
//       params = (옥타헤드럴 한 변 텍셀 수, 거칠기 단계 수, g_SwLightProbes 의 첫 원소 번호, 0) — 수와 번호는 정확한 정수 실수(2^24 안)다.
//       텍셀 순서는 단계 → 행 → 열(단계 l 의 (x, y) 는 첫 원소 + (l × 변 + y) × 변 + x). 단계 l 의 거칠기는 l / (단계 수 − 1) 이다.
#define SW_LIGHT_TYPE_REFLECTION_PROBE 13
// 스카이 라이트(하늘을 거칠기 단계마다 거른 환경광 — C++ SkyLightData)는 라이트 원소가 아니다: 씬에 하나이고 위치가 없어 FrameCB g_SkyLight 가 자리를 싣는다
// (언리얼 · 유니티도 뷰 유니폼이다 — 라이트 루프를 돌지 않는 셰이더(물 · 툰)도 읽는다). 원소는 같은 g_SwLightProbes(t13)에 붙는다:
//       g_SkyLight = (옥타헤드럴 한 변 텍셀 수, 거칠기 단계 수 — 0 이면 스카이 라이트 없음, 첫 원소 번호, 0).
//       첫 원소부터 텍셀(반사 프로브와 같은 차례 · 같은 거칠기 식). 확산 SH9 원소 SW_LIGHT_PROBE_FLOAT4_COUNT 개는 버퍼가 아니라 FrameCB g_SkyLightAmbient0..6 이다.
//       읽는 함수는 lighting.hlsli SkyLight 하나다. 쓰는 쪽은 C++ LightProbeElementBuilder::appendSkyLight 이고, 단계 1 부터의 텍셀은 reflection_filter.hlsl 이 채운다(뒤에 붙은 원본 밉 사슬을 거른다 — 실시간 반사 프로브도 같다).
// 라이트 그리드가 경계 구로 클러스터에 넣는 타입의 비트(1 << 타입) — 점광 1 · 스폿 2 · 면광원 6 · 반사 프로브 13 · 프로브 볼륨 14. 생산자 둘(C++ LightGrid · light_grid.hlsl)이
// 이 하나를 본다(타입을 더할 때 두 곳을 고치지 않는다). 값이 위 타입과 맞는지는 ShaderBindingSlots.h 가 확인한다.
#define SW_LIGHT_GRID_LOCAL_TYPE_MASK 0x6046u

// 한 프레임에 GPU 로 보내는 라이트 수 상한(2D 그림자 토막 포함). 넘으면 엔진이 잘라 보내고 경고한다 —
// 셰이더 루프가 이 수를 넘게 도는 일은 없다(g_SwLightCount 가 이 값으로 클램프된다).
#define SW_MAX_FRAME_LIGHT 1024

// ------------------------------------------------------------------------------
// 9) 패스 플래그 — PassCB 의 `g_Flags` 비트. 뷰마다 다른 값이라(다중 뷰: CCTV 는 후처리를 끈다) 셰이더 퍼뮤테이션이 아니라 상수로 싣는다.
//    C++(FrameRenderer::updateEngineConstants)와 셰이더가 같은 비트를 본다.
// ------------------------------------------------------------------------------
#define SW_PASS_FLAG_NATIVE_BINDLESS 1  // 네이티브 bindless(DX12 · Vulkan) — 텍스처 배열을 인덱스로 읽는다
#define SW_PASS_FLAG_SKIP_POST       2  // 이 뷰는 후처리를 끈다 — post_chain 이 블룸 · 외곽선 · 톤맵을 건너뛰고 원본을 낸다
#define SW_PASS_FLAG_SKIP_TONEMAP    4  // 이 뷰는 표면 값을 보인다(보기 모드 Normals · Depth · Overdraw) — 톤맵 패스가 색을 바꾸지 않는다
#define SW_PASS_FLAG_POINT_UPSCALE   8  // 이 뷰는 정수 업스케일(픽셀 퍼펙트)이다 — Present 블릿이 원본을 점 샘플로 읽어 픽셀을 섞지 않는다
#define SW_PASS_FLAG_OUTPUT_SPACE    16 // 이 패스는 출력 해상도 공간(시간 업스케일 뒤)에 그린다 — PassTexture::getPassRectSize 가 출력 공간 크기를 고른다(패스마다 C++ 가 타깃의 공간으로 정한다)
#define SW_PASS_FLAG_FXAA            32 // 이 뷰는 FXAA 를 건다(RenderFrameSettings::resolveAntiAliasing). SW_POST_FXAA 퍼뮤테이션을 켠 Present · 톤맵만 읽는다
#define SW_PASS_FLAG_SURFACE_FOG     64 // 이 패스의 반투명 표면이 제 거리로 안개를 입는다(sky/scene_fog.hlsli) — 안개 패스가 도는 뷰의 반투명 색 패스에 C++ 가 켠다

// 방향광의 가상 그림자 페이지를 읽는 데 드는 단계 텍스처 한도(없으면 한도 없음). 켜면 캐스케이드가 움직이는 메시만 그리므로 조명을 읽는 셰이더 모두가 풀을 읽어야 한다 —
// 변형마다 자리를 재어 빼면 그 변형에서 정적 그림자가 사라진다. 셰이더(common.hlsli)와 C++(FrameVirtualShadow::isSupported)가 이 값 하나로 백엔드를 가른다.
#define SW_VIRTUAL_SHADOW_MIN_STAGE_TEXTURES 32

// 그림자 필터 — ViewCB `g_ShadowFilter.x` 의 값(C++ ShadowFilterMode 와 같다). 둘째 둘은 그림자 모멘트 패스가 도는 파이프라인의 방향광만이고, 그 밖의 그림자는 PCF 로 읽는다.
#define SW_SHADOW_FILTER_PCF         0
#define SW_SHADOW_FILTER_PCSS        1
#define SW_SHADOW_FILTER_EXPONENTIAL 2
#define SW_SHADOW_FILTER_VARIANCE    3

// ------------------------------------------------------------------------------
// 10) 버퍼 배치 · 식 상수 — 슬롯 번호는 아니지만 C++ 와 셰이더가 같아야 하는 수. 정본은 여기 하나다(이 파일이 양쪽에서 include 된다).
//     숫자 리터럴만 둔다(정수 · `u` 접미) — C++ 컴파일러도 읽는다.
// ------------------------------------------------------------------------------
// 모프 결과 · 레스트 버퍼 — 정점 하나 = float4 셋([3i] 위치, [3i+1] 노멀, [3i+2] 탄젠트 xyz · w 바이탄젠트 부호). 스킨 원본 레스트 버퍼 안의 차이 구간(인스턴스 줄의 차이 시작부터)은 모프 차이 하나 = float4 셋
// ([0] 위치 차이 + w 에 타깃 번호, [1] 노멀 차이, [2] 비어 있음 — 탄젠트 차이는 없고 컴퓨트가 변형된 노멀에 다시 직교화한다). 구조체가 아니라 평면 배열인 이유는 binding.hlsli 의 g_SwMorphVertices 주석(GL 이 멤버를 옆 원소에서 읽는다).
#define SW_MORPH_FLOAT4_PER_VERTEX 3u
// 동적 메시(천)의 원천 위치 구간(g_DynamicPositions, float4 배열) = [머리 넷: 원천 → 메시 공간 행렬의 열 0..2, x = 위치 수][위치마다 하나, xyz]. 식은 dynamic_position_math.hlsli.
#define SW_DYNAMIC_POSITION_HEADER_FLOAT4 4u
// 변형 결과 버퍼(g_SwMorphVertices · 컴퓨트의 g_MorphVerticesRW, uint 배열) — 정점 하나 = 단어 다섯([0..2] 위치 float 비트, [3] 노멀 · [4] 탄젠트 옥타헤드럴 snorm16 둘 — octahedral.hlsli).
// 탄젠트 부호는 레스트(입력 스트림) 값이라 싣지 않는다. C++ GPUDeformResult 와 같은 배치다.
#define SW_MORPH_RESULT_WORDS_PER_VERTEX 5u
// 스킨 가중치 버퍼 — 원본 정점 하나 = float4 셋([3i] 가중치 넷, [3i+1] 원본 스켈레톤 본 번호 넷, [3i+2] 모프 차이 구간(시작 · 수)).
#define SW_SKIN_FLOAT4_PER_VERTEX 3u
// 스킨 포즈 버퍼(CPU 가 올린다) — 본 하나 = float4 셋, 모델 공간 4x4 행렬의 0 · 1 · 2 열. 스킨 원본의 역 바인드도 같은 배치로 레스트 버퍼의 차이 구간 앞에 있다.
// 스킨 팔레트 버퍼(skin_palette.hlsl 이 쓴다, 배치가 포즈 버퍼와 같다) — 본 하나 = float4 셋. 선형이면 행벡터 규약 4x4 행렬의 0 · 1 · 2 열(위치 = dot( float4( p, 1 ), 열 )), 듀얼 쿼터니언이면 실수부 · 허수부 · 스케일(xyz).
// 두 버퍼 모두 본 행 뒤에 인스턴스마다 프레임 값이 float 로 이어진다 — [0] 스키닝 방식(SW_SKIN_METHOD_*), [1..] 모프 가중치(타깃 순서).
#define SW_SKIN_FLOAT4_PER_BONE        3u
#define SW_SKIN_FRAME_HEADER_FLOATS    1u
#define SW_SKIN_METHOD_LINEAR          0
#define SW_SKIN_METHOD_DUAL_QUATERNION 1
// 스킨 인스턴스 표 — 인스턴스 하나 = uint4 셋([3i] 결과 시작 · 가중치 구간 시작 · 정점 수 · 팔레트 시작, [3i+1] 프레임 값 시작 · 타깃 수 · 레스트 구간 시작 · 차이 구간 시작, [3i+2] 역 바인드 시작(레스트 버퍼의 원소) · 채움).
#define SW_SKIN_UINT4_PER_INSTANCE 3u
// 표의 줄 뒤에 묶음 → 인스턴스 표가 붙는다(uint 배열, uint4 에 넷씩). 낱말 g = 결과 정점 g * SW_SKIN_VERTICES_PER_GROUP 이 속한 줄 번호.
#define SW_SKIN_VERTICES_PER_GROUP 64u
// 정점 애니메이션(VAT) 표(g_SwVertexAnimation, 32 비트 단어 배열) — 메시마다 머리 단어 10 개([0] 프레임 수 · [1] 프레임율(float 비트) · [2] 정점 수 · [3] 반복 ·
// [4..6] 위치 경계 중심 · [7..9] 반 크기, 모두 float 비트) 뒤에 원소가 프레임 우선 순서로 이어진다. 원소 하나 = 단어 둘(위치 snorm16 x3 + 옥타헤드럴 법선 snorm8 x2).
// 굽는 쪽(MeshVertexAnimation · GPUVertexAnimationPool)과 읽는 쪽(binding.hlsli)이 같아야 한다.
#define SW_VERTEX_ANIMATION_HEADER_WORDS      10u
#define SW_VERTEX_ANIMATION_WORDS_PER_ELEMENT 2u
// 거스트너 파도 칸 수. 부력 · 수면 질의(WaterWaveMath)가 CPU 에서 같은 식(gerstner.hlsli 공유 헤더)을 다시 계산한다.
#define SW_GERSTNER_WAVE_COUNT 4
// 방향광 캐스케이드 상한 — PassCB 의 g_ShadowCascade0..3 넷이다. 그림자 아틀라스의 네 사분면에 하나씩 든다(DirectionalShadowProjection).
#define SW_SHADOW_CASCADE_MAX 4u
// 점광 · 스폿 그림자 타일 하나가 라이트 버퍼에서 차지하는 원소 수 — [0] 아틀라스 자리를 접은 뷰-투영(행 넷), [1] 칸 사각형 · 바이어스.
// 타일 원소는 g_SwLights 의 빛 뒤(g_SwLightCount 부터)에 붙고, 빛 원소의 `params.w` 가 첫 타일의 상대 번호다. 점광은 면 여섯(+X −X +Y −Y +Z −Z 순)이다.
#define SW_SHADOW_TILE_ELEMENT_COUNT 2u
#define SW_POINT_SHADOW_FACE_COUNT   6u
// 마스크 볼륨(C++ MaskVolumeComponent, 읽는 함수는 mask_volume.hlsli MaskVolume::isMasked) — 볼륨 안에서 고른 효과(채널)를 끈다. 원소는 g_SwLights 의 그림자 타일 뒤에 붙고
// PassCB g_SwMaskVolumeFirst 부터 g_SwMaskVolumeCount 개다. t 띠가 꽉 차 있어 슬롯을 더하지 않고, 이미 픽셀 단계에 걸린 라이트 버퍼의 꼬리를 쓴다.
// 원소: positionRadius · colorIntensity · params = 월드 위치를 단위 모양(상자 [-1,1]³ · 단위 구)으로 옮기는 행 셋(unit.i = dot( 행 i, float4( 위치, 1 ) ), 무한 모양은 0 행) ·
//       directionType = 0 · extra = (모양 SW_MASK_SHAPE_*, 채널 비트(정확한 정수 실수), 0, 0).
#define SW_MASK_SHAPE_BOX              0
#define SW_MASK_SHAPE_SPHERE           1
#define SW_MASK_CHANNEL_WATER_SURFACE  1u
#define SW_MASK_CHANNEL_UNDERWATER     2u
#define SW_MASK_CHANNEL_PRECIPITATION  4u
#define SW_MASK_CHANNEL_PLACEMENT      8u
#define SW_MASK_CHANNEL_VOLUMETRIC_FOG 16u
#define SW_MASK_CHANNEL_DECAL          32u
// 한 프레임에 싣는 마스크 볼륨 상한 — 효과의 픽셀이 이만큼까지 돈다. 넘친 볼륨은 C++ 수집이 빼고 경고한다.
#define SW_MAX_FRAME_MASK_VOLUME 64u
// 라이트 그리드(클러스터드 라이팅, lighting.hlsli LightCursor::begin · C++ LightGrid · 컴퓨트 light_grid.hlsl) — 32 비트 단어의 배열이다(g_SwLightGrid, t12).
// 그리드는 뷰마다 하나씩 그 버퍼에 이어 붙고, PassCB g_SwLightGridBase 가 지금 뷰의 첫 단어다.
// 배치: 헤더 단어 16 개 → 클러스터마다 단어 두 개(목록 안의 시작, 개수) → 라이트 번호 목록(전역 구간이 맨 앞). 클러스터 번호는 (조각 × Y + y) × X + x 다.
#define SW_LIGHT_GRID_HEADER_WORD_COUNT 16u
#define SW_LIGHT_GRID_WORDS_PER_CLUSTER 2u
// 클러스터 칸 수 — 뷰의 NDC 를 X · Y 칸으로, 깊이를 조각으로 나눈다(시작값).
// 컴퓨트 생산자는 클러스터마다의 개수를 그룹 공유 메모리에 두므로 칸 수 × 4 바이트가 그 한도(32KB) 안이어야 한다(ShaderBindingSlots.h 가 확인한다).
#define SW_LIGHT_GRID_DIM_X 16u
#define SW_LIGHT_GRID_DIM_Y 9u
#define SW_LIGHT_GRID_DIM_Z 24u
// GPU 생산자의 뷰 하나에 담는 라이트 번호 목록의 상한(항목 수). 버퍼를 프레임 전에 잡아야 해서(GPU 가 센 수를 CPU 가 모른다) 정한다.
// 넘친 항목은 버린다 — 넘친 클러스터부터 뒤는 개수가 잘린다. CPU 생산자는 상한이 없다(실제 수만큼 잡는다).
#define SW_LIGHT_GRID_GPU_MAX_ENTRY_COUNT 131072u
// GPU 생산자의 스레드 그룹 크기 — 뷰 하나가 그룹 하나다(라이트 상한 SW_MAX_FRAME_LIGHT 를 그룹 하나가 돈다).
#define SW_LIGHT_GRID_GPU_THREAD_COUNT 256u
// 라이트 범위의 여유 — CPU 와 GPU 생산자, 읽는 셰이더의 부동소수 차이로 경계의 픽셀이 이웃 클러스터에 떨어져도 라이트가 빠지지 않게 한다.
// 모서리 클립 w 가 SW_LIGHT_GRID_MIN_CORNER_CLIP_W 보다 작으면 경계 구가 카메라 면을 넘은 것이라 XY 범위를 화면 전체로 둔다.
#define SW_LIGHT_GRID_NDC_PAD           0.001f
#define SW_LIGHT_GRID_SLICE_PAD         0.01f
#define SW_LIGHT_GRID_MIN_CORNER_CLIP_W 0.0001f
// 헤더 단어의 번호. 실수 값은 비트 그대로 담는다(셰이더는 asfloat 로 읽는다).
#define SW_LIGHT_GRID_WORD_DIM_X        0u // NDC x 방향 칸 수
#define SW_LIGHT_GRID_WORD_DIM_Y        1u // NDC y 방향 칸 수
#define SW_LIGHT_GRID_WORD_DIM_Z        2u // 깊이 조각 수
#define SW_LIGHT_GRID_WORD_PERSPECTIVE  3u // 1 = 원근(조각은 클립 w 의 로그), 0 = 직교(조각은 NDC z 의 선형)
#define SW_LIGHT_GRID_WORD_NEAR_DEPTH   4u // 실수 — 원근의 가까운 면 클립 w
#define SW_LIGHT_GRID_WORD_SLICE_SCALE  5u // 실수 — 원근은 조각 수 / log2(먼 면 w / 가까운 면 w), 직교는 조각 수
#define SW_LIGHT_GRID_WORD_GLOBAL_COUNT 6u // 전역 구간(방향광)의 라이트 수
#define SW_LIGHT_GRID_WORD_CLUSTER_BASE 7u // 클러스터 단어의 시작(그리드 첫 단어 기준)
#define SW_LIGHT_GRID_WORD_INDEX_BASE   8u // 라이트 번호 목록의 시작(그리드 첫 단어 기준)
#define SW_LIGHT_GRID_WORD_ENTRY_COUNT  9u // 목록이 담아야 했던 항목 수(전역 구간 포함). GPU 생산자에서 SW_LIGHT_GRID_GPU_MAX_ENTRY_COUNT 를 넘으면 넘친 것이다
// GPU 생산자의 뷰 정보(StructuredBuffer<float4> g_LightGridViews) — 뷰 하나가 float4 여섯 개다.
// [0..3] 뷰-투영 행 넷(행벡터 규약, 셰이더의 g_ViewProj 와 같다) · [4] (가까운 면 w, 조각 배율, 원근 1/직교 0, 0) · [5] asuint (라이트 수, 그리드 첫 단어, 0, 0).
#define SW_LIGHT_GRID_VIEW_FLOAT4_COUNT 6u

// ------------------------------------------------------------------------------
// 11) 볼륨 안개 — 주 시점의 froxel 격자(froxel 패스 volumetric_fog.hlsl 이 쓰고 안개 패스 fog.hlsl 이 읽는다). 화면 칸 X × Y, 시선 거리의 로그 조각 Z 개다.
//     격자는 2D 아틀라스 첨부(가로 X, 세로 Y × Z — 파이프라인 XML 의 FogFroxels · FogVolume 고정 크기)이고 텍셀 (x, 조각 × Y + y) 가 칸 하나다(FogMath::computeAtlasUV).
//     조각 경계 거리는 fog_common.hlsli 가 정의한다(가까운 거리 SW_FOG_VOLUME_NEAR 에서 먼 거리까지).
// ------------------------------------------------------------------------------
#define SW_FOG_VOLUME_DIM_X 80u
#define SW_FOG_VOLUME_DIM_Y 45u
#define SW_FOG_VOLUME_DIM_Z 32u
#define SW_FOG_VOLUME_NEAR  0.3f

// ------------------------------------------------------------------------------
// 12) 패스별 입력 행 · 식 상수 — 컴퓨트 하나와 그 C++ 기록자(또는 같은 값을 읽는 셰이더 둘)가 같아야 하는 수다. 두 쪽에 같은 이름 · 같은 값으로 따로 적던 것을 여기로 모았다
//     (언리얼 ShaderParameterMacros · 유니티 ShaderVariables 의 공유 헤더 자리). 각 파일은 제 이름의 상수를 이 값으로 정의해 쓴다.
// ------------------------------------------------------------------------------
// GPU 컬링 단계(gpu_cull.hlsl g_CullPhase.x · C++ FrameGPUCulling.cpp 의 kCullPhase*) — 한 단계, 2 단계 가림의 앞(가려진 차례를 적는다) · 뒤(적힌 차례만 다시 판정한다).
#define SW_CULL_PHASE_SINGLE 0u
#define SW_CULL_PHASE_EARLY  1u
#define SW_CULL_PHASE_LATE   2u
// 인스턴스 플래그(instance_data.hlsli InstanceData::_instanceFlags · C++ GPUInstance::Flag). 비트 0 은 빈 칸(GPU 가 쓴다), 1..3 은 그 패스에서 보이는 패스 비트,
// 4..7 은 받는 쪽 조명 채널(shading_model_ids.h SW_LIGHTING_CHANNEL_COUNT 개), 8..31 은 렌더 레이어 마스크(24 레이어)다.
// 컬링(gpu_cull.hlsl)은 행의 패스 비트와 행이 고른 비트(카메라 행은 렌더 레이어, 그림자 행은 빛의 조명 채널)를 견주어 맞지 않으면 세지 않는다.
// 렌더 레이어는 카메라 · 캡처가 그릴 것을 고르고 조명 채널은 빛이 비출 것을 고른다. 언리얼(LightingChannels 와 ShowOnly · HiddenPrimitives) · 유니티 HDRP(Light Layers 와 카메라 culling mask)처럼 두 칸을 따로 둔다.
// 기본값은 메인 · 그림자 · 캡처에 보이고 채널 0 · 레이어 0 에 든다. C++ 가 같은 값인지 static_assert 로 본다.
#define SW_INSTANCE_FLAG_EMPTY     0x1u
#define SW_INSTANCE_FLAG_MAIN_PASS 0x2u
#define SW_INSTANCE_FLAG_SHADOW    0x4u
#define SW_INSTANCE_FLAG_CAPTURE   0x8u
#define SW_INSTANCE_FLAG_DEFAULT   0x11Eu
#define SW_INSTANCE_CHANNEL_SHIFT  4u
#define SW_INSTANCE_LAYER_SHIFT    8u
#define SW_INSTANCE_LAYER_COUNT    24u
// 레이어 마스크의 기본값(레이어 0)과 모든 레이어다. 카메라 레이어와 그릴 것의 레이어가 이 비트를 쓴다.
#define SW_INSTANCE_LAYER_DEFAULT_MASK 0x1u
#define SW_INSTANCE_LAYER_ALL_MASK     0xFFFFFFu
// 조명 채널의 기본값(채널 0)과 모든 채널이다(SW_LIGHTING_CHANNEL_COUNT 비트). 빛의 조명 채널과 받는 쪽 채널이 이 비트를 쓴다(lighting.hlsli LightExtension · LightCursor).
#define SW_LIGHTING_CHANNEL_DEFAULT_MASK 0x1u
#define SW_LIGHTING_CHANNEL_ALL_MASK     0xFu
// 인스턴스 강조 방식(instance_data.hlsli InstanceData::_highlight 의 비트 24~26 · C++ InstanceHighlightStyle). C++ 가 값마다 static_assert 로 본다(GPUInstanceHighlight.h).
#define SW_HIGHLIGHT_STYLE_NONE             0u
#define SW_HIGHLIGHT_STYLE_OUTLINE          1u
#define SW_HIGHLIGHT_STYLE_SENSE            2u
#define SW_HIGHLIGHT_STYLE_OCCLUDED_FILL    3u
#define SW_HIGHLIGHT_STYLE_OCCLUDED_OUTLINE 4u
// _highlight 의 방식 · 불투명도 비트 자리(하위 24 비트는 RGB8 색). C++ GPUInstanceHighlight 가 같은 값을 읽는다.
#define SW_HIGHLIGHT_STYLE_SHIFT   24u
#define SW_HIGHLIGHT_STYLE_MASK    7u
#define SW_HIGHLIGHT_OPACITY_SHIFT 27u
#define SW_HIGHLIGHT_OPACITY_MAX   31u
// 카메라 가림(instance_data.hlsli InstanceData::_cameraFade · C++ GPUSceneBuilder 가 MeshComponent::getCameraFade 를 담는다). 아래 16 비트가 버리는 픽셀 비율(unorm16, 0 이면 처리 없음)이고,
// 이 비트가 서면 그 비율을 뷰의 구멍 원(PassCB g_CameraOcclusionHole) 안에서만 쓴다.
#define SW_INSTANCE_CAMERA_FADE_AMOUNT_MASK 0xFFFFu
#define SW_INSTANCE_CAMERA_FADE_HOLE        0x10000u
// 2 단계 가림의 가려진 차례 목록(gpu_cull.hlsl g_OccludedOrders · C++ FrameGPUCulling::_occludedOrders). 머리 넷 뒤에 앞 단계가 가려 빠뜨린 차례를 모은다.
// 머리 0..2 는 뒤 단계 간접 디스패치 인자 {그룹 x, 1, 1}(뒤 단계 되돌리기 커널이 인자 버퍼로 옮긴다), 3 은 목록 길이다.
#define SW_OCCLUDED_ORDERS_COUNT_WORD   3u
#define SW_OCCLUDED_ORDERS_HEADER_UINTS 4u
// GPU 컬링의 차례 보존 압축 블록(gpu_cull.hlsl 머리말 · C++ GPUCullLayout) — 64 칸이 블록 하나이고 흩뿌리기 커널의 그룹 하나다.
#define SW_CULL_COMPACT_BLOCK_SHIFT 6u
// HZB 에서 텍셀 하나가 16 px(2^(3+1))인 밉 — 가림 타일 되읽기가 이 밉의 최대 깊이다(hzb_build.hlsl · C++ HZBLayout::kTileMip).
#define SW_HZB_TILE_MIP 3u
// 자동 노출 휘도 히스토그램의 칸 수(auto_exposure.hlsl · C++ FrameAutoExposure::kHistogramBinCount, 언리얼 히스토그램 64 칸).
#define SW_AUTO_EXPOSURE_HISTOGRAM_BIN_COUNT 64u
// 화면 마커 투영 컴퓨트의 입력 행 배치(canvas_marker.hlsl · C++ CanvasMarkerProjection). 행 0..3 뷰 · 투영, 4 카메라, 5 뷰포트, 6 한계, 8 부터 마커마다 셋.
#define SW_CANVAS_MARKER_ROW_VIEW_PROJECTION 0u
#define SW_CANVAS_MARKER_ROW_CAMERA          4u
#define SW_CANVAS_MARKER_ROW_VIEWPORT        5u
#define SW_CANVAS_MARKER_ROW_LIMITS          6u
#define SW_CANVAS_MARKER_ROW_FIRST_MARKER    8u
#define SW_CANVAS_MARKER_ROW_COUNT           3u
#define SW_CANVAS_MARKER_FLAG_CLAMP          0x1u        // 화면 밖이면 가장자리에 붙인다(CanvasMarkerFlag::Clamp)
#define SW_CANVAS_MARKER_FLAG_ACTIVE         0x80000000u // 마커 비트의 켜짐 비트(CanvasMarkerFlag 위)
// 점유 복셀 칠하기의 일 배치(scene_voxelize.hlsl · C++ SceneVoxelizer) — 일 하나의 행 수, 머리 행의 일 종류, 발광 칸이 없는 격자의 발광 단어 번호(probe_update.hlsl 도 읽는다).
#define SW_VOXEL_JOB_ROW_COUNT    9u
#define SW_VOXEL_JOB_MODE_PAINT   0u
#define SW_VOXEL_JOB_MODE_CLEAR   1u
#define SW_VOXEL_JOB_MODE_RESTORE 2u
#define SW_VOXEL_NO_EMISSION      0xFFFFFFFFu
// 일 하나에서 월드 행렬(되돌리기는 정적 사본 자리)이 시작하는 행과 판정 여유 — 셰이더 둘(scene_voxelize.hlsl · probe_update.hlsl 의 광선)과 CPU 기준 구현(SceneVoxelReference)이 같아야 닫힌 값이 맞는다.
#define SW_VOXEL_JOB_WORLD_ROW    5u
#define SW_VOXEL_PARALLEL_EPSILON 1.0e-8f // 방향 성분 · 외적 길이 제곱이 이보다 작으면 축과 평행으로 본다
#define SW_VOXEL_OVERLAP_SLACK    1.0e-4f // 상자를 살짝 키우는 비율 — 면에 정확히 닿는 삼각형이 이웃 칸에서 빠지지 않게
#define SW_VOXEL_LAYER_SLACK      1.0e-2f // 평면이 지나는 층을 고를 때의 여유(칸 크기 비율)
// 톤맵 · Present 패스의 PassCB g_DisplayOutput 번호 — w 는 보기 모드가 고른 화면 버퍼(C++ RenderViewScreenBuffer, post_grade.hlsli), y 는 톤 곡선(C++ ToneCurve, display_encode.hlsli).
// C++ 열거와 같은 값인지는 값을 쓰는 FrameGraphExecutor.cpp 의 static_assert 가 본다.
#define SW_SCREEN_BUFFER_NONE                  0u
#define SW_SCREEN_BUFFER_AMBIENT_OCCLUSION     1u
#define SW_SCREEN_BUFFER_VELOCITY              2u
#define SW_SCREEN_BUFFER_PRE_TONEMAP_HDR_COLOR 3u
#define SW_SCREEN_BUFFER_EXPOSURE_FALSE_COLOR  4u
#define SW_TONE_CURVE_REINHARD                 0u
#define SW_TONE_CURVE_ACES                     1u
#define SW_TONE_CURVE_AGX                      2u
#define SW_TONE_CURVE_LUT                      3u
// 점유 비트 한 단어(uint)의 칸 수와 단어 번호 시프트(C++ SceneVoxelGrid::kCellsPerWord). 칸 번호의 아래 SHIFT 비트가 단어 안 비트 위치다.
#define SW_VOXEL_CELLS_PER_WORD 32u
#define SW_VOXEL_WORD_SHIFT     5u
// 실시간 프로브 갱신의 입력 행 배치(probe_update.hlsl · C++ RealtimeProbeUpdater) — 머리 행 1 + 하늘 SH 행 7 뒤에 볼륨마다 행 여덟.
#define SW_PROBE_UPDATE_HEADER_ROW_COUNT 8u
#define SW_PROBE_UPDATE_VOLUME_ROW_COUNT 8u
// 거칠기 거르기 일 하나의 float4 수(reflection_filter.hlsl · C++ ReflectionFilterJob) — asuint( 단계 0 의 첫 원소, 한 변, 단계 수, 표본 수 ) · asuint( 원본의 첫 원소, 원본 한 변, 원본 밉 수, 0 ).
#define SW_REFLECTION_FILTER_JOB_FLOAT4_COUNT 2u
// 셰이더끼리 같아야 하는 값 — 하늘(sky.hlsl)과 볼륨 구름(volumetric_clouds.hlsl)의 지평선 구름 사라짐, 모션 블러 두 패스의 흐림 길이 상한(화면 폭 비율),
// 깊이 클리어 값(아무것도 그리지 않은 픽셀 — 모션 블러 · TAA).
#define SW_CLOUD_HORIZON_FADE_START 0.02f
#define SW_CLOUD_HORIZON_FADE_RANGE 0.18f
// 층까지의 거리가 이보다 먼 시선은 먼 구름 맵을 읽는다(volumetric_clouds.hlsl). C++ `CloudFarInputs::make` 는 같은 거리로 바람의 다시 굽기 칸을 정한다.
#define SW_CLOUD_FAR_START_KM 6.0f
#define SW_MOTION_BLUR_MAX_UV 0.05f
#define SW_DEPTH_CLEAR_FAR    1.0f
// 셰이더와 그 CPU 짝(굽기 · 기준 구현 · 같은 판정)이 같은 식을 돌려야 맞는 값이다. 짝은 줄마다 적는다.
// 가림 판정의 클립 w 하한(gpu_cull.hlsl · C++ HZBScreenRect::projectBox) — 이보다 작으면 카메라 뒤 · 눈 가까이로 본다.
#define SW_OCCLUSION_MIN_CLIP_W 1.0e-4f
// LOD 깊이의 클립 w 하한(gpu_cull.hlsl computeViewDepth · C++ LODView) — 이보다 작으면 카메라 뒤로 보고 눈까지의 거리로 잰다.
#define SW_LOD_MIN_CLIP_W 1.0e-5f
// 디퍼드 타일 분류 컴퓨트의 일 종류(deferred_tile_classify.hlsl 루트 상수 `_mode` · C++ LightingPassExecutor.cpp).
#define SW_DEFERRED_TILE_MODE_CLEAR    0u
#define SW_DEFERRED_TILE_MODE_CLASSIFY 1u
// 이음매 정점 탄젠트 w 의 부호화(common.hlsli · C++ MeshVertex). 크기는 (1 + 변 묶음) / 배율이고, 문턱보다 작으면(0 은 아니다) 이음매 정점이다.
#define SW_SEAM_CODE_SCALE        127.0f
#define SW_SEAM_TANGENT_THRESHOLD 0.75f
// 높이 안개 적분(fog_common.hlsli · C++ FogSettings) — exp 인자 상한, 이보다 작은 지수는 테일러 두 항으로 쓴다.
#define SW_FOG_MAX_EXPONENT   60.0f
#define SW_FOG_SMALL_EXPONENT 1.0e-3f
// 표면 거칠기 하한(lighting.hlsli · C++ ReflectionProbeAsset 프리필터). 거칠기 0 의 GGX 는 점 하나라 나눗셈이 터진다(필라멘트 하한).
#define SW_SURFACE_MIN_ROUGHNESS 0.045f
// 머리카락 셰이딩(hair_shading.hlsli · 테스트 TestHairShading)의 F0 와 거칠기 하한.
#define SW_HAIR_F0            0.04652f
#define SW_HAIR_MIN_ROUGHNESS 0.05f
// 임포스터 프레임 바탕축(impostor.hlsl · C++ MeshImpostorBaker) — 오른쪽 축이 이보다 짧으면 방향이 거의 수직이라 +X 로 둔다.
#define SW_IMPOSTOR_VERTICAL_AXIS_EPSILON 1.0e-4f
// 층 굽기 루트 상수(layer_bake.hlsl · C++ TextureLayerBakeConstants) — 격자 범위(크기 [최소, 최대], 회전 [−최대, 최대] 도), 번짐 이동 범위(UV),
// RotationFlags 칸의 배치(비트 18) · 대칭(비트 19) 표지.
#define SW_LAYER_BAKE_MIN_SCALE    0.01f
#define SW_LAYER_BAKE_MAX_SCALE    4.0f
#define SW_LAYER_BAKE_MAX_ROTATION 180.0f
#define SW_LAYER_BAKE_SMEAR_RANGE  0.25f
#define SW_LAYER_BAKE_FLAG_PLACED  0x40000u
#define SW_LAYER_BAKE_FLAG_MIRROR  0x80000u
// 층 섞기 번호(skin_layer_composite.hlsli kSkinLayerBlend* · C++ TextureLayerBakeLayer::_blend).
#define SW_LAYER_BAKE_BLEND_NORMAL   0u
#define SW_LAYER_BAKE_BLEND_MULTIPLY 1u
#define SW_LAYER_BAKE_BLEND_OVERLAY  2u
// 렌즈 플레어 가림 판정의 깊이 여유(lens_flare.hlsl · C++ LensFlareSpriteBuffer).
#define SW_LENS_FLARE_DEPTH_BIAS 1.0e-4f
// 렌즈 플레어 원소 모양(lens_flare.hlsl kLensFlareShape* · C++ LensFlareShape).
#define SW_LENS_FLARE_SHAPE_GLOW   0u
#define SW_LENS_FLARE_SHAPE_DISC   1u
#define SW_LENS_FLARE_SHAPE_RING   2u
#define SW_LENS_FLARE_SHAPE_STREAK 3u
#define SW_LENS_FLARE_SHAPE_IMAGE  4u
// 데칼이 덮는 G버퍼 칸 비트(decal.hlsl kDecalChannel* · C++ DecalChannels).
#define SW_DECAL_CHANNEL_ALBEDO   1u
#define SW_DECAL_CHANNEL_NORMAL   2u
#define SW_DECAL_CHANNEL_MATERIAL 4u
// 데칼 상자 한 번의 정점 수 — 면 여섯 × 삼각형 둘 × 정점 셋(decal.hlsl kDecalBoxCorner · C++ DecalPassExecutor.cpp).
#define SW_DECAL_BOX_VERTEX_COUNT 36
// 연막 가장자리(volumetric_fog.hlsl · C++ SmokeCloudComponent, SmokeHole) — 타원체 가장자리가 옅어지는 폭, 구멍 가장자리 폭(반경에 대한 비율). 시야 판정이 화면과 같은 식을 돈다.
#define SW_SMOKE_EDGE_SOFTNESS 0.25f
#define SW_SMOKE_HOLE_SOFTNESS 0.5f
// 캔버스 사각형 종류와 플래그 비트(canvas.hlsl kCanvasQuad* · kCanvasFlag* · C++ CanvasQuadType · CanvasQuadFlag).
#define SW_CANVAS_QUAD_RECT                0u
#define SW_CANVAS_QUAD_IMAGE               1u
#define SW_CANVAS_QUAD_GLYPH               2u
#define SW_CANVAS_QUAD_SHADOW              3u
#define SW_CANVAS_FLAG_ROUNDED_CLIP        1u
#define SW_CANVAS_FLAG_MULTI_CHANNEL_GLYPH 2u
// 머티리얼 변위 테셀레이션(material_displacement.hlsli · C++ MaterialDisplacement) — 인수 상한, 뷰 깊이 하한, UV 넓이 하한, 무게중심 무게 하한.
#define SW_DISPLACEMENT_MAX_TESS_FACTOR        64.0f
#define SW_DISPLACEMENT_MIN_VIEW_DEPTH         0.05f
#define SW_DISPLACEMENT_MIN_UV_AREA            1.0e-12f
#define SW_DISPLACEMENT_MIN_BARYCENTRIC_WEIGHT 1.0e-8f
// 3 축 투영 무게(material_functions.hlsli · C++ MaterialProjection) — 축 성분 하한과 날카로움 하한.
#define SW_TRIPLANAR_MIN_AXIS      1.0e-5f
#define SW_TRIPLANAR_MIN_SHARPNESS 1.0f
// 입자 그리기의 플래그 루트 상수(particle.hlsl · C++ VFXParticleRenderer) — 더하기 · 띠 비트, 빌보드 정렬 두 비트의 시작과 마스크, 순서 구간의 시작 비트.
#define SW_PARTICLE_FLAG_ADDITIVE   1u
#define SW_PARTICLE_FLAG_RIBBON     2u
#define SW_PARTICLE_ALIGNMENT_SHIFT 2u
#define SW_PARTICLE_ALIGNMENT_MASK  3u
#define SW_PARTICLE_ORDER_SHIFT     4u
// 빌보드 정렬 값(particle.hlsl kParticleAlignment* · C++ VFXSpriteAlignment).
#define SW_PARTICLE_ALIGNMENT_FACE_CAMERA      0u
#define SW_PARTICLE_ALIGNMENT_VELOCITY_STRETCH 1u
#define SW_PARTICLE_ALIGNMENT_HORIZONTAL       2u
// 워크그룹 하나가 그룹 공유 메모리에서 바이토닉 정렬하는 원소 수와 스레드 수(절반 — 스레드 하나가 비교 · 교환 한 쌍).
// instance_sort.hlsl · vfx_particle_sort.hlsl 이 bitonic_sort.hlsli 의 SW_SORT_* 로 넘기고, C++ kGPUSortMaxElements · VFXEmitterDef::kMaxGPUSortedParticles 가 같은 값을 받는다.
// numthreads 와 groupshared 배열 크기에 들어가 접미 없는 정수다.
#define SW_GPU_SORT_GROUP_ELEMENTS 512
#define SW_GPU_SORT_GROUP_THREADS  256
// 다단 정렬의 단계 종류(instance_sort.hlsl SW_SORT_MULTI_PASS 의 루트 상수 `_stage` · C++ GPUSortStepType).
#define SW_SORT_STAGE_BLOCK    0u
#define SW_SORT_STAGE_FLIP     1u
#define SW_SORT_STAGE_DISTANCE 2u
#define SW_SORT_STAGE_MERGE    3u
#define SW_SORT_STAGE_RESOLVE  4u
// 가시 목록 항목의 아래 24 비트가 인스턴스 번호다(instance_data.hlsli kVisibleEntryIDMask · C++ GPUScene 의 칸 수 상한).
#define SW_VISIBLE_ENTRY_ID_MASK 0x00FFFFFFu
// 황금각(라디안). 보겔 원판 · 구면 피보나치 표본이 이 각으로 돈다(common.hlsli kGoldenAngle · C++ RealtimeProbeUpdater 의 하늘 투영).
#define SW_GOLDEN_ANGLE 2.39996323f
// HZB 밉 수 상한, 깊이 한 축 2^16 px 까지 1 x 1 에 닿는다(hzb.hlsli HZB::computeMipOffset · C++ HZBLayout).
#define SW_HZB_MAX_MIP_COUNT 16u
// 메시렛 컬링의 단계(meshlet_cull.hlsl 루트 상수 _step · C++ FrameGPUCulling::dispatchMeshletCull). 살아남은 그리기를 (칸, 메시렛) 차례를 지켜 앞으로 모은다.
// 보임 마스크는 그리기 32 개마다 낱말 하나라 낱말 뒤에 낱말마다의 시작 자리가 붙는다(C++ GPUMeshletDrawJob::getArgsElementCount).
#define SW_MESHLET_STEP_RESET   0u
#define SW_MESHLET_STEP_CULL    1u
#define SW_MESHLET_STEP_OFFSETS 2u
#define SW_MESHLET_STEP_COMPACT 3u
#define SW_MESHLET_MASK_BITS    32u
// 지형 레이어 규칙 띠의 페이드 폭 하한. 0 으로 나누지 않게 한다(material_functions.hlsli · C++ TerrainLayerRule).
#define SW_TERRAIN_RULE_MIN_FADE 1.0e-4f
// SDR 화면이 신호를 보이는 감마(display_encode.hlsli · C++ FrameDisplayEncode 의 UI 휘도 역변환).
#define SW_DISPLAY_SIGNAL_GAMMA 2.2f
// HDR 출력 인코딩(display_encode.hlsli · C++ DisplayEncoding, FrameDisplayEncode.cpp 의 static_assert 가 견준다). PQ 최대 휘도 · scRGB 1.0 의 휘도(nits),
// SMPTE ST 2084 상수(정의의 분수 2610/16384 · 2523/32 · 3424/4096 · 2413/128 · 2392/128 을 그대로 적은 2 진 유한 소수), Rec.709 → BT.2020 행렬(ITU-R BT.2087 표 1, 행 우선).
#define SW_DISPLAY_PQ_MAX_NITS          10000.0f
#define SW_DISPLAY_SCRGB_REFERENCE_NITS 80.0f
#define SW_DISPLAY_PQ_M1                0.1593017578125f
#define SW_DISPLAY_PQ_M2                78.84375f
#define SW_DISPLAY_PQ_C1                0.8359375f
#define SW_DISPLAY_PQ_C2                18.8515625f
#define SW_DISPLAY_PQ_C3                18.6875f
#define SW_DISPLAY_REC709_TO_REC2020_00 0.6274040f
#define SW_DISPLAY_REC709_TO_REC2020_01 0.3292820f
#define SW_DISPLAY_REC709_TO_REC2020_02 0.0433136f
#define SW_DISPLAY_REC709_TO_REC2020_10 0.0690970f
#define SW_DISPLAY_REC709_TO_REC2020_11 0.9195400f
#define SW_DISPLAY_REC709_TO_REC2020_12 0.0113612f
#define SW_DISPLAY_REC709_TO_REC2020_20 0.0163916f
#define SW_DISPLAY_REC709_TO_REC2020_21 0.0880132f
#define SW_DISPLAY_REC709_TO_REC2020_22 0.8955950f
// 메시 모디파이어 GPU 프로그램(mesh_modifier.hlsli · C++ MeshModifier · MeshModifierGPUProgram). 기록 하나의 고정 float4 수, 텍스처 입력 격자 한 변 텍셀 수(4 의 배수),
// 스플라인 입력의 표본 구간 수(표본은 하나 더, 하나에 float4 셋), 곡선 매개변수의 표본 수(4 의 배수).
#define SW_MODIFIER_RECORD_FLOAT4      17
#define SW_MODIFIER_TEXTURE_RESOLUTION 64
#define SW_MODIFIER_PATH_SEGMENTS      128
#define SW_MODIFIER_CURVE_SAMPLES      32

#endif // SW_ENGINE_BINDING_SLOTS_H
