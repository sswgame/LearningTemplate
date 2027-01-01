/**
 * Common shader macros, attributes, and definitions for cross-backend HLSL / SPIR-V shaders.
 * - DirectX 11 (FXC, SM5.0)
 * - DirectX 12 (DXC, DXIL, SM6.x)
 * - Vulkan (DXC, SPIR-V, SM6.x)
 * - OpenGL (DXC, SPIR-V, GL_ARB_gl_spirv)
 *
 * 선언은 네 백엔드에서 같다 (binding_slots.h 의 표). 백엔드별로 다른 것은 SPIR-V 의 binding 번호뿐인데,
 * Vulkan 은 DXC 시프트(-fvk-*-shift)가, OpenGL 은 아래 매크로의 [[vk::binding]] 이 정한다.
 *
 *   SW_DECLARE_CBUFFER( MaterialCB, SW_SLOT_MATERIAL_CB ) { float4 color; };   // 픽스처·비 GPUScene 드로우용
 *   SW_DECLARE_STRUCTURED_BUFFER( InstanceData, g_Instances, 0 );              // 컴퓨트 읽기 t0
 *   SW_DECLARE_RW_BYTE_ADDRESS_BUFFER( g_IndirectArgs, 0 );                    // 컴퓨트 쓰기 u0(간접 인자는 원시 버퍼다)
 * 씬 메시 머티리얼은 binding.hlsli 의 SW_MATERIAL_BEGIN/END + SW_MATERIAL( index ) 를 쓴다 (GPUScene 버퍼).
 */

#ifndef SW_ENGINE_COMMON_HLSLI
#define SW_ENGINE_COMMON_HLSLI

#include "shared/binding/binding_slots.h"
#include "shared/binding/engine_texture_roles.h"
#include "shared/common/shader_shared.h" // 원주율 상수(kPi · kTwoPi · kHalfPi · kInvPi)

// 토큰 붙이기(##)는 인자를 매크로 확장하기 **전에** 붙인다. 한 겹으로는 register( SW_CONCAT( t, slot ) ) 에 리터럴만 넘길 수
// 있어 슬롯 번호를 손으로 다시 적어야 한다(어긋나면 엉뚱한 슬롯을 읽는다). 한 겹 더
// 감싸면 인자가 먼저 확장된다 — SW_CONCAT( t, SW_SLOT_INSTANCE_SRV ) → t4. 아래 선언 매크로는 전부 이걸 쓴다.
#define SW_CONCAT_IMPL( a, b ) a##b
#define SW_CONCAT( a, b )      SW_CONCAT_IMPL( a, b )

/// 없는 번호(C++ `constant::InvalidIndex::kUint32`) — 칸 · 리소스 인덱스 · 스킨 칸이 비었음을 뜻한다. binding.hlsli 를 들이지 않는 컴퓨트(gpu_cull)도 쓴다.
static const uint kInvalidIndex = 0xFFFFFFFFu;

// 네이티브 bindless 텍스처 백엔드 — 컴파일러(ShaderCompiler.cpp)가 DX12/Vulkan 에 SW_BINDLESS=1 을 정의한다.
#if defined( SW_BINDLESS ) && ( defined( DX12 ) || defined( VULKAN ) )
    #define SW_NATIVE_BINDLESS 1
#endif

// 인덱스 드로우의 SV_VertexID 가 baseVertex 를 더한 값인가(API 의미 차이). Vulkan(VertexIndex) · GL(gl_VertexID) · WebGPU(vertex_index)는 더하고,
// D3D 는 인덱스 값 그대로다(SM 6.8 이 SV_StartVertexLocation 을 따로 둔 까닭). 모프 풀 · VAT 의 메시 로컬 번호가 이것으로 가른다(binding.hlsli).
#if !defined( DX11 ) && !defined( DX12 )
    #define SW_VERTEX_ID_INCLUDES_BASE_VERTEX 1
#endif

// 분리 샘플러 에뮬 — 고정 슬롯 텍스처를 정적 샘플러 세트(s9..s15)로 읽는 백엔드다. DX11 은 샘플러 슬롯이 16 개뿐이라서, WebGPU 는 WGSL 이 텍스처 · 샘플러를
// 나눠 받아서 이 모양이다. GL 은 결합 샘플러뿐이라 슬롯마다 짝 샘플러를 둔다(ARB_gl_spirv). WebGPU 는 SPIR-V 를 거치지만(__spirv__) GL 의 결합 갈래를 타지 않는다.
#if defined( DX11 ) || defined( WEBGPU )
    #define SW_SEPARATE_SAMPLER_EMULATION 1
