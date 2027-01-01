/**
 * @file WebGPUShaderContainer.h
 * @brief WebGPU 셰이더 바이너리(`.wgsl`) 꾸러미입니다 — DXC 가 낸 SPIR-V 와 Tint 가 옮긴 WGSL 을 함께 담습니다.
 * @details SPIR-V 를 남기는 까닭: 엔진의 리플렉션(머티리얼 패킹 · 정점 입력 · 바인딩 검사)은 SPIR-V 를 읽는다. WGSL 리플렉션을 따로 두면 같은 사실을 두 벌로 읽는다.
 *          WGSL 은 장치가 셰이더 모듈로 받는 글이다. 언리얼도 WebGPU 용 셰이더를 SPIR-V 를 거쳐 만들고 리플렉션을 SPIR-V 에서 뽑는다(기억).
 *          배치: `[FormatDesc 머리 'SWGS' · 판][u32 SPIR-V 바이트 수][SPIR-V][u32 WGSL 바이트 수][WGSL]` — 모두 리틀 엔디언.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"

#include "Engine/Base/FormatDesc.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief WebGPU 셰이더 꾸러미를 짓고 읽습니다. 쿠커(ShaderCompiler)와 WebGPU 백엔드 · 리플렉션이 함께 씁니다. */
    struct SW_API WebGPUShaderContainer
    {
        /**
         * @brief WGSL 이 선언한 그룹 0 바인딩 하나입니다(번호와 선언 형식). WebGPU 백엔드가 명시 바인드 그룹 레이아웃 항목으로 옮긴다.
         * @details 레이아웃은 장치가 검증하는 WGSL 선언과 맞아야 해서 이 글에서 읽는다. 엔진 리플렉션(SPIR-V)은 텍스처 차원 · 표본 형식 · 저장 텍셀 형식을 내지 않는다.
         *          장치 없이 테스트하도록 WebGPU 형식(webgpu.h)을 쓰지 않는다.
         */
        struct Binding
        {
            /** @brief 선언의 종류입니다. */
            ENUM()
            enum class Type : uint8
            {
                UniformBuffer,         ///< `var<uniform>`
                StorageBuffer,         ///< `var<storage, read_write>`
                ReadOnlyStorageBuffer, ///< `var<storage, read>` · `var<storage>`
                Sampler,               ///< `sampler`
                ComparisonSampler,     ///< `sampler_comparison`
                Texture,               ///< `texture_1d<T>` … `texture_multisampled_2d<T>`
                DepthTexture,          ///< `texture_depth_*`
                StorageTexture,        ///< `texture_storage_*<format, access>`
            };
            /** @brief 텍스처 표본의 스칼라 형식(`T`)입니다. */
            ENUM()
            enum class SampleType : uint8
            {
                Float,       ///< f32
                SignedInt,   ///< i32
                UnsignedInt, ///< u32
            };
            /** @brief 텍스처 뷰 차원입니다. */
            ENUM()
            enum class Dimension : uint8
            {
                D1,
                D2,
                D2Array,
                Cube,
                CubeArray,
                D3,
            };
            /** @brief 저장 텍스처 접근입니다. */
            ENUM()
            enum class Access : uint8
            {
                Read,
                Write,
                ReadWrite,
            };

            uint32      _binding{ 0 };
            Type        _type{ Type::UniformBuffer };
            SampleType  _sampleType{ SampleType::Float };
            Dimension   _dimension{ Dimension::D2 };
            Access      _access{ Access::Read };
            uint8       _bMultisample{ SW_FALSE };
            string_view _texelFormat{}; ///< 저장 텍스처의 텍셀 형식 이름(`rgba16float`). 읽은 WGSL 글을 가리킨다 — 그 글이 살아 있는 동안만 쓴다
        };

        /** @brief 배치가 바뀌면 판을 올린다(쿠킹 지문이 바이트를 섞어 옛 꾸러미는 다시 굽는다). */
        static constexpr FormatDesc kFormat{ "SWGS" };

        /** @brief @p spirv 와 @p wgsl 을 한 꾸러미로 묶어 @p outBytes 를 채웁니다. */
        static void pack( vector_reference<const uint8> spirv, string_view wgsl, vector<uint8>& outBytes );
        /** @brief 꾸러미 안의 SPIR-V 를 돌려줍니다(복사하지 않는다 — @p bytes 가 살아 있는 동안만 쓴다). 꾸러미가 아니거나 깨졌으면 false 입니다. */
        [[nodiscard]] static bool tryGetSPIRV( vector_reference<const uint8> bytes, vector_reference<const uint8>& outSPIRV );
        /** @brief 꾸러미 안의 WGSL 글을 돌려줍니다(@p bytes 를 가리킨다). 꾸러미가 아니거나 깨졌으면 false 입니다. */
        [[nodiscard]] static bool tryGetWgsl( vector_reference<const uint8> bytes, string_view& outWgsl );
        /**
         * @brief WGSL 글이 선언한 그룹 0 의 바인딩을 모읍니다(`@group(0) @binding(N) var… name : type;`, 번호 오름차순 · 중복 없음).
         * @details 셰이더가 실제로 쓰는 바인딩만 그룹에 든다. 바인드 그룹은 그 번호마다 정확히 한 항목이어야 하고, Tint 는 쓰지 않는 자원을 내보내지 않으므로
         *          이 목록이 곧 레이아웃의 항목이다. 번호 뒤의 선언을 읽지 못하면(모르는 형식) 오류다. 레이아웃을 짐작해 짓지 않는다.
         */
        [[nodiscard]] static expected<void> collectBindings( string_view wgsl, vector<Binding>& outListBinding );
        /**
         * @brief 읽고 쓰는 저장 텍스처가 r32 형식인지 봅니다. 다른 형식이면 바인딩 번호와 형식을 적은 오류입니다.
         * @details WebGPU 는 `read-write` 를 r32float · r32sint · r32uint 에만 준다(https://www.w3.org/TR/webgpu/#plain-color-formats). 그 밖은 선택 기능(`texture-formats-tier2`)이라 쓰지 않는다.
         *          쿠킹이 부른다 — 장치의 거절은 처리되지 않은 오류로만 와서 그 패스가 조용히 빠진다.
         */
        [[nodiscard]] static expected<void> validateStorageAccess( string_view wgsl );
    };
} // namespace sw
