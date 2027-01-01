/**
 * @file RHIFormat.h
 * @brief RHI 열거형입니다: 픽셀 포맷, 버퍼 용도와 상태, 파이프라인 상태, 텍스처 형태, 전송 결과와 그 재시도 칸(`RHIRejectedRequestCache`).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/BitUtil.h"

#include "Engine/Rendering/Graphics/Core/RenderState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 블록 압축 계열입니다. 인코더 · 장치 지원 판정이 형식마다 목록을 적지 않고 이 값을 본다. */
    ENUM()
    enum class RHIBlockCompression : uint8
    {
        Raw,  ///< 비압축(블록 압축이 아니다)
        BC,   ///< 데스크톱 블록 압축(DirectXTex 가 굽는다)
        ASTC, ///< LDR ASTC(astcenc)
        ETC2, ///< ETC2 RGBA8 · EAC(etcpak)
    };

    /**
     * @brief 텍스처 · 렌더 타깃 · 픽셀 데이터 형식의 목록입니다. 형식을 더하면 여기 한 줄이다 — 열거자(`RHIFormat`) · 공통 표(`RHIFormatInfoTable`) · 백엔드 표 넷(DXGI · GL · Vulkan · WebGPU) · 쿠킹 변형의 DDS 줄(`DDSFormat`)이 함께 나온다.
     * @details 칸은 열거자, 공통 사실 `( 블록 폭, 블록 높이, 블록 바이트, 채널 수, 렌더 가능, 깊이, 실수 텍셀, sRGB, 색 공간 짝, 블록 압축 계열, 변형 DDS 번호 )`(`RHIFormatInfo` 의 칸 차례. 짝이 없으면 Unknown),
     *          DXGI 값, GL `( internalFormat, format, type )`, Vulkan 값, WebGPU `( 형식, 필요한 장치 기능 )` 이다. 없는 형식은 그 백엔드의 "없음" 값을 적는다(DXGI_FORMAT_UNKNOWN · 0 · VK_FORMAT_UNDEFINED · WGPUTextureFormat_Undefined).
     *          백엔드 칸은 그 백엔드의 표를 만드는 파일에서만 펼친다(`DXGIFormatRow.h` · `OpenGLRHIDeviceResources.cpp` · `VulkanRHIUtil.h` · `WebGPURHIUtil.h`) — 이 헤더는 네이티브 헤더를 include 하지 않는다.
     *          GL 칸의 `kGl…` · `OpenGLRHIDevice::kCompressed…` 는 glad 헤더에 없는 확장 값이고, WebGPU 칸의 `kNoFeature` 는 `WebGPURHIUtil` 의 "필요 없음" 이다.
     *          번호는 줄 차례다. 기존 형식의 번호를 바꾸지 않는다 — 새 형식은 끝에 잇는다(단위 테스트 `ListKeepsTheFormatNumbers` 가 본다). 언리얼 `GPixelFormats`(형식마다 블록 · 바이트 · 플랫폼 형식 한 줄)와 같은 모양이다.
     *          변형 DDS 번호는 `TextureImporter` 가 굽는 형식 변형의 DX10 머리 번호다(0 이면 `DDSFormat` 표가 손으로 적는다). ASTC 는 옛 dxgiformat.h 의 번호이고(https://docs.rs/crate/ddsfile/0.6.0/source/src/format/dxgi.rs),
     *          ETC2 · EAC 는 DXGI 에 없어 엔진이 1001~1004 로 정했다. GL ASTC 값은 https://registry.khronos.org/OpenGL/extensions/KHR/KHR_texture_compression_astc_hdr.txt ,
     *          WebGPU 이름은 https://raw.githubusercontent.com/webgpu-native/webgpu-headers/main/webgpu.h 이다.
     */
    // clang-format off