#endif
// 단계 바인딩 한도. 컴파일러가 형식마다 Config/Build/CookContract.json 의 값을 SW_STAGE_TEXTURE_UNIT_LIMIT · SW_STAGE_STORAGE_BUFFER_LIMIT 로 넣는다(없으면 bindless · 넉넉한 장치).
// 셰이더는 API 이름 대신 이 한도로 칸을 뺀다(언리얼 Platform.ush 의 능력 매크로 자리). C++ 는 리플렉션에 그 칸이 없으면 묶지 않는다(FrameGraphExecutor::canMergeShadowTiles).
// 단계 텍스처 예산 — 표면 · 조명 셰이더가 고를 수 있는 읽기를 우선순위대로 남는 칸에 넣는다. 읽는 쪽은 한도가 아니라 기능 이름(SW_SURFACE_READS_*)을 본다.
// 남는 칸은 컴파일마다 다르다: 한도 - 조명이 늘 읽는 칸 - 셰이더가 더 읽는 칸 - 머티리얼 칸. 웹(16)만 모자랄 수 있고 DX11(128) · GL(32)은 모두 든다.
// 웹에서 무엇이 빠지는지는 머티리얼 텍스처 수가 정한다(docs/agents/Platform.md "차이를 가르는 법"의 표면 읽기 줄). 덜 세면 그림이 아니라 쿠킹이 멈춘다(ShaderBindingValidator::validateStageTextureUnitLimit).
#define SW_LIGHTING_TEXTURE_COUNT 4 // 방향광 · 점광 그림자, 접촉 그림자, 빛 쿠키
// 셰이더가 파일 머리에 적는, 위 넷과 머티리얼 말고 더 읽는 엔진 텍스처 수(지형의 표면 변형 층, 디퍼드의 G버퍼 등)
#if !defined( SW_EXTRA_ENGINE_TEXTURE_COUNT )
    #define SW_EXTRA_ENGINE_TEXTURE_COUNT 0
#endif
// 반투명만 읽는 것 — 안개 둘(볼륨 · 공중 원근, sky/scene_fog.hlsli)과 장면 사본(굴절은 색 · 깊이 둘, 나머지는 깊이 하나 — 그래프 DepthFade 노드)
#if defined( MATERIAL_REFRACTION )
    #define SW_TRANSLUCENT_TEXTURE_COUNT 4
#elif defined( MATERIAL_BLEND_TRANSLUCENT )
    #define SW_TRANSLUCENT_TEXTURE_COUNT 3
#else
    #define SW_TRANSLUCENT_TEXTURE_COUNT 0
#endif
#if !defined( SW_STAGE_TEXTURE_UNIT_LIMIT )
    #define SW_OPTIONAL_TEXTURE_ROOM 7 // 네이티브 bindless 는 한도가 없다 — 아래 다섯 기능의 일곱 장이 모두 든다
#elif defined( MATERIAL_TEXTURE_COUNT )
    #define SW_OPTIONAL_TEXTURE_ROOM \
        ( SW_STAGE_TEXTURE_UNIT_LIMIT - SW_LIGHTING_TEXTURE_COUNT - SW_EXTRA_ENGINE_TEXTURE_COUNT - SW_TRANSLUCENT_TEXTURE_COUNT - MATERIAL_TEXTURE_COUNT )
#else
    #define SW_OPTIONAL_TEXTURE_ROOM ( SW_STAGE_TEXTURE_UNIT_LIMIT - SW_LIGHTING_TEXTURE_COUNT - SW_EXTRA_ENGINE_TEXTURE_COUNT )
#endif
// 우선순위 — 놓은 데칼이 통째로 사라지는 것이 가장 눈에 띄고, 모멘트 맵은 빼도 깊이를 PCF 로 읽는다. 머티리얼이 아닌 셰이더(디퍼드 조명 · 안개)는 뒤의 둘만 읽는다.
#if !defined( SW_STAGE_TEXTURE_UNIT_LIMIT ) || ( defined( MATERIAL_TEXTURE_COUNT ) && !defined( MATERIAL_BLEND_TRANSLUCENT ) )
    #if SW_OPTIONAL_TEXTURE_ROOM >= 3
        #define SW_SURFACE_READS_DBUFFER      1 // 포워드 불투명의 DBuffer 데칼 셋
        #define SW_TEXTURE_ROOM_AFTER_DBUFFER ( SW_OPTIONAL_TEXTURE_ROOM - 3 )
    #else
        #define SW_TEXTURE_ROOM_AFTER_DBUFFER SW_OPTIONAL_TEXTURE_ROOM
    #endif
    #if !defined( SW_MATERIAL_CUSTOM_LIGHTING ) && SW_TEXTURE_ROOM_AFTER_DBUFFER >= 1 // SSAO 는 기본 PBR 조명만 읽는다
        #define SW_SURFACE_READS_AMBIENT_OCCLUSION 1                                  // 포워드 불투명의 SSAO
        #define SW_TEXTURE_ROOM_AFTER_OCCLUSION    ( SW_TEXTURE_ROOM_AFTER_DBUFFER - 1 )
    #else
        #define SW_TEXTURE_ROOM_AFTER_OCCLUSION SW_TEXTURE_ROOM_AFTER_DBUFFER
    #endif
#else
    #define SW_TEXTURE_ROOM_AFTER_OCCLUSION SW_OPTIONAL_TEXTURE_ROOM
#endif
#if ( !defined( SW_STAGE_TEXTURE_UNIT_LIMIT ) || ( defined( MATERIAL_TEXTURE_COUNT ) && !defined( MATERIAL_WEATHER_OFF ) ) ) && SW_TEXTURE_ROOM_AFTER_OCCLUSION >= 1
    #define SW_SURFACE_READS_RAIN_OCCLUSION 1 // 날씨 표면의 비 가림 맵
    #define SW_TEXTURE_ROOM_AFTER_RAIN      ( SW_TEXTURE_ROOM_AFTER_OCCLUSION - 1 )
