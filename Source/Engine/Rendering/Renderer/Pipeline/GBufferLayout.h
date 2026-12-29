/**
 * @file GBufferLayout.h
 * @brief G버퍼 명세 한 벌(판 번호 있음) — 첨부마다 이름 · 역할 · 포맷 · 클리어 값 · 채널의 뜻과 인코딩. C++ 패스 계약(PSO 포맷), 파이프라인 XML 검증, 디버그 표시(렌더 타깃 창의 값 풀이)가 이 표 하나를 읽는다.
 * @details 셰이더 쪽 쓰기(`SurfaceOutput::pack`, binding_output.hlsli)와 읽기(`PassTexture::loadGbuffer*`, binding_texture.hlsli)는 HLSL 이라 이 표를 include 하지 못한다.
 *          그래서 셰이더는 같은 판 번호(`SW_GBUFFER_LAYOUT_VERSION`, binding_output.hlsli)를 적고 단위 테스트(`GBufferLayoutTest`)가 두 번호를 맞춘다 — 한쪽만 바꾸면 테스트가 진다.
 *          언리얼의 GBuffer 정의(`FGBufferInfo` · ShadingModelID · CustomData)와 같은 자리다. 바꾸려면 이 표의 판을 올리고 셰이더 · 검증 · 표시를 함께 바꾼다.
 *          지금 판(`kVersion`): 알베도 알파 = 셰이딩 모델 번호(0 = 그리지 않음), 머티리얼 = 금속도 · 거칠기 · 반사율 · 가림, 화면 속도(SceneVelocity, R16G16_FLOAT) SV_TARGET3,
 *          사용자 칸 RGBA8 한 장 SV_TARGET4(번호마다의 뜻 — shading_model_ids.hlsli), 장면 색(LitColor, 자체 발광) SV_TARGET5. 대역폭: 1080p 에서 RGBA8 한 장 = 프레임당 쓰기 · 읽기 약 16 MB 더.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"

#include "shared/surface/shading_model_ids.hlsli"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief G버퍼 채널 하나의 인코딩입니다. 디버그 표시가 이것으로 값을 풉니다. */
    ENUM()
    enum class GBufferChannelType : uint8
    {
        Unused,       ///< 쓰지 않는다(0)
        Unorm,        ///< 0 .. 1 값 그대로(알베도 · 금속도 · 거칠기)
        OctahedralU,  ///< 월드 노멀의 옥타헤드럴 좌표 u(-1 .. 1, 다음 채널이 v)
        OctahedralV,  ///< 월드 노멀의 옥타헤드럴 좌표 v
        ShadingModel, ///< 셰이딩 모델 번호(번호 / 255 — `ShadingModelID`). 0 은 그리지 않은 픽셀
        Float,        ///< 저장한 값 그대로(HDR 장면 색 · 발광)
        VelocityU,    ///< 화면 속도 u(이번 UV - 지난 UV, 다음 채널이 v). 클리어 0 은 "움직임 없음" 이다
        VelocityV,    ///< 화면 속도 v
    };

    /** @brief 풀어낸 값 하나입니다(디버그 표시가 줄 하나로 보인다). */
    struct GBufferDecodedValue
    {
        const utf8* _pName{};
        float3      _value;
        uint32      _componentCount{}; ///< 1 이면 `_value._x` 만, 3 이면 벡터
    };

    /**
     * @struct GBufferLayout
     * @brief G버퍼 명세입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    struct SW_API GBufferLayout
    {
        REFLECT_BODY( DevReflect );
        /** @brief G버퍼 첨부 하나입니다. 순서는 MRT 슬롯(SV_TARGET0 ..) 순서입니다. */
        struct AttachmentDesc
        {
            /** @brief 채널 하나입니다. */
            struct ChannelDesc
            {
                const utf8*        _pMeaning;
                GBufferChannelType _type;
            };

            const utf8*       _pName{}; ///< 파이프라인 XML 의 첨부 이름이자 입력 역할 이름
            EngineTextureRole _role{ EngineTextureRole::Invalid };
            RHIFormat         _format{ RHIFormat::Unknown };
            float4            _clearColor;
            ChannelDesc       _arrChannel[4]{};
            uint32            _channelCount{};
            uint8             _bPipelineClear{}; ///< 1 이면 클리어 값은 파이프라인의 것이다(장면 색 — 배경색). 0 이면 표의 클리어 값이어야 한다
        };

        /**
         * @brief 명세의 판입니다. 첨부 · 채널 · 인코딩이 바뀌면 올리고 binding_output.hlsli 의 `SW_GBUFFER_LAYOUT_VERSION` 도 같이 올린다.
         * @details 셰이딩 모델 번호 · 반사율 · 머티리얼 가림 · 모델별 사용자 칸 · 발광(장면 색에 미리 적는다)에 화면 속도(SceneVelocity)를 더한 여섯 MRT 다.
         *          언리얼 G버퍼의 ShadingModelID · Specular · AO · CustomData 와 베이스 패스의 속도 출력(r.VelocityOutputPass=1)과 같은 자리다.
         */
        static constexpr uint32 kVersion = 0;
        /** @brief 첨부 수입니다(G버퍼 패스의 MRT 수). */
        static constexpr uint32 kAttachmentCount = 6;
        /** @brief 화면 속도 첨부의 MRT 슬롯입니다. 포워드 불투명 패스도 같은 첨부 · 포맷을 둘째 컬러 출력으로 쓴다. */
        static constexpr uint32 kVelocitySlot = 3;

        /** @brief 알베도 첨부의 이름입니다. 조명 타일 분류가 이 첨부의 크기를 읽는다. */
        static constexpr const utf8* kAlbedoName = "GBufferAlbedo";
        /** @brief 장면 색 첨부의 이름입니다. 디퍼드 조명 결과가 쌓이는 첨부라 반사 프로브 캡처가 이것을 읽는다. */
        static constexpr const utf8* kLitColorName = "LitColor";

        // clang-format off
        static constexpr AttachmentDesc kArrAttachment[kAttachmentCount] = {
            { kAlbedoName,       EngineTextureRole::GBufferAlbedo,   RHIFormat::R8G8B8A8_UNORM, float4{ 0.0f, 0.0f, 0.0f, 0.0f },
              { { "Albedo R", GBufferChannelType::Unorm }, { "Albedo G", GBufferChannelType::Unorm }, { "Albedo B", GBufferChannelType::Unorm }, { "Shading model", GBufferChannelType::ShadingModel } }, 4, SW_FALSE },
            { "GBufferNormal",   EngineTextureRole::GBufferNormal,   RHIFormat::R16G16_SNORM,   float4{ 0.0f, 0.0f, 0.0f, 0.0f },
              { { "Normal u", GBufferChannelType::OctahedralU }, { "Normal v", GBufferChannelType::OctahedralV }, { "", GBufferChannelType::Unused }, { "", GBufferChannelType::Unused } }, 2, SW_FALSE },
            { "GBufferMaterial", EngineTextureRole::GBufferMaterial, RHIFormat::R8G8B8A8_UNORM, float4{ 0.0f, 0.0f, 0.0f, 0.0f },
              { { "Metallic", GBufferChannelType::Unorm }, { "Roughness", GBufferChannelType::Unorm }, { "Specular", GBufferChannelType::Unorm }, { "Material AO", GBufferChannelType::Unorm } }, 4, SW_FALSE },
            { "SceneVelocity",   EngineTextureRole::Velocity,        RHIFormat::R16G16_FLOAT,   float4{ 0.0f, 0.0f, 0.0f, 0.0f },
              { { "Velocity u", GBufferChannelType::VelocityU }, { "Velocity v", GBufferChannelType::VelocityV }, { "", GBufferChannelType::Unused }, { "", GBufferChannelType::Unused } }, 2, SW_FALSE },
            { "GBufferCustomData", EngineTextureRole::GBufferCustomData, RHIFormat::R8G8B8A8_UNORM, float4{ 0.0f, 0.0f, 0.0f, 0.0f },
              { { "Custom r (per shading model)", GBufferChannelType::Unorm }, { "Custom g", GBufferChannelType::Unorm }, { "Custom b", GBufferChannelType::Unorm }, { "Custom a", GBufferChannelType::Unorm } }, 4, SW_FALSE },
            { kLitColorName,     EngineTextureRole::SourceColor,     RHIFormat::R16G16B16A16_FLOAT, float4{ 0.0f, 0.0f, 0.0f, 0.0f },
              { { "Scene R (emissive + lit)", GBufferChannelType::Float }, { "Scene G", GBufferChannelType::Float }, { "Scene B", GBufferChannelType::Float }, { "", GBufferChannelType::Unused } }, 3, SW_TRUE },
        };
        // clang-format on

        static_assert( kArrAttachment[kVelocitySlot]._role == EngineTextureRole::Velocity, "화면 속도는 G버퍼의 넷째 슬롯이다(셰이더 SurfaceOutput 의 SV_TARGET3)" );

        /** @brief 이름의 첨부 명세입니다. G버퍼 첨부가 아니면 nullptr 입니다. */
        static const AttachmentDesc* findAttachment( string_view name );
        /**
         * @brief 첨부 @p desc 에서 읽은 텍셀 @p raw(포맷대로 푼 float4)를 뜻 있는 값으로 풉니다 — 노멀은 옥타헤드럴을 풀어 단위 벡터, 셰이딩 모델은 번호(이름은 값 줄의 이름)입니다.
         * @details 셰이더 읽기와 같은 식이다(`OctahedralNormal::decodeOctant` — 셰이더 `Octahedral::decode` 와 같다). 먼저 출력 목록을 비운다.
         */
        static void decodeTexel( const AttachmentDesc& desc, const float4& raw, vector<GBufferDecodedValue>& outListValue );

    private:
        /** @brief 번호의 이름입니다(디버그 표시). 빈 값 · 표 밖 번호는 표 밖이라고 적은 글입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static const utf8* getShadingModelName( optional<ShadingModelID> id );
        /** @brief 칸 값을 번호로(셰이더와 같은 글 `ShadingMath::decodeShadingModel` — 위 채널 비트는 버린다). 표 밖 값이면 비어 있습니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static optional<ShadingModelID> decodeShadingModel( float32 encoded );
    };
} // namespace sw
