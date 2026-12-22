/**
 * @file RenderPassInputSignature.h
 * @brief 풀스크린 패스 타입이 읽는 입력의 역할입니다. 로드 시점 검증과 프레임 실행이 같은 테이블을 봅니다.
 * @details 선언이 곧 바인딩이 되려면 "이 패스 타입은 어떤 역할의 입력을 읽는가"가 한 곳에 있어야 합니다. 역할과
 *          계약의 구조는 이 파일에, 타입마다의 계약은 패스 종류 테이블(`RenderPassKindInfo::_inputContract`)에 있습니다.
 *          계약이 없으면 XML 이 선언한 입력을 아무도 바인딩하지 않아도 오류 없이 지나가고, 그 입력을 만드는 패스(SSAO 등)만 헛돕니다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/EngineSharedPch.h"

namespace sw
{
    enum class RenderPassKind : uint32; // 정의는 RenderGraphPassDesc.h — 패스 종류를 값으로만 받으므로 에셋 헤더(파이프라인 XML 구조)를 끌지 않는다
    // 정의는 ShaderBindingSlots.h(셰이더 칸 계약). 렌더 확장 계약(IRenderExtension.h)이 이 헤더를 거쳐 게임 타깃에 닿으므로 셰이더 칸 헤더를 끌지 않는다(게임 타깃 가드).
    enum class EngineTextureRole : uint8;
} // namespace sw

namespace sw
{
    // 첨부가 패스 안에서 맡는 역할은 엔진 텍스처 칸 역할(`EngineTextureRole`, ShaderBindingSlots.h)이다. 첨부 이름은 파이프라인이 정하고(LitColor, BloomColor …)
    // 역할은 패스가 정한다 — 같은 첨부가 Bloom 에서는 SourceColor 이고 Transparent 에서는 렌더 타깃이다. 칸 역할 가운데 프레임이 스스로 거는 것
    // (LightCookieAtlas · AutoExposure · ColorGradingLUT · ColorGradingLUTBlend · BloomDirtMask · SurfaceDeform · RainOcclusion)은 첨부 역할이 아니다(`tryParseAttachmentRole` 이 받지 않는다).
    // 언리얼 FSceneTextures 처럼 칸 하나에 이름 하나라 렌더러와 RHI 가 같은 열거형을 본다.

    /** @brief 역할의 셰이더 이름을 반환합니다. `g_<Name>Index` 의 `<Name>` 이자 FrameResourceRegistry 의 키입니다. Invalid · 칸 밖 값은 "Invalid" 입니다. */
    SW_API const utf8* getEngineTextureRoleName( EngineTextureRole role );

    /** @brief 첨부 역할 이름(`getEngineTextureRoleName` 의 문자열, Invalid · 프레임이 거는 칸 제외)을 역할로 읽습니다. 모르는 이름이면 false 입니다. */
    [[nodiscard]] SW_API bool tryParseAttachmentRole( string_view roleName, EngineTextureRole& outRole );
    /** @brief 첨부가 맡을 수 있는 역할(`tryParseAttachmentRole` 이 받는 역할)이면 true 입니다. 칸 밖 값은 false 입니다. */
    [[nodiscard]] SW_API bool isAttachmentRole( EngineTextureRole role );
    /**
     * @brief 셰이더 상수가 엔진 텍스처의 bindless 번호 칸(`shaderslot::tryParseBindlessIndexField`)이고 첨부가 그 역할을 맡을 수 있으면 역할을 읽습니다. 아니면 false 입니다.
     * @details 런타임 PSO 검사(`FramePSOManager`)와 쿠커(`ShaderBatchCooker`)가 같은 선언으로 셰이더 리플렉션을 읽는다.
     */
    [[nodiscard]] SW_API bool tryParseRoleIndexVariable( string_view variableName, EngineTextureRole& outRole );

    /**
     * @struct RenderPassInputSignature
     * @brief 패스 타입 하나가 읽는 역할 목록입니다. 필수가 빠지면 검증 오류이고, 목록에 없는 역할을 선언해도 오류입니다.
     * @details 패스 타입마다의 계약은 `RenderPassKindInfo::_inputContract` 에 있습니다.
     */
    struct SW_API RenderPassInputSignature
    {
        static constexpr uint32 kMaxRole = 8; ///< 디퍼드 조명이 G버퍼 넷(알베도 · 노멀 · 머티리얼 · 사용자 칸) + 깊이를 필수로 읽고, 포워드 불투명이 선택 입력 여덟(그림자 둘 · 접촉 그림자 · DBuffer 셋 · 구름 그림자 · AO)을 읽는다

        EngineTextureRole _arrRequired[kMaxRole]{};
        uint32            _requiredCount{ 0 };
        EngineTextureRole _arrOptional[kMaxRole]{};
        uint32            _optionalCount{ 0 };

        /** @brief 이 역할을 읽는지(필수 또는 선택) 확인합니다. */
        bool hasRole( EngineTextureRole role ) const;
        /** @brief 이 역할이 필수 입력인지 확인합니다. */
        bool isRequired( EngineTextureRole role ) const;

        /** @brief 필수 · 선택 역할의 비트 집합입니다(비트 = 역할 값). 표의 계약은 칸 역할만 적어 64 비트 안이다(표 검사가 상수 평가에서 부른다). */
        constexpr uint64 getRoleMask() const
        {
            uint64 mask = 0;
            for ( uint32 index = 0; index < _requiredCount; ++index )
            {
                mask |= EnumUtil::bit<uint64>( _arrRequired[index] );
            }
            for ( uint32 index = 0; index < _optionalCount; ++index )
            {
                mask |= EnumUtil::bit<uint64>( _arrOptional[index] );
            }
            return mask;
        }

        /**
         * @brief 풀스크린 패스 타입의 입력 계약을 반환합니다(`RenderPassKindInfo` 의 항목). 메시 패스(Shadow, GBuffer, ForwardOpaque, Transparent …)는 nullptr 입니다.
         * @details 메시 패스의 입력은 지오메트리 드로우가 정하고(그림자, 인스턴스, 머티리얼), 선언은 그래프 순서용입니다.
         */
        [[nodiscard]] static const RenderPassInputSignature* find( RenderPassKind type );
    };
} // namespace sw