#else
    #define SW_TEXTURE_ROOM_AFTER_RAIN SW_TEXTURE_ROOM_AFTER_OCCLUSION
#endif
#if SW_TEXTURE_ROOM_AFTER_RAIN >= 1
    #define SW_SURFACE_READS_CLOUD_SHADOW 1 // 방향광에 곱하는 구름 그림자 맵
#endif
#if SW_TEXTURE_ROOM_AFTER_RAIN >= 2
    #define SW_SURFACE_READS_SHADOW_MOMENT 1 // 방향광 그림자의 모멘트 맵(지수 · 분산 필터)
#endif
#if !defined( SW_STAGE_TEXTURE_UNIT_LIMIT ) || SW_STAGE_TEXTURE_UNIT_LIMIT >= SW_VIRTUAL_SHADOW_MIN_STAGE_TEXTURES
    #define SW_SURFACE_READS_VIRTUAL_SHADOW 1 // 방향광의 가상 그림자 페이지. C++ 도 같은 값으로 켠다(FrameVirtualShadow::isSupported)
#endif
#if defined( SW_STAGE_STORAGE_BUFFER_LIMIT ) && SW_STAGE_STORAGE_BUFFER_LIMIT <= 8
    #define SW_STAGE_STORAGE_BUFFER_LIMIT_8 1
#endif
// LOD 조회가 없는 언어. WGSL 에는 SPIR-V OpImageQueryLod(HLSL CalculateLevelOfDetail)에 맞는 내장 함수가 없어 크기와 화면 미분으로 셈한다(binding_texture.hlsli).
#if defined( WEBGPU )
    #define SW_NO_TEXTURE_LOD_QUERY 1
#endif
// 보수적 깊이(SV_DepthGreaterEqual)가 없는 언어. WGSL 은 그냥 깊이만 있다(tint: "ExecutionMode DepthGreater is not supported in WGSL").
#if defined( WEBGPU )
    #define SW_NO_CONSERVATIVE_DEPTH 1
#endif
// UAV 에서 읽은 수로 끝나는 반복 안에 그룹 동기화를 둘 수 없는 언어. FXC(cs_5_0)는 X3663 으로, WGSL 은 균일 제어 흐름 규칙으로 거절한다(vfx_simulate.hlsl).
#if defined( DX11 ) || defined( WEBGPU )
    #define SW_NO_SYNC_IN_DIVERGENT_LOOP 1
#endif
// GL 결합 샘플러 갈래 — SPIR-V 중 GL 만이다(WebGPU 는 분리 샘플러, Vulkan 은 네이티브 bindless 라 슬롯 텍스처를 선언하지 않는다).
#if defined( __spirv__ ) && !defined( SW_SEPARATE_SAMPLER_EMULATION )
    #define SW_COMBINED_SAMPLER_SLOTS 1
#endif

// ------------------------------------------------------------------------------
// 1) SPIR-V 바인딩 속성 — OpenGL 만 명시한다 (GL 은 set 을 버리고 binding 이 곧 UBO/SSBO/텍스처 유닛 번호다).
//    Vulkan 은 DXC 시프트에 맡긴다: b# → SW_VK_B_SHIFT+#, t# → SW_VK_T_SHIFT+#, u# → SW_VK_U_SHIFT+# (모두 set 0).
// ------------------------------------------------------------------------------
#if defined( OPENGL )
    #define SW_GL_BINDING( slot ) [[vk::binding( slot, 0 )]]
#else
    #define SW_GL_BINDING( slot )
#endif

// ------------------------------------------------------------------------------
// 2) 상수버퍼 — 네 백엔드 공통 `cbuffer name : register(b#)`. 필드는 맨이름으로 쓴다.
// ------------------------------------------------------------------------------
#define SW_DECLARE_CBUFFER( name, slot ) \
    SW_GL_BINDING( slot ) cbuffer name : register( SW_CONCAT( b, slot ) )

// ------------------------------------------------------------------------------
// 3) 구조버퍼 / 바이트주소버퍼 — 읽기 t#, 쓰기 u#.
//    GL: u 는 명시 binding 을 두지 않고 DXC -fvk-u-shift(= SW_GL_UAV_BINDING0) 에 맡긴다. u0 를 binding 0 에 두면
//    t0 과 u0 이 같은 SSBO 자리를 다툰다(검증 에러 없음, 컬링 결과가 조용히 깨짐).
// ------------------------------------------------------------------------------
#define SW_DECLARE_STRUCTURED_BUFFER( elementType, bufferName, slot ) \
    SW_GL_BINDING( slot ) StructuredBuffer<elementType> bufferName : register( SW_CONCAT( t, slot ) )
#define SW_DECLARE_RW_STRUCTURED_BUFFER( elementType, bufferName, slot ) \
    RWStructuredBuffer<elementType> bufferName : register( SW_CONCAT( u, slot ) )
#define SW_DECLARE_BYTE_ADDRESS_BUFFER( bufferName, slot ) \
    SW_GL_BINDING( slot ) ByteAddressBuffer bufferName : register( SW_CONCAT( t, slot ) )
