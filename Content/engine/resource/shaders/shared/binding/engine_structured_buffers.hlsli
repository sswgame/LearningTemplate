/**
 * engine_structured_buffers.hlsli — 엔진이 거는 구조 버퍼의 **유일한 정본**. HLSL 과 C++ 가 같은 파일을 include 한다.
 *
 * 한 줄이 버퍼 하나다: X( 이름, 칸, C++ 원소 바이트 ). 여기서 나오는 것 —
 *   C++  열거 `EngineStructuredBuffer`(열거자 = 이름, 차례는 두 목록의 줄 차례) · 선언 이름 `g_Sw<이름>` 표 · 칸 표 · 원소 크기 표의 줄(ShaderBindingSlots.h),
 *        굽기 검사의 예약 자리(ShaderBindingValidator)
 *   HLSL PassCB 의 번호 칸 `uint g_Sw<이름>Index`(binding.hlsli 1-3 절 — 번호 칸이 있는 목록만)
 * 버퍼를 더할 때는 맞는 목록에 한 줄을 더한다. 그 버퍼를 읽는 셰이더는 원소 형식을 아는 자리에서 `SW_DECLARE_STRUCTURED_BUFFER( 원소, g_Sw<이름>, 칸 )` 으로 선언하고
 * (이름 · 칸이 줄과 다르면 굽기 검사가 멈춘다), 렌더러는 `FrameResourceRegistry::registerBuffer` 로 건다.
 *
 * 칸은 binding_slots.hlsli 2 절의 `SW_SLOT_*` 다. 띠(t4..t15)는 차 있어 새 버퍼는 그 버퍼를 읽는 패스만 거는 패스 전용 칸(SW_SLOT_PASS_SRV)에 둔다.
 * 원소 바이트는 C++ 식이다(셰이더는 읽지 않는다): 두 언어 공유 구조체는 그 sizeof, 리플렉션 오프셋으로 채우는 원소는 `GPUStructSize::kLayoutFromReflection`.
 * 굽기 검사가 셰이더 쪽 원소 크기와 견준다(기본형 원소는 견주지 않는다).
 *
 * FXC 는 함수형 매크로의 이름을 다른 매크로의 몸통 안에서 넘기지 못한다(X1516). 이 목록은 쓰는 자리의 소스에서 바로 부른다.
 */
#ifndef SW_ENGINE_STRUCTUREDBUFFERS_HLSLI
#define SW_ENGINE_STRUCTUREDBUFFERS_HLSLI

// 목록은 서식기에서 뺀다. 서식기는 가장 긴 줄에 맞춰 모든 줄의 줄 이음을 다시 밀어, 한 줄을 더해도 목록 전체가 바뀐다(갈래마다 한 줄씩 더하면 병합이 충돌한다).
// clang-format off

// 번호 칸이 있는 버퍼 — PassCB 의 `g_Sw<이름>Index` 가 걸렸는지 말한다(걸리지 않았으면 kInvalidIndex). 바인더가 프레임 레지스트리의 번호로 채운다. 원소 수는 PassCB 의 g_Sw*Count 다.
#define SW_ENGINE_INDEXED_BUFFERS( X ) \
    X( Instances, SW_SLOT_INSTANCE_SRV, sizeof( shadermath::InstanceData ) )       /* GPUScene 인스턴스. 걸리지 않으면 단위 월드 행렬이다(풀스크린 · 픽스처) */ \
    X( VisibleInstanceIDs, SW_SLOT_VISIBLE_INSTANCE_SRV, sizeof( uint32 ) )        /* 컬링이 만든 가시 인스턴스 ID 목록. 걸리지 않으면 슬롯이 곧 인스턴스 번호다 */ \
    X( MorphVertices, SW_SLOT_MORPH_VERTEX_SRV, sizeof( uint32 ) )                 /* GPU 가 변형한 정점 풀. 걸리지 않으면 입력 스트림을 쓴다 */ \
    X( Lights, SW_SLOT_LIGHT_SRV, sizeof( shadermath::LightData ) )                /* 씬 라이트(lighting.hlsli). 패스당 한 번 건다 */ \
    X( Batches, SW_SLOT_BATCH_SRV, sizeof( shadermath::BatchData ) )               /* 씬 배치 표. 패스당 한 번 걸고 드로우는 배치 번호만 넘긴다(풀스크린 · 픽스처는 걸지 않는다) */ \
    X( VertexAnimation, SW_SLOT_VERTEX_ANIMATION_SRV, sizeof( uint32 ) )           /* 정점 애니메이션(VAT) 표 */ \
    X( ShadowTiles, SW_SLOT_PASS_SRV, sizeof( float4x4 ) )                         /* 타일마다의 뷰-투영(binding.hlsli ShadowTileView). 그림자 패스가 타일을 묶어 그릴 때만 건다(View::getInstanceViewProjection) */ \
    X( LightGrid, SW_SLOT_LIGHT_GRID_SRV, sizeof( uint32 ) )                       /* 뷰마다의 라이트 그리드 단어. CPU · GPU 생산자 공통 */ \
    X( LightProbes, SW_SLOT_LIGHT_PROBE_SRV, sizeof( float4 ) )                    /* 라이트 프로브 SH9(프로브 하나가 float4 일곱 개). 볼륨이 있는 프레임에만 걸고 프로브 볼륨 원소는 걸렸을 때만 읽는다 */ \
    X( SkinResultOffsets, SW_SLOT_SKIN_RESULT_OFFSET_SRV, 4 * sizeof( uint32 ) )   /* 스킨 칸 → (결과 시작, 변형한 LOD 단계의 첫 정점, 지난 결과 시작, 0) 표 */ \
    X( PreviousInstanceWorlds, SW_SLOT_PREVIOUS_INSTANCE_WORLD_SRV, sizeof( float4x4 ) ) /* 인스턴스마다의 지난 월드 행렬(binding.hlsli InstancePreviousWorld). 걸리지 않으면 지난 행렬이 이번 행렬이다(속도는 카메라 움직임뿐) */

// 번호 칸이 없는 버퍼 — 읽는 패스가 돌 때는 늘 걸려 있다. Materials 는 배치마다 바뀌어, 번호 칸을 두면 PassCB 를 배치마다 다시 올린다(FrameResourceRegistry::getNonMaterialVersion).
#define SW_ENGINE_UNINDEXED_BUFFERS( X ) \
    X( Materials, SW_SLOT_MATERIAL_BUFFER, GPUStructSize::kLayoutFromReflection ) /* 배치의 머티리얼 데이터(원소 = 그 셰이더의 머티리얼 구조체, 패커가 리플렉션 오프셋으로 채운다). 배치마다 등록한다 */ \
    X( Decals, SW_SLOT_PASS_SRV, sizeof( shadermath::DecalData ) )                /* decal.hlsl 패스의 데칼 */ \
    X( LocalFogVolumes, SW_SLOT_PASS_SRV, sizeof( shadermath::LocalFogVolumeData ) ) /* volumetric_fog.hlsl 패스의 지역 안개 볼륨 */

// clang-format on

#endif // SW_ENGINE_STRUCTUREDBUFFERS_HLSLI
