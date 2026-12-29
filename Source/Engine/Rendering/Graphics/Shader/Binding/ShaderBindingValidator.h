/**
 * @file ShaderBindingValidator.h
 * @brief 쿠킹된 셰이더의 리플렉션이 바인딩 계약(binding_slots.hlsli)과 맞는지 검사합니다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

namespace sw
{
    struct ShaderReservedBinding;
    enum class RHIBackend : uint32;

    /// @brief 계약 위반 하나입니다. 어느 리소스가 어떻게 어긋났는지 담습니다.
    struct SW_API ShaderBindingValidator
    {
        string _resource; ///< 리소스 이름(없으면 빈 문자열)
        string _message;  ///< 사람이 읽는 설명(기대값과 실제값 포함)

        /**
         * @brief 한 스테이지의 리플렉션을 계약과 대조합니다.
         * @details 백엔드 불일치는 대개 "셰이더가 선언한 위치 ≠ 엔진이 바인딩하는 위치" 이고 어느 쪽도 오류를 내지 않아 그림으로만 드러난다. 그래서 리플렉션을 얻는 자리에서 표와 견준다.
         * @param reflection 바이트코드 리플렉션 결과
         * @param targetFormat 어느 백엔드용 바이너리인가. 같은 HLSL 도 백엔드마다 기대 위치가 다릅니다
         * @param shaderSource 셰이더 소스 에셋 경로(`ShaderSourceID::str`). 셰이더마다의 표 줄(루트 상수 크기)을 찾는다. 소스가 없는 합성 리플렉션(테스트)은 빈 값이다
         * @param shaderLabel 로그용 이름(경로 등)
         * @param pOutListIssue 위반 목록을 받을 곳(선택)
         * @return 위반 수입니다. 0 이면 계약과 일치합니다. 위반은 SW_LOG_ERROR 로도 남깁니다.
         */
        static uint32 validate( const ShaderReflectionData& reflection, RHIBackend targetFormat, string_view shaderSource, string_view shaderLabel,
                                vector<ShaderBindingValidator>* pOutListIssue = nullptr );

        /**
         * @brief 형식 @p targetFormat 의 셰이더 단계 하나가 쓸 수 있는 텍스처 단위 수입니다(`Config/Build/CookContract.json` 의 stage_texture_unit_limit).
         * @return 텍스처가 고정 칸이 아닌 백엔드(bindless 배열 · 기기마다 다른 한도)면 없음입니다.
         */
        static optional<uint32> findStageTextureUnitLimit( RHIBackend targetFormat );
        /** @brief 형식 @p targetFormat 의 셰이더 단계 하나가 선언해도 되는 저장 버퍼 수입니다(`stage_storage_buffer_limit`). 장치 하한이 넉넉한 백엔드면 없음입니다. */
        static optional<uint32> findStageStorageBufferLimit( RHIBackend targetFormat );

        /// @brief 계약 테이블입니다. 예약 리소스 모두를 담습니다(테스트와 문서용).
        static const vector<ShaderReservedBinding>& getReservedBindings();

        /** @brief GL 이 보고한 프래그먼트 · 결합 텍스처 유닛 수로 이 백엔드를 쓸 수 있는지 봅니다(OpenGLRHIDevice 초기화 — 단위 테스트가 같은 함수를 부른다). */
        [[nodiscard]] static constexpr shaderslot::gl::TextureUnitCheck validateTextureUnits( int32 maxFragmentTextureUnit, int32 maxCombinedTextureUnit )
        {
            if ( maxCombinedTextureUnit < static_cast<int32>( shaderslot::gl::kCombinedTextureUnitCount ) )
                return shaderslot::gl::TextureUnitCheck::Combined;
            if ( maxFragmentTextureUnit < static_cast<int32>( shaderslot::gl::kFragmentTextureUnitBudget ) )
                return shaderslot::gl::TextureUnitCheck::Fragment;
            return shaderslot::gl::TextureUnitCheck::None;
        }
    };

    /// @brief 예약 리소스가 한 백엔드에서 있어야 할 위치입니다. `_bDeclared == false` 면 그 백엔드에는 선언 자체가 없어야 합니다.
    struct ShaderReservedLocation
    {
        uint32 _space{ 0 }; ///< DX: register space / Vulkan: descriptor set / GL: 항상 0
        uint32 _bind{ 0 };  ///< DX: register 번호 / Vulkan: binding / GL: binding(UBO, 텍스처 유닛, SSBO)
        bool   _bDeclared{ false };
    };

    /**
     * @brief 예약 리소스 하나의 계약 위치입니다. 백엔드별로 "어디에 있어야 하는가"를 담습니다.
     * @details 값은 모두 ShaderBindingSlots.h(= binding_slots.hlsli)에서 옵니다. 네이티브 bindless(DX12/Vulkan)는
     *          종류별 무제한 배열 번호(= DX12 space = Vulkan binding)이고, 에뮬(DX11/GL)은 register 슬롯입니다.
     */
    struct ShaderReservedBinding
    {
        string                 _name; ///< 리소스 이름(칸 번호를 붙인 이름은 표가 지어 든다)
        ShaderBindingType      _type{ ShaderBindingType::Unknown };
        ShaderReservedLocation _dx11;
        ShaderReservedLocation _dx12;
        ShaderReservedLocation _vulkan;
        ShaderReservedLocation _opengl;
    };
} // namespace sw