#define SW_DECLARE_RW_BYTE_ADDRESS_BUFFER( bufferName, slot ) \
    RWByteAddressBuffer bufferName : register( SW_CONCAT( u, slot ) )

// 컴퓨트 RW 텍스처 슬롯(DX11/GL 에뮬 전용 — binding.hlsli 가 쓴다). GL 은 이미지 유닛이 SSBO 와 다른 이름공간이라
// 명시 binding(SW_GL_IMAGE_UNIT0 + 서수)을 적는다 — -fvk-u-shift 가 붙으면 유닛 20 같은 값이 나와 GL 한계(8)를 넘는다.
// GL 의 이미지 유닛은 묶은 텍스처 포맷과 셰이더의 `layout(포맷)` 이 **같아야** 읽는다 — 다르면 imageLoad 가 0 을 준다(R32F 깊이 히스토리를 rgba32f 로
// 선언한 vfx_simulate · hzb_build 가 GL 에서만 깊이를 못 읽던 결함). 그래서 슬롯 선언이 포맷을 받고, 셰이더가 binding.hlsli 를 포함하기 전에
// `SW_RW_SLOT0_GL_FORMAT "r32f"` 처럼 슬롯별로 정한다(기본 rgba32f). GL 밖은 이 인자를 쓰지 않는다.
#if defined( OPENGL )
    #define SW_DECLARE_RW_TEXTURE2D( textureName, slot, glUnit, glFormat ) \
        [[vk::binding( glUnit, 0 )]] [[vk::image_format( glFormat )]] RWTexture2D<float4> textureName : register( SW_CONCAT( u, slot ) )
#elif defined( WEBGPU )
    // WGSL 의 저장 텍스처는 형식을 적어야 한다(GL 과 같은 까닭) — binding 은 DXC 의 u 시프트가 정한다. 읽고 쓰는 저장 텍스처는 r32 형식만 된다(https://www.w3.org/TR/webgpu/#plain-color-formats).
    // 접근은 셰이더가 하는 대로 쿠커가 적는다(C++ `SPIRVWebGPUPatch`) — 쓰기만 하거나 읽기만 하면 다른 형식도 된다.
    #define SW_DECLARE_RW_TEXTURE2D( textureName, slot, glUnit, glFormat ) \
        [[vk::image_format( glFormat )]] RWTexture2D<float4> textureName : register( SW_CONCAT( u, slot ) )
#else
    #define SW_DECLARE_RW_TEXTURE2D( textureName, slot, glUnit, glFormat ) \
        RWTexture2D<float4> textureName : register( SW_CONCAT( u, slot ) )
#endif

// ------------------------------------------------------------------------------
// 3-1) 루트/푸시 상수 — set*RootConstants 가 채우는 SW_ROOT_DWORD_COUNT(32) dword. 블록 이름은 SwRootConstants 로 고정(계약 검증 키).
//      DX12 b0 space2 (32비트 루트 상수), Vulkan 푸시 상수, DX11/GL 은 b SW_SLOT_ROOT_CB_EMULATION 상수버퍼 에뮬.
//      용법(중괄호는 셰이더가 쓴다 — 매크로는 블록의 머리와 꼬리만 낸다):
//          SW_ROOT_CONSTANTS_BEGIN
//          {
//              uint g_Target;
//          };
//          SW_ROOT_CONSTANTS_END
//          ...  SW_ROOT( g_Target )
//      Vulkan 은 [[vk::push_constant]] 가 구조체 전역에만 붙어 필드가 전역 이름이 아니다 — 그래서 SW_ROOT() 로 읽고, 꼬리가 그 전역을 선언한다.
//      매크로 본문에 짝 없는 중괄호를 두지 않는다 — clang-format 이 `#define` 을 여러 줄로 가르고 쓰는 쪽도 블록으로 읽지 못한다.
// ------------------------------------------------------------------------------
#if defined( OPENGL )
    #define SW_ROOT_CONSTANTS_BEGIN [[vk::binding( SW_SLOT_ROOT_CB_EMULATION, 0 )]] cbuffer SwRootConstants : register( SW_CONCAT( b, SW_SLOT_ROOT_CB_EMULATION ) )
    #define SW_ROOT_CONSTANTS_END
    #define SW_ROOT( field ) field
#elif defined( WEBGPU )
    // WebGPU 는 푸시 상수가 없다 — DX11 과 같은 b2 상수 버퍼 에뮬이고 binding 은 DXC 의 b 시프트가 정한다(shaderslot::wgpu).
    #define SW_ROOT_CONSTANTS_BEGIN cbuffer SwRootConstants : register( SW_CONCAT( b, SW_SLOT_ROOT_CB_EMULATION ) )
    #define SW_ROOT_CONSTANTS_END
    #define SW_ROOT( field ) field
#elif defined( __spirv__ )
    #define SW_ROOT_CONSTANTS_BEGIN struct RootConstantsData
    #define SW_ROOT_CONSTANTS_END   [[vk::push_constant]] ConstantBuffer<RootConstantsData> SwRootConstants;
    #define SW_ROOT( field )        SwRootConstants.field
#elif defined( DX12 )
    #define SW_ROOT_CONSTANTS_BEGIN cbuffer SwRootConstants : register( SW_CONCAT( b, SW_SLOT_ROOT_CB ), SW_CONCAT( space, SW_SPACE_ROOT_CB ) )
    #define SW_ROOT_CONSTANTS_END
    #define SW_ROOT( field ) field