#define SW_RHI_FORMAT_LIST( X ) \
    X( R8G8B8A8_UNORM,        ( 1, 1,  4, 4, 1, 0, 0, 0, R8G8B8A8_UNORM_SRGB,   Raw,     0 ), DXGI_FORMAT_R8G8B8A8_UNORM,      ( GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE                         ), VK_FORMAT_R8G8B8A8_UNORM,            ( WGPUTextureFormat_RGBA8Unorm, kNoFeature                                     ) ) /* 8비트 RGBA 정규화 */ \
    X( B8G8R8A8_UNORM,        ( 1, 1,  4, 4, 1, 0, 0, 0, B8G8R8A8_UNORM_SRGB,   Raw,     0 ), DXGI_FORMAT_B8G8R8A8_UNORM,      ( GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE                         ), VK_FORMAT_B8G8R8A8_UNORM,            ( WGPUTextureFormat_BGRA8Unorm, kNoFeature                                     ) ) /* 8비트 BGRA 정규화(EngineConfig `_rhi._backBufferFormat` 이 `BGRA8` 이면 고르는 백버퍼 포맷) */ \
    X( R16G16B16A16_FLOAT,    ( 1, 1,  8, 4, 1, 0, 1, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R16G16B16A16_FLOAT,  ( GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT                          ), VK_FORMAT_R16G16B16A16_SFLOAT,       ( WGPUTextureFormat_RGBA16Float, kNoFeature                                    ) ) /* 16비트 부동소수점 RGBA(HDR) */ \
    X( D24_UNORM_S8_UINT,     ( 1, 1,  0, 2, 1, 1, 0, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_D24_UNORM_S8_UINT,   ( GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8 ), VK_FORMAT_D24_UNORM_S8_UINT,         ( WGPUTextureFormat_Depth24PlusStencil8, kNoFeature                            ) ) /* 24비트 깊이 + 8비트 스텐실 */ \
    X( R32G32B32_FLOAT,       ( 1, 1, 12, 3, 0, 0, 1, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R32G32B32_FLOAT,     ( GL_RGB32F, GL_RGB, GL_FLOAT                                 ), VK_FORMAT_R32G32B32_SFLOAT,          ( WGPUTextureFormat_Undefined, kNoFeature                                      ) ) /* 32비트 부동소수점 RGB(위치/노멀) */ \
    X( R32G32_FLOAT,          ( 1, 1,  8, 2, 1, 0, 1, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R32G32_FLOAT,        ( GL_RG32F, GL_RG, GL_FLOAT                                   ), VK_FORMAT_R32G32_SFLOAT,             ( WGPUTextureFormat_RG32Float, kNoFeature                                      ) ) /* 32비트 부동소수점 RG(UV) */ \
    X( R32_FLOAT,             ( 1, 1,  4, 1, 1, 0, 1, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R32_FLOAT,           ( GL_R32F, GL_RED, GL_FLOAT                                   ), VK_FORMAT_R32_SFLOAT,                ( WGPUTextureFormat_R32Float, kNoFeature                                       ) ) /* 32비트 단일 부동소수점 */ \
    X( Unknown,               ( 1, 1,  0, 0, 0, 0, 0, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_UNKNOWN,             ( 0, 0, 0                                                     ), VK_FORMAT_UNDEFINED,                ( WGPUTextureFormat_Undefined, kNoFeature                                      ) ) /* 첨부 없음. 뎁스를 쓰지 않는 패스의 PSO 가 "DSV 없음" 을 선언할 때 쓴다(DX12 는 PSO 뎁스 포맷이 UNKNOWN 일 때만 null DSV 를 허용한다) */ \
    /* 블록 압축(4x4 블록). 렌더 타깃으로 쓸 수 없고 샘플링 · 업로드 · 읽기만 된다. DDS 의 DXT1/3/5, BC4/5/6H/7 과 1:1 로 대응한다 */ \
    X( BC1_UNORM,             ( 4, 4,  8, 4, 0, 0, 0, 0, BC1_UNORM_SRGB,        BC,      0 ), DXGI_FORMAT_BC1_UNORM,           ( kGlCompressedRGBAS3tcDxt1, 0, 0                             ), VK_FORMAT_BC1_RGBA_UNORM_BLOCK,      ( WGPUTextureFormat_BC1RGBAUnorm, WGPUFeatureName_TextureCompressionBC         ) ) /* 8 B/블록, RGB + 1비트 알파 */ \
    X( BC2_UNORM,             ( 4, 4, 16, 4, 0, 0, 0, 0, BC2_UNORM_SRGB,        BC,      0 ), DXGI_FORMAT_BC2_UNORM,           ( kGlCompressedRGBAS3tcDxt3, 0, 0                             ), VK_FORMAT_BC2_UNORM_BLOCK,           ( WGPUTextureFormat_BC2RGBAUnorm, WGPUFeatureName_TextureCompressionBC         ) ) /* 16 B/블록, 명시 알파 */ \
    X( BC3_UNORM,             ( 4, 4, 16, 4, 0, 0, 0, 0, BC3_UNORM_SRGB,        BC,      0 ), DXGI_FORMAT_BC3_UNORM,           ( kGlCompressedRGBAS3tcDxt5, 0, 0                             ), VK_FORMAT_BC3_UNORM_BLOCK,           ( WGPUTextureFormat_BC3RGBAUnorm, WGPUFeatureName_TextureCompressionBC         ) ) /* 16 B/블록, 보간 알파 */ \
    X( BC4_UNORM,             ( 4, 4,  8, 1, 0, 0, 0, 0, Unknown,               BC,      0 ), DXGI_FORMAT_BC4_UNORM,           ( GL_COMPRESSED_RED_RGTC1, 0, 0                               ), VK_FORMAT_BC4_UNORM_BLOCK,           ( WGPUTextureFormat_BC4RUnorm, WGPUFeatureName_TextureCompressionBC            ) ) /* 8 B/블록, 단일 채널 */ \
    X( BC5_UNORM,             ( 4, 4, 16, 2, 0, 0, 0, 0, Unknown,               BC,      0 ), DXGI_FORMAT_BC5_UNORM,           ( kGlCompressedRgRgtc2, 0, 0                                  ), VK_FORMAT_BC5_UNORM_BLOCK,           ( WGPUTextureFormat_BC5RGUnorm, WGPUFeatureName_TextureCompressionBC           ) ) /* 16 B/블록, 2채널(노멀맵) */ \
    X( BC7_UNORM,             ( 4, 4, 16, 4, 0, 0, 0, 0, BC7_UNORM_SRGB,        BC,      0 ), DXGI_FORMAT_BC7_UNORM,           ( GL_COMPRESSED_RGBA_BPTC_UNORM, 0, 0                         ), VK_FORMAT_BC7_UNORM_BLOCK,           ( WGPUTextureFormat_BC7RGBAUnorm, WGPUFeatureName_TextureCompressionBC         ) ) /* 16 B/블록, 고품질 RGBA */ \
    X( BC6H_UF16,             ( 4, 4, 16, 3, 0, 0, 0, 0, Unknown,               BC,      0 ), DXGI_FORMAT_BC6H_UF16,           ( GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT, 0, 0                 ), VK_FORMAT_BC6H_UFLOAT_BLOCK,         ( WGPUTextureFormat_BC6HRGBUfloat, WGPUFeatureName_TextureCompressionBC        ) ) /* 16 B/블록, 부호 없는 HDR RGB(반정밀도) — `.hdr` 원본 임포트(하늘 · 환경광) */ \
    X( R8_UNORM,              ( 1, 1,  1, 1, 1, 0, 0, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R8_UNORM,            ( GL_R8, GL_RED, GL_UNSIGNED_BYTE                             ), VK_FORMAT_R8_UNORM,                  ( WGPUTextureFormat_R8Unorm, kNoFeature                                        ) ) /* 8비트 단일 채널 정규화(글리프 SDF 아틀라스 · 마스크). 셰이더는 `.r` 로 읽는다 */ \
    X( R16G16_SNORM,          ( 1, 1,  4, 2, 1, 0, 0, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R16G16_SNORM,        ( GL_RG16_SNORM, GL_RG, GL_SHORT                              ), VK_FORMAT_R16G16_SNORM,              ( WGPUTextureFormat_RG16Snorm, WGPUFeatureName_TextureFormatsTier1             ) ) /* 16비트 부호 있는 정규화 RG(4 B) — G버퍼 법선의 옥타헤드럴 좌표. 셰이더는 `.rg` 가 [-1, 1] 실수다. 컬러 첨부 지원은 Vulkan 필수 포맷이 아니라 장치 생성 때 조회한다 */ \
    /* 모바일 · 웹 블록 압축(ETC2 · EAC 는 4x4 블록, ASTC 는 4x4 · 6x6). 쿠킹한 형식 변형(`TextureFormatFamily`)만 쓴다. 장치 지원은 `IRHIDevice::supportsTextureFormat` 이 답한다 — DX11 · DX12 에는 없다 */ \
    X( ASTC_4x4_UNORM,        ( 4, 4, 16, 4, 0, 0, 0, 0, ASTC_4x4_UNORM_SRGB,   ASTC,  134 ), DXGI_FORMAT_UNKNOWN,             ( OpenGLRHIDevice::kCompressedRGBAASTC4x4, 0, 0         ), VK_FORMAT_ASTC_4x4_UNORM_BLOCK,      ( WGPUTextureFormat_ASTC4x4Unorm, WGPUFeatureName_TextureCompressionASTC       ) ) /* 16 B/블록, LDR RGBA */ \
    X( ETC2_RGBA8_UNORM,      ( 4, 4, 16, 4, 0, 0, 0, 0, ETC2_RGBA8_UNORM_SRGB, ETC2, 1001 ), DXGI_FORMAT_UNKNOWN,             ( OpenGLRHIDevice::kCompressedRGBA8ETC2EAC, 0, 0        ), VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, ( WGPUTextureFormat_ETC2RGBA8Unorm, WGPUFeatureName_TextureCompressionETC2     ) ) /* 16 B/블록, ETC2 RGB + EAC 알파 */ \
    X( EAC_R11_UNORM,         ( 4, 4,  8, 1, 0, 0, 0, 0, Unknown,               ETC2, 1002 ), DXGI_FORMAT_UNKNOWN,             ( OpenGLRHIDevice::kCompressedR11EAC, 0, 0              ), VK_FORMAT_EAC_R11_UNORM_BLOCK,       ( WGPUTextureFormat_EACR11Unorm, WGPUFeatureName_TextureCompressionETC2        ) ) /* 8 B/블록, 단일 채널 */ \
    X( EAC_RG11_UNORM,        ( 4, 4, 16, 2, 0, 0, 0, 0, Unknown,               ETC2, 1003 ), DXGI_FORMAT_UNKNOWN,             ( OpenGLRHIDevice::kCompressedRG11EAC, 0, 0             ), VK_FORMAT_EAC_R11G11_UNORM_BLOCK,    ( WGPUTextureFormat_EACRG11Unorm, WGPUFeatureName_TextureCompressionETC2       ) ) /* 16 B/블록, 2채널(노멀맵) */ \
    X( R32G32B32A32_FLOAT,    ( 1, 1, 16, 4, 0, 0, 1, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R32G32B32A32_FLOAT,  ( GL_RGBA32F, GL_RGBA, GL_FLOAT                               ), VK_FORMAT_R32G32B32A32_SFLOAT,       ( WGPUTextureFormat_RGBA32Float, kNoFeature                                    ) ) /* 32비트 부동소수점 RGBA(16 B). `R32G32B32_FLOAT` 텍스처를 그 형식이 없는 장치(모바일 Vulkan · WebGPU)에 올릴 때 펴는 형식이다(`Texture2D::expandToFourChannels`) */ \
    X( R16G16_FLOAT,          ( 1, 1,  4, 2, 1, 0, 1, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R16G16_FLOAT,        ( GL_RG16F, GL_RG, GL_HALF_FLOAT                              ), VK_FORMAT_R16G16_SFLOAT,             ( WGPUTextureFormat_RG16Float, kNoFeature                                      ) ) /* 16비트 부동소수점 RG(4 B) — 화면 속도(SceneVelocity) · 화면 왜곡 오프셋(SceneDistortion). 셰이더는 `.rg` 가 실수다 */ \
    X( R10G10B10A2_UNORM,     ( 1, 1,  4, 4, 1, 0, 0, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R10G10B10A2_UNORM,   ( GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV        ), VK_FORMAT_A2B10G10R10_UNORM_PACK32,  ( WGPUTextureFormat_RGB10A2Unorm, kNoFeature                                   ) ) /* 10비트 RGB + 2비트 알파 정규화(4 B) — HDR10 스왑체인 백버퍼(`RHIColorSpace::HDR10ST2084`). 비트 배치는 R 이 낮은 자리다 */ \
    /* sRGB 짝. 바이트는 짝과 같고 샘플러가 sRGB 에서 선형으로 풀어 읽는다. 색 공간은 텍스처마다 다른 값이라 형식이 나른다(임포트 규칙 `_bSRGB` 가 DDS 에 _SRGB 번호를 쓴다) — DXGI · Vulkan · WebGPU 의 형식별 sRGB 짝과 같은 모양이다 */ \
    X( R8G8B8A8_UNORM_SRGB,   ( 1, 1,  4, 4, 0, 0, 0, 1, R8G8B8A8_UNORM,        Raw,     0 ), DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, ( GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE                  ), VK_FORMAT_R8G8B8A8_SRGB,             ( WGPUTextureFormat_RGBA8UnormSrgb, kNoFeature                                 ) ) /* 8비트 RGBA, sRGB 부호화 */ \
    X( B8G8R8A8_UNORM_SRGB,   ( 1, 1,  4, 4, 0, 0, 0, 1, B8G8R8A8_UNORM,        Raw,     0 ), DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, ( GL_SRGB8_ALPHA8, GL_BGRA, GL_UNSIGNED_BYTE                  ), VK_FORMAT_B8G8R8A8_SRGB,             ( WGPUTextureFormat_BGRA8UnormSrgb, kNoFeature                                 ) ) /* 8비트 BGRA, sRGB 부호화 */ \
    X( BC1_UNORM_SRGB,        ( 4, 4,  8, 4, 0, 0, 0, 1, BC1_UNORM,             BC,      0 ), DXGI_FORMAT_BC1_UNORM_SRGB,      ( kGlCompressedSRGBAlphaS3tcDxt1, 0, 0                        ), VK_FORMAT_BC1_RGBA_SRGB_BLOCK,       ( WGPUTextureFormat_BC1RGBAUnormSrgb, WGPUFeatureName_TextureCompressionBC     ) ) /* BC1, sRGB 색 */ \
    X( BC2_UNORM_SRGB,        ( 4, 4, 16, 4, 0, 0, 0, 1, BC2_UNORM,             BC,      0 ), DXGI_FORMAT_BC2_UNORM_SRGB,      ( kGlCompressedSRGBAlphaS3tcDxt3, 0, 0                        ), VK_FORMAT_BC2_SRGB_BLOCK,            ( WGPUTextureFormat_BC2RGBAUnormSrgb, WGPUFeatureName_TextureCompressionBC     ) ) /* BC2, sRGB 색 */ \
    X( BC3_UNORM_SRGB,        ( 4, 4, 16, 4, 0, 0, 0, 1, BC3_UNORM,             BC,      0 ), DXGI_FORMAT_BC3_UNORM_SRGB,      ( kGlCompressedSRGBAlphaS3tcDxt5, 0, 0                        ), VK_FORMAT_BC3_SRGB_BLOCK,            ( WGPUTextureFormat_BC3RGBAUnormSrgb, WGPUFeatureName_TextureCompressionBC     ) ) /* BC3, sRGB 색 */ \
    X( BC7_UNORM_SRGB,        ( 4, 4, 16, 4, 0, 0, 0, 1, BC7_UNORM,             BC,      0 ), DXGI_FORMAT_BC7_UNORM_SRGB,      ( GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM, 0, 0                   ), VK_FORMAT_BC7_SRGB_BLOCK,            ( WGPUTextureFormat_BC7RGBAUnormSrgb, WGPUFeatureName_TextureCompressionBC     ) ) /* BC7, sRGB 색 */ \
    X( ASTC_4x4_UNORM_SRGB,   ( 4, 4, 16, 4, 0, 0, 0, 1, ASTC_4x4_UNORM,        ASTC,  135 ), DXGI_FORMAT_UNKNOWN,             ( OpenGLRHIDevice::kCompressedSRGB8Alpha8ASTC4x4, 0, 0  ), VK_FORMAT_ASTC_4x4_SRGB_BLOCK,       ( WGPUTextureFormat_ASTC4x4UnormSrgb, WGPUFeatureName_TextureCompressionASTC   ) ) /* ASTC 4x4 LDR, sRGB 색 */ \
    X( ETC2_RGBA8_UNORM_SRGB, ( 4, 4, 16, 4, 0, 0, 0, 1, ETC2_RGBA8_UNORM,      ETC2, 1004 ), DXGI_FORMAT_UNKNOWN,             ( OpenGLRHIDevice::kCompressedSRGB8Alpha8ETC2EAC, 0, 0  ), VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK,  ( WGPUTextureFormat_ETC2RGBA8UnormSrgb, WGPUFeatureName_TextureCompressionETC2 ) ) /* ETC2 RGB + EAC 알파, sRGB 색 */ \
    X( ASTC_6x6_UNORM,        ( 6, 6, 16, 4, 0, 0, 0, 0, ASTC_6x6_UNORM_SRGB,   ASTC,  150 ), DXGI_FORMAT_UNKNOWN,             ( OpenGLRHIDevice::kCompressedRGBAASTC6x6, 0, 0         ), VK_FORMAT_ASTC_6x6_UNORM_BLOCK,      ( WGPUTextureFormat_ASTC6x6Unorm, WGPUFeatureName_TextureCompressionASTC       ) ) /* 16 B/블록(3.56 bpp), LDR RGBA */ \
    X( ASTC_6x6_UNORM_SRGB,   ( 6, 6, 16, 4, 0, 0, 0, 1, ASTC_6x6_UNORM,        ASTC,  151 ), DXGI_FORMAT_UNKNOWN,             ( OpenGLRHIDevice::kCompressedSRGB8Alpha8ASTC6x6, 0, 0  ), VK_FORMAT_ASTC_6x6_SRGB_BLOCK,       ( WGPUTextureFormat_ASTC6x6UnormSrgb, WGPUFeatureName_TextureCompressionASTC   ) ) /* ASTC 6x6 LDR, sRGB 색 */ \
    X( R11G11B10_FLOAT,       ( 1, 1,  4, 3, 1, 0, 1, 0, Unknown,               Raw,     0 ), DXGI_FORMAT_R11G11B10_FLOAT,     ( GL_R11F_G11F_B10F, GL_RGB, GL_UNSIGNED_INT_10F_11F_11F_REV  ), VK_FORMAT_B10G11R11_UFLOAT_PACK32,   ( WGPUTextureFormat_RG11B10Ufloat, WGPUFeatureName_RG11B10UfloatRenderable     ) ) /* 부호 없는 실수 RGB(4 B, 알파 없음) — 좁은 HDR 색 첨부(`RenderPassAttachment::_compactFormat`). 비트 배치는 R 이 낮은 자리다 */
    // clang-format on

    /**
     * @enum RHIFormat
     * @brief 텍스처, 렌더 타깃, 픽셀 데이터의 포맷입니다(`SW_RHI_FORMAT_LIST`).
     */
    ENUM()
    enum class RHIFormat : uint32
    {
#define SW_RHI_FORMAT_ENUMERATOR( id, info, dxgi, gl, vulkan, wgpu ) id,
        SW_RHI_FORMAT_LIST( SW_RHI_FORMAT_ENUMERATOR )
#undef SW_RHI_FORMAT_ENUMERATOR
        Count, ///< 형식 수(공통 · 백엔드 형식 표 `EnumArray::makeKeyed` 의 크기)
    };

    /**
     * @enum RHIColorSpace
     * @brief 스왑체인이 화면에 내는 색 공간입니다. 백버퍼 포맷은 이 값에서 정한다(`RHISwapChainDesc::getFormatFor` — 둘을 따로 받지 않아 맞지 않는 짝을 만들 수 없다).
     * @details 화면 출력 설정(`DisplayOutputDesc::_colorSpace` · `-gv_displayOutput`)도 이 값을 그대로 든다. 능력 비트는 `RHICapabilities::makeColorSpaceBit` 다.
     *          DXGI `DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709` · `G2084_NONE_P2020` · `G10_NONE_P709`, Vulkan `VK_COLOR_SPACE_SRGB_NONLINEAR_KHR` · `HDR10_ST2084_EXT` · `EXTENDED_SRGB_LINEAR_EXT` 자리다.
     */
    ENUM()
    enum class RHIColorSpace : uint8
    {
        SRGBNonLinear,      ///< sRGB 비선형(지금 그림) — 백버퍼는 EngineConfig `_rhi._backBufferFormat`(RGBA8 · BGRA8)
        HDR10ST2084,        ///< BT.2020 원색 + PQ(ST 2084) — 백버퍼 R10G10B10A2_UNORM
        ExtendedSRGBLinear, ///< scRGB(선형 Rec.709, 1.0 = 80 nits) — 백버퍼 R16G16B16A16_FLOAT
        Count,              ///< 색 공간 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum RHIQueueType
     * @brief 패스가 도는 GPU 큐입니다. 파이프라인 XML 의 `_queue` 가 이 이름을 적습니다(언리얼 `ERDGPassFlags::AsyncCompute` 자리).
     * @details AsyncCompute 는 능력 `RHICapabilities::_bAsyncCompute` 가 있는 백엔드에서만 따로 돈다. 없으면 그래픽스 큐에서 같은 순서로 돈다(능력 표가 정한 길).
     */
    ENUM()
    enum class RHIQueueType : uint8
    {
        Graphics,     ///< 그래픽스(DIRECT) 큐입니다. 기본값입니다.
        AsyncCompute, ///< 비동기 컴퓨트 큐입니다. 컴퓨트만 기록할 수 있습니다(드로우 · 렌더 타깃 상태 없음).
    };

    /**
     * @enum RHIBufferUsage
     * @brief 범용 GPU 버퍼의 용도 플래그입니다(createBuffer).
     */
    ENUM( Flags )
    enum class RHIBufferUsage : uint8
    {
        None            = 0,
        Vertex          = BitUtil::bit( 0 ),
        Index           = BitUtil::bit( 1 ),
        Constant        = BitUtil::bit( 2 ),
        Structured      = BitUtil::bit( 3 ),
        UnorderedAccess = BitUtil::bit( 4 ),
        ShaderResource  = BitUtil::bit( 5 ),
        IndirectArgs    = BitUtil::bit( 6 ),
        Raw             = BitUtil::bit( 7 ), ///< 바이트 주소 / RAW UAV (DX11 DRAWINDIRECT_ARGS 호환)
    };

    /**
     * @enum RHIBufferState
     * @brief transitionBuffer 배리어에 쓰는 논리 버퍼 상태입니다.
     */
    ENUM()
    enum class RHIBufferState : uint32
    {
        Common,
        ShaderResource,
        UnorderedAccess,
        IndirectArgument,
        CopyDestination,
        VertexOrConstant,
        Index,
        CopySource, ///< `IRHICommandList::copyBufferToReadback` 의 원본. 복사가 끝나면 쓰던 상태로 되돌린다
        Count,      ///< 상태 수. 백엔드의 상태 표(`EnumArray::makeKeyed`) 크기를 맞춘다
    };

    /**
     * @enum RHITextureState
     * @brief `IRHICommandList::transitionTextures` 가 텍스처를 옮길 논리 상태입니다. 뜻은 같은 이름의 단일 함수(`prepareTextureFor*`)와 같다.
     */
    ENUM()
    enum class RHITextureState : uint8
    {
        ShaderResource,  ///< 샘플링(`transitionTextureToShaderRead`) — 깊이면 깊이 읽기 전용
        RenderTarget,    ///< 컬러 또는 깊이 첨부(`transitionTextureToRenderTarget`) — `kRHIBackBufferTexture` 는 스왑체인, 핸들 0 은 오류
        UnorderedAccess, ///< 컴퓨트 RW 텍스처(`transitionTextureToUnorderedAccess`)
        Count,           ///< 상태 수. 백엔드의 상태 표(`EnumArray::makeKeyed`) 크기를 맞춘다
    };

    /**
     * @enum RHIPrimitiveTopology
     * @brief 프리미티브 토폴로지입니다.
     */
    ENUM()
    enum class RHIPrimitiveTopology
    {
        TriangleList, ///< 삼각형 리스트
        LineList,     ///< 선 리스트
        PointList,    ///< 점 리스트
        PatchList3,   ///< 제어점 셋의 패치 리스트(헐 · 도메인 스테이지가 있는 파이프라인)
        Count,        ///< 토폴로지 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum RHIRenderPassLoadOp
     * @brief 렌더 패스를 시작할 때 첨부를 어떻게 읽을지 정합니다.
     */
    ENUM()
    enum class RHIRenderPassLoadOp : uint32
    {
        Clear,    ///< 기존 데이터를 지운다.
        Load,     ///< 기존 데이터를 유지한다.
        DontCare, ///< 이전 내용을 무시한다(최적화).
        Count,    ///< 동작 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum RHIRenderPassStoreOp
     * @brief 렌더 패스를 마칠 때 첨부를 어떻게 저장할지 정합니다.
     * @details `DontCare` 는 내용을 보장하지 않겠다는 약속이다. DX12 · Vulkan 은 실제로 버리고, DX11 · GL 은 할 일이 없어 그대로 둔다 — 읽는 패스가 없을 때만 적을 수 있다(`RenderPipelineAsset::validate`).
     */
    ENUM()
    enum class RHIRenderPassStoreOp : uint32
    {
        Store,    ///< 최종 결과를 메모리에 저장한다.
        DontCare, ///< 결과를 보존하지 않는다.
        Count,    ///< 동작 수(백엔드 변환 표의 크기)
    };

    /**
     * @enum RHITextureDimension
     * @brief 텍스처의 형태입니다. 세 가지 모두 2D 면(slice)을 겹친 것이고, 면 수와 셰이더가 보는 뷰만 다릅니다.
     *        D3D 의 Texture2D + ArraySize, TEXTURECUBE 와 같으며, 그래서 텍스처를 만드는 함수는 `createTexture` 하나입니다.
     * @details 면 하나는 렌더 패스의 타깃(`RHIRenderPassInfo::_arrColorTargetSlice`, `_depthTargetSlice`)이 될 수 있고, 업로드와
     *          읽기도 면 단위로 한다(`RHITextureUploadDesc::_arraySlice`, `submitTextureReadback` 의 slice). 셰이더에 바인딩하는
     *          bindless 등록은 아직 Texture2D 만 받는다. 배열이나 큐브 뷰를 읽는 셰이더 테이블이 생기면 넓힌다(점광 그림자).
     */
    ENUM()
    enum class RHITextureDimension : uint8
    {
        Texture2D = 0,  ///< 면 하나
        Texture2DArray, ///< 면 `_arraySize` 개
        TextureCube,    ///< 면 6개(+X, −X, +Y, −Y, +Z, −Z 순서이며 D3D, Vulkan, GL 과 같다)
    };

    /**
     * @enum RHISubmitResult
     * @brief 전송 제출 함수의 결과입니다.
     */
    ENUM()
    enum class RHISubmitResult : uint8
    {
        /// 검사에 걸렸거나 이 요청은 어떤 상황에서도 받을 수 없다(포맷, 범위, 데이터 크기, 잘못된 핸들, 스테이징 링과 단독 버퍼 총량 상한보다 큰 요청, 장치 손실). 이유는 로그에 있다. 다시 시도하지 않는다.
        Rejected = 0,
        Accepted = 1, ///< 받았다. 소스 메모리는 이미 복사됐다. 티켓이 유효하다.
                      /// 지금은 스테이징이 모자라지만 GPU 가 진행하면 받을 수 있다. 기다리지 않고 돌아왔으니 호출자가 다음 프레임에 다시 제출한다. 티켓은 무효다. 다시 시도해도 영원히 안 되는 요청은 `Rejected` 다.
        Busy     = 2,
    };

    /** @brief 열쇠가 없는 `RHIRejectedRequestCache` 의 열쇠입니다. 거절은 `reset`(장치를 놓을 때)까지 남습니다. */
    struct RHIRejectedRequestNoKey
    {
        constexpr bool operator==( const RHIRejectedRequestNoKey& ) const { return true; }
    };

    /**
     * @class RHIRejectedRequestCache
     * @brief 자원 만들기 결과(`RHISubmitResult`)의 거절을 열쇠와 함께 기억해, 같은 열쇠로 다시 만들지 않게 합니다. @p TKey 는 `==` 로 견주는 열쇠(크기 등)입니다.
     * @details 같은 요청은 다시 내도 거절된다. 만들기 실패(`ensureCapacity` 가 false)도 `Rejected` 로 적는다. 프레임마다 스스로 다시 부르는 쪽(HZB · 쿠키 아틀라스)이
     *          `canAttempt` 로 같은 열쇠의 거절을 건너뛴다. `Busy` 를 다시 내는 일은 `RHIBusyRetry` 몫이다(한 형식에 두 일을 두면 한쪽 기록을 아무도 읽지 않는다).
     *          상용 엔진은 자원 만들기 실패를 대개 치명 오류로 멈춰 같은 형식을 따로 두지 않는다. 헤더 포함 상한 때문에 결과 열거 곁(이 헤더)에 둔다.
     */
    template <typename TKey = RHIRejectedRequestNoKey>
    class RHIRejectedRequestCache
    {
    public:
        /** @brief 결과 하나를 적습니다. `Rejected` 만 기억하고, `Accepted` 는 앞서 적은 거절을 지우지 않습니다. */
        void record( RHISubmitResult result, const TKey& key = TKey{} )
        {
            if ( result != RHISubmitResult::Rejected )
                return;
            _rejectedKey = key;
            _bRejected   = SW_TRUE;
        }
        /** @brief @p key 로 시도해도 되면 true 입니다. 같은 열쇠로 거절됐으면 false 입니다. */
        [[nodiscard]] bool canAttempt( const TKey& key = TKey{} ) const { return _bRejected == SW_FALSE || ( _rejectedKey == key ) == false; }
        /** @brief 모두 지웁니다(장치를 놓을 때). */
        void reset() { *this = RHIRejectedRequestCache{}; }

    private:
        TKey  _rejectedKey{};
        uint8 _bRejected{ SW_FALSE };
    };

    /**
     * @class RHIBusyRetry
     * @brief 업로드 결과(`RHISubmitResult`)의 `Busy` 를 기억해 다음 갱신에 다시 내게 합니다. 집합이 바뀔 때만 올리는 쪽(구간 풀)이 갱신 머리에서 `consumeRetry` 로 묻는다.
     * @details `Rejected` 는 기억하지 않는다 — 다시 내도 거절되고, 다시 꾸리면 프레임마다 버퍼를 새로 만든다.
     */
    class RHIBusyRetry
    {
    public:
        /** @brief 결과 하나를 적습니다. `Busy` 만 기억합니다(갱신 한 번이 결과를 여럿 낸다). */
        void record( RHISubmitResult result )
        {
            if ( result == RHISubmitResult::Busy )
                _bRetryPending = SW_TRUE;
        }
        /** @brief `Busy` 로 미룬 일이 있으면 true 를 돌려주고 표시를 지웁니다. */
        [[nodiscard]] bool consumeRetry()
        {
            const bool bPending = _bRetryPending != SW_FALSE;
            _bRetryPending      = SW_FALSE;
            return bPending;
        }
        /** @brief 표시를 지웁니다(장치를 놓을 때). */
        void reset() { _bRetryPending = SW_FALSE; }

        /**
         * @brief 결과 여럿을 한 결과로 모읍니다. 하나라도 거절이면 `Rejected`, 아니면 하나라도 `Busy` 면 `Busy` 입니다.
         * @details 열거 값(Rejected 0 · Accepted 1 · Busy 2)의 차례는 나쁜 정도가 아니라서 크기로 견주지 않는다.
         */
        [[nodiscard]] static constexpr RHISubmitResult mergeSubmitResults( RHISubmitResult lhs, RHISubmitResult rhs )
        {
            if ( lhs == RHISubmitResult::Rejected || rhs == RHISubmitResult::Rejected )
                return RHISubmitResult::Rejected;
            if ( lhs == RHISubmitResult::Busy || rhs == RHISubmitResult::Busy )
                return RHISubmitResult::Busy;
            return RHISubmitResult::Accepted;
        }

    private:
        uint8 _bRetryPending{ SW_FALSE };
    };
} // namespace sw