#else
    #define SW_ROOT_CONSTANTS_BEGIN cbuffer SwRootConstants : register( SW_CONCAT( b, SW_SLOT_ROOT_CB_EMULATION ) )
    #define SW_ROOT_CONSTANTS_END
    #define SW_ROOT( field ) field
#endif

// ------------------------------------------------------------------------------
// 3-2) 컴퓨트 진입점 스레드 그룹 — `[numthreads( x, y, z )]` 대신 쓴다. 맨 속성은 clang-format 이 다음 줄의 진입점 함수와
//      한 줄로 붙이고, 매크로는 루트 .clang-format 의 StatementMacros 가 한 문장으로 읽어 제 줄에 둔다.
// ------------------------------------------------------------------------------
#define SW_NUMTHREADS( x, y, z ) [numthreads( x, y, z )]

// 함수 반환값 시맨틱 — `float4 PSMain( … ) : SV_TARGET` 대신 `float4 PSMain( … ) SW_RETURN_SEMANTIC( SV_TARGET )` 로 쓴다.
// clang-format 은 셰이더를 C++ 로 읽어 `) :` 를 생성자 초기화 목록으로 보고 다음 줄로 민다. 루트 .clang-format 의 AttributeMacros 에 올려 제자리에 둔다.
#define SW_RETURN_SEMANTIC( semantic ) : semantic

// ------------------------------------------------------------------------------
// 3-3) RW 버퍼 배리어 — 그룹의 모든 스레드가 모이고, 그 앞의 RW 버퍼 쓰기를 그 뒤의 같은 그룹 스레드가 본다. `DeviceMemoryBarrierWithGroupSync` 대신 쓴다:
//      WGSL 의 배리어는 그룹 범위뿐이라 Tint 가 장치 범위의 배리어(Device · AllMemoryBarrierWithGroupSync)를 거절한다("control barrier requires workgroup memory scope").
//      `GroupMemoryBarrierWithGroupSync` 는 workgroupBarrier 가 되어 groupshared 만 맞추므로 대신할 수 없다 — WebGPU 는 그룹 범위 · 버퍼 의미의 OpControlBarrier(storageBarrier)를 바로 낸다.
// ------------------------------------------------------------------------------
#if defined( WEBGPU )
// 224 = OpControlBarrier( 실행 범위, 메모리 범위, 의미 )
[[vk::ext_instruction( 224 )]] void spirvControlBarrier( uint executionScope, uint memoryScope, uint semantics );
// 범위 2 = Workgroup, 의미 0x8 = AcquireRelease | 0x40 = UniformMemory(저장 버퍼 포함)
void storageBarrierWithGroupSync()
{
    spirvControlBarrier( 2u, 2u, 0x48u );
}
    #define SW_STORAGE_BARRIER_WITH_GROUP_SYNC storageBarrierWithGroupSync
#else
    #define SW_STORAGE_BARRIER_WITH_GROUP_SYNC DeviceMemoryBarrierWithGroupSync // FXC 는 인자 없는 함수형 매크로를 받지 않아 이름만 바꾼다
#endif

// 반복 · 분기 힌트 — 맨 `[unroll]` 은 clang-format 이 다음 문장과 붙이므로 속성 매크로로 쓴다(루트 .clang-format 의 AttributeMacros).
#define SW_UNROLL    [unroll]
#define SW_LOOP      [loop]
#define SW_BRANCH    [branch]
#define SW_FORCECASE [forcecase] // switch 를 하드웨어 switch 로 낸다 — switch 에 SW_BRANCH 를 달면 FXC · DXC 가 if 사슬로 바꿔 case 가 많으면 컴파일 시간 · 중첩이 는다
// 펼치는 반복 — FXC(DX11)만 반복으로 둔다. FXC 는 라이트 루프 · 캐스케이드 안에 펼친 탭 · 프로브를 한 덩어리로 최적화해 컴파일 시간이 펼친 크기보다 빠르게 는다
// (forward_lit PSMain: 펼치면 10 s · 명령 3900, 반복으로 두면 2.5 s · 1870 — DXC 는 펼쳐도 0.6 s). 그림자 · 프로브 본문은 화면 미분을 쓰지 않아 반복으로 둬도 된다.
// SW_LOOP_ON_FXC 는 힌트 없는 반복에 같은 일을 한다 — FXC 는 횟수가 정해진 반복을 힌트 없이도 다 펼친다(노이즈 옥타브 · 보로노이 이웃), 다른 컴파일러는 저마다 정하게 그대로 둔다.
#if defined( DX11 )
    #define SW_UNROLL_EXCEPT_FXC [loop]
    #define SW_LOOP_ON_FXC       [loop]
#else
    #define SW_UNROLL_EXCEPT_FXC [unroll]
    #define SW_LOOP_ON_FXC
#endif

// ------------------------------------------------------------------------------
// 4) 텍스처 / 샘플러 — 에뮬 백엔드(DX11/GL)의 고정 슬롯 (binding.hlsli 가 쓴다). 네이티브 bindless 텍스처 배열은
//    binding.hlsli 가 SW_SPACE_BINDLESS_TEXTURE / SW_VK_TEXTURE_SET 으로 직접 선언한다.
// ------------------------------------------------------------------------------
#if defined( SW_COMBINED_SAMPLER_SLOTS )
    #define SW_DECLARE_TEXTURE2D_SAMPLER( textureName, samplerName, slot )                                                   \
        [[vk::combinedImageSampler]] [[vk::binding( slot, 0 )]] Texture2D    textureName : register( SW_CONCAT( t, slot ) ); \
        [[vk::combinedImageSampler]] [[vk::binding( slot, 0 )]] SamplerState samplerName : register( SW_CONCAT( s, slot ) )
    #define SW_DECLARE_TEXTURE2D( textureName, slot ) \
        [[vk::binding( slot, 0 )]] Texture2D textureName : register( SW_CONCAT( t, slot ) )
    #define SW_DECLARE_SAMPLER( samplerName, slot ) \
        [[vk::binding( slot, 0 )]] SamplerState samplerName : register( SW_CONCAT( s, slot ) )
#else
    #define SW_DECLARE_TEXTURE2D_SAMPLER( textureName, samplerName, slot ) \
        Texture2D    textureName : register( SW_CONCAT( t, slot ) );       \
        SamplerState samplerName : register( SW_CONCAT( s, slot ) )
    #define SW_DECLARE_TEXTURE2D( textureName, slot ) \
        Texture2D textureName : register( SW_CONCAT( t, slot ) )
    #define SW_DECLARE_SAMPLER( samplerName, slot ) \
        SamplerState samplerName : register( SW_CONCAT( s, slot ) )
#endif

// 엔진 텍스처 역할의 이름 · 샘플러 · 선언(에뮬 — binding_texture.hlsli 11-2). SW_DECLARE_ENGINE_TEXTURE 는 목록 SW_ENGINE_TEXTURE_ROLES 에 넘기는 꼴이라 세미콜론까지 낸다.
// slot 은 목록의 숫자 그대로 HLSL 레지스터이자 GL 텍스처 유닛이다. DX11 · WebGPU 는 짝 샘플러 없이 정적 세트의 엔진 텍스처 샘플러로 읽는다.
#define SW_ENGINE_TEXTURE( role ) g_SwEngineTexture##role
#if defined( SW_COMBINED_SAMPLER_SLOTS )
    #define SW_ENGINE_SAMPLER( role ) g_SwEngineTexture##role##Sampler
    #define SW_DECLARE_ENGINE_TEXTURE( role, slot, attachment )                                                               \
        [[vk::combinedImageSampler]] [[vk::binding( slot, 0 )]] Texture2D    SW_ENGINE_TEXTURE( role ) : register( t##slot ); \
        [[vk::combinedImageSampler]] [[vk::binding( slot, 0 )]] SamplerState SW_ENGINE_SAMPLER( role ) : register( s##slot );
#else
    #define SW_ENGINE_SAMPLER( role ) SW_CONCAT( g_SwSampler, SW_ENGINE_TEXTURE_SAMPLER )
    #define SW_DECLARE_ENGINE_TEXTURE( role, slot, attachment ) \
        Texture2D SW_ENGINE_TEXTURE( role ) : register( t##slot );
#endif

// ------------------------------------------------------------------------------
// 5) Common Math Constants — 원주율은 shader_shared.h(두 언어 헤더와 한 벌)
// ------------------------------------------------------------------------------

// 선형 Rec.709 휘도 가중치 — 노출 측정 · 그레이딩 · 가닥 흔들림이 같은 값을 쓴다.
static const float3 kLuminanceWeights = float3( 0.2126f, 0.7152f, 0.0722f );

// 정점 탄젠트 w 의 크기가 이보다 작으면(0 은 아니다) 이음매 정점이다(C++ MeshVertex::isOnSeam 과 같은 문턱 — 이음매는 64/127 이하, 나머지는 1).
static const float kSeamTangentThreshold = SW_SEAM_TANGENT_THRESHOLD;
// 이음매 정점의 탄젠트 w 크기는 (1 + 변 묶음) / 이 값이다(C++ MeshVertex::kSeamCodeScale).
static const float kSeamCodeScale = SW_SEAM_CODE_SCALE;
// 황금각(라디안) — 보겔 원판 · 구면 피보나치 표본이 이 각으로 돈다(C++ RealtimeProbeUpdater 의 하늘 투영과 같은 정의).
static const float kGoldenAngle = SW_GOLDEN_ANGLE;

/** @brief 여러 셰이더가 함께 쓰는 순수 함수(상태 · 리소스 없음). 같은 식을 셰이더마다 두지 않는다. */
struct CommonMath
{
    static float  computeLuminance( float3 linearColor );
    static float  computeBitangentSign( float tangentW );
    static float  computeInterleavedGradientNoise( float2 pixel );
    static float3 encodeSRGB( float3 linearColor );
    static float3 decodeSRGB( float3 encoded );
    static float4 toGammaSpaceTexel( float4 texel, bool bLinearTexel );
    static float2 rotateClipToSurface( float2 clip, uint quarterTurns );
};

/**
 * @brief 논리 방향의 클립 좌표 @p clip 를 @p quarterTurns 번(시계 방향 90 도) 미리 돌린 스왑체인 이미지의 클립 좌표로 옮깁니다(pre-rotation 정점 회전).
 * @details 화면에 쓰는 정점 단계(fullscreen.hlsli · canvas.hlsl)가 함께 쓴다. 뜻은 C++ `RHISurfaceRotation::mapLogicalRect` 와 같고, 회전 수는 `RHISurfaceRotation::getQuarterTurns` 다.
 *          식은 https://developer.android.com/games/optimize/vulkan-prerotation 의 정점 회전이다.
 */
static float2 CommonMath::rotateClipToSurface( float2 clip, uint quarterTurns )
{
    if ( quarterTurns == 1u )
        return float2( clip.y, -clip.x );
    if ( quarterTurns == 2u )
        return -clip;
    if ( quarterTurns == 3u )
        return float2( -clip.y, clip.x );
    return clip;
}

/**
 * @brief 미리 돌린 스왑체인 이미지에 쓰는 그리기의 회전 수(`RHISurfaceRotation::getQuarterTurns`, 텍스처 대상은 0)를 루트 상수에서 읽습니다.
 * @details 공통 루트 블록(binding.hlsli)이 정의하고, 자기 블록을 쓰는 셰이더(SW_OWN_ROOT_CONSTANTS)가 fullscreen.hlsli 를 들이면 스스로 정의한다(없으면 컴파일 오류).
 *          시작 정점(SV_VertexID)에 싣지 않는 까닭: D3D11 · D3D12 의 SV_VertexID 는 비색인 그리기의 StartVertexLocation 을 더하지 않는다(D3D11.3 기능 명세 8.16, SM 6.8 SV_StartVertexLocation).
 */
struct SurfaceRotation
{
    static uint getQuarterTurns();
};

/**
 * @brief 선형 [0,1] 색을 sRGB 전달 함수(IEC 61966-2-1, 0.0031308 아래는 직선)로 부호화합니다. GPU 가 sRGB 형식에 쓸 때와 같은 식입니다.
 * @details 백버퍼 · 렌더 타깃이 모두 UNORM 이라(sRGB 형식은 렌더 불가) 화면에 낼 값은 셰이더가 부호화한다. 그래서 다섯 백엔드가 같은 값을 낸다.
 */
static float3 CommonMath::encodeSRGB( float3 linearColor )
{
    const float3 clamped = saturate( linearColor );
    // 성분마다 step 으로 고른다. 벡터 삼항 연산자는 HLSL 판마다 뜻이 달라(2021 은 select 를 요구) 쓰지 않는다.
    return lerp( 1.055f * pow( clamped, 1.0f / 2.4f ) - 0.055f, clamped * 12.92f, step( clamped, 0.0031308f ) );
}

/** @brief `encodeSRGB` 의 역입니다. GPU 가 sRGB 형식을 샘플할 때 푸는 식과 같습니다. */
static float3 CommonMath::decodeSRGB( float3 encoded )
{
    const float3 clamped = saturate( encoded );
    return lerp( pow( ( clamped + 0.055f ) / 1.055f, 2.4f ), clamped / 12.92f, step( clamped, 0.04045f ) );
}

/**
 * @brief 감마 공간에 그리는 UI(게임 Canvas · 에디터 ImGui)가 샘플한 텍셀을 신호로 맞춥니다. 샘플이 선형이면 다시 부호화하고, 아니면 이미 신호라 그대로 둡니다.
 * @details @p bLinearTexel 은 C++ 가 `Texture2D::isSampledLinear` 로 정한다(sRGB 형식이거나 선형 렌더 텍스처). 언리얼 Slate 가 선형 샘플을 출력 감마로 되돌리는 자리다. 알파는 선형이라 그대로다.
 */
static float4 CommonMath::toGammaSpaceTexel( float4 texel, bool bLinearTexel )
{
    return bLinearTexel ? float4( CommonMath::encodeSRGB( texel.rgb ), texel.a ) : texel;
}

/** @brief 탄젠트 w 의 손잡이(±1) — 크기는 이음매 표시라 부호만 읽는다. */
static float CommonMath::computeBitangentSign( float tangentW )
{
    return tangentW < 0.0f ? -1.0f : 1.0f;
}

/** @brief 선형 색의 휘도(Rec.709)입니다. */
static float CommonMath::computeLuminance( float3 linearColor )
{
    return dot( linearColor, kLuminanceWeights );
}

/**
 * @brief 픽셀 좌표의 문턱 · 회전(0..1) — 인터리브 그래디언트 노이즈(Jimenez 2014). 프레임마다 같아 골든이 정해진다.
 * @details 픽셀 칸(floor)으로 잰다 — SV_Position(칸 가운데 .5)이든 UV × 크기든 같은 칸은 같은 값이다(GTAO · SSGI · 접촉 그림자 · 머리카락 디더가 같은 무늬).
 */
static float CommonMath::computeInterleavedGradientNoise( float2 pixel )
{
    return frac( 52.9829189f * frac( dot( floor( pixel ), float2( 0.06711056f, 0.00583715f ) ) ) );
}

// ------------------------------------------------------------------------------
// 6) 정점 입력 — **정본은 C++ 의 메시 정점 표(`constant::render::MeshVertexTable::getAttributes`)다.** location 은 표의 칸 번호와 같다.
// ------------------------------------------------------------------------------
// DX 는 시맨틱 이름으로 묶지만 Vulkan·OpenGL 은 location 으로 묶는다. location 을 `SW_VK_LOCATION` 으로 **명시**한다 — 선언 순서로 매기게 두면
// 중간 속성을 빼는 순간 그 뒤가 한 칸씩 당겨져 색을 읽으려던 셰이더가 노멀을 읽는다(DX 에서는 멀쩡하고 그 둘에서만 조용히 틀린다).
// DXC 는 한 진입점의 입력이 모두 명시이거나 모두 암시여야 하므로 정점 입력은 전부 이 매크로를 단다. 리플렉션 계약 검사(ShaderBindingValidator 5번 규칙)가
// 어긋남을 바이너리에서 잡는다. 형식(Packed 의 snorm8 노멀 · 탄젠트)은 입력 어셈블러가 float 로 풀어 주므로 셰이더는 형식을 모른다.
#if defined( __spirv__ )
    #define SW_VK_LOCATION( index ) [[vk::location( index )]]
#else
    #define SW_VK_LOCATION( index )
#endif
#define SW_VERTEX_LOCATION_POSITION      0
#define SW_VERTEX_LOCATION_NORMAL        1
#define SW_VERTEX_LOCATION_TEXCOORD      2
#define SW_VERTEX_LOCATION_COLOR         3
#define SW_VERTEX_LOCATION_TANGENT       4
#define SW_VERTEX_LOCATION_INSTANCE_SLOT 5
// 위치는 슬롯 0(위치 스트림), 나머지는 슬롯 2(속성 스트림)에서 온다. 위치만 쓰는 셰이더(깊이 · 그림자)는 `VertexPositionInput` 을 받으면 속성 스트림을
// 읽지 않는다 — DX 는 선언한 입력을 모두 레이아웃에 넣으므로 `VertexInput` 을 받으면 쓰지 않아도 슬롯 2 를 읽는다.
struct VertexInput
{
    SW_VK_LOCATION( SW_VERTEX_LOCATION_POSITION )
    float3 _position : POSITION;
    SW_VK_LOCATION( SW_VERTEX_LOCATION_NORMAL )
    float3 _normal : NORMAL;
    SW_VK_LOCATION( SW_VERTEX_LOCATION_TEXCOORD )
    float2 _uv : TEXCOORD0;
    SW_VK_LOCATION( SW_VERTEX_LOCATION_COLOR )
    float4 _color : COLOR;
    // xyz 탄젠트 · w 의 부호가 바이탄젠트 부호 — 바이탄젠트 = cross( normal, tangent.xyz ) * CommonMath::computeBitangentSign( tangent.w ) (glTF · MikkTSpace 규약,
    // C++ MeshVertex::_arrTangent). w 의 크기는 이음매 표시다(kSeamTangentThreshold) — 곱하지 않고 부호로만 쓴다.
    SW_VK_LOCATION( SW_VERTEX_LOCATION_TANGENT )
    float4 _tangent : TANGENT;
};
struct VertexPositionInput
{
    SW_VK_LOCATION( SW_VERTEX_LOCATION_POSITION )
    float3 _position : POSITION;
};
/** @brief 위치만 받은 정점을 전체 정점 모양으로 — 나머지 칸은 쓰지 않는 셰이더(깊이 전용)만 이렇게 받는다. 노멀은 +Y, 색은 흰색, 탄젠트는 +X 다. */
VertexInput toVertexInput( VertexPositionInput positionInput )
{
    VertexInput input;
    input._position = positionInput._position;
    input._normal   = float3( 0.0f, 1.0f, 0.0f );
    input._uv       = float2( 0.0f, 0.0f );
    input._color    = float4( 1.0f, 1.0f, 1.0f, 1.0f );
    input._tangent  = float4( 1.0f, 0.0f, 0.0f, 1.0f );
    return input;
}
VertexInput toVertexInput( VertexInput input )
{
    return input;
}
// 슬롯 1(인스턴스 스텝)의 uint 하나 — 이 드로우 인스턴스의 **전역 자리**(가시 목록 슬롯)는 구조체에 넣지 않고, 읽는 셰이더만
// `VSMain( VertexInput input, SW_INSTANCE_SLOT_INPUT( instanceSlot ), … )` 처럼 인자로 받는다. 구조체에 두면 읽지 않는 셰이더도 선언하게 되고,
// DX 는 선언만 한 입력도 시그니처에 남겨 PSO 가 슬롯 1 을 읽는 것으로 판정한다 — 스트림을 걸지 않는 메시 드로우(확장 패스 데모 등)가 버려진다.
// SV_InstanceID 에 배치 시작을 루트 상수로 더하던 것을 대신한다 — 그래서 같은 PSO 의 배치들이 멀티 드로우 하나로 나간다(간접 인자의 startInstance 가
// 배치 시작이고 입력 어셈블러가 네 API 모두에서 그 원소를 준다).
#define SW_INSTANCE_SLOT_INPUT( name ) SW_VK_LOCATION( SW_VERTEX_LOCATION_INSTANCE_SLOT ) uint name : SW_INSTANCESLOT

#endif // SW_ENGINE_COMMON_HLSLI
