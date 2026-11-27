/**
 * @file RenderPassInputSignature.h
 * @brief 풀스크린 패스 타입이 읽는 입력의 역할입니다. 로드 시점 검증과 프레임 실행이 같은 테이블을 봅니다.
 * @details 선언이 곧 바인딩이 되려면 "이 패스 타입은 어떤 역할의 입력을 읽는가"가 한 곳에 있어야 합니다. 역할과
 *          계약의 구조는 이 파일에, 타입마다의 계약은 패스 종류 테이블(`RenderPassKindInfo::_inputContract`)에 있습니다.
 *          계약이 없으면 XML 이 선언한 입력을 아무도 바인딩하지 않아도 오류 없이 지나가고, 그 입력을 만드는 패스(SSAO 등)만 헛돕니다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Foundation/Foundation.h"

namespace sw
{
    enum class RenderPassKind : uint32; // 정의는 RenderGraphPassDesc.h — 패스 종류를 값으로만 받으므로 에셋 헤더(파이프라인 XML 구조)를 끌지 않는다
} // namespace sw

namespace sw
{
    /**
     * @enum RenderPassInputRole
     * @brief 첨부가 패스 안에서 맡는 역할입니다. 셰이더는 역할 이름(`g_<Role>Index`)으로 읽습니다.
     * @details 첨부 이름은 파이프라인이 정하고(LitColor, BloomColor …) 역할은 패스가 정합니다. 같은
     *          첨부가 Bloom 에서는 SourceColor 이고 Transparent 에서는 렌더 타깃입니다.
     */
    enum class RenderPassInputRole : uint8
    {
        Invalid = 0,
        SourceColor,      ///< 이 패스가 가공할 컬러 (직전 패스의 출력). 패스당 하나.
        SceneDepth,       ///< 씬 깊이 (깊이 포맷 첨부 전부)
        GBufferAlbedo,    ///< G버퍼 알베도
        GBufferNormal,    ///< G버퍼 노멀
        ShadowMap,        ///< 그림자 깊이
        AmbientOcclusion, ///< SSAO 결과 (AOColor)
        BloomBright,      ///< 반해상도 블룸의 밝은 부분(BloomDownsample 패스 출력). Bloom 패스가 있으면 업샘플해 더하고, 없으면 원본에서 직접 구한다.
        GBufferMaterial,  ///< G버퍼 머티리얼 칸(r 금속도, g 거칠기 — binding.hlsli SurfaceOutput::encodeGbufferMaterial)
        SceneColorCopy,   ///< 반투명 앞에 떠 둔 장면 색 사본(SceneColorCopy 패스의 출력). 물의 굴절이 읽는다(`g_SceneColorCopyIndex`) — 반투명이 그리는 장면 색 자체는 읽으며 쓸 수 없어서다.
        SceneDepthCopy,   ///< 반투명 앞에 떠 둔 장면 깊이 사본(SceneDepthCopy 패스의 출력, R32 실수). 물의 화면 공간 두께가 읽는다(`g_SceneDepthCopyIndex`) — 반투명 패스는 장면 깊이를 깊이 붙임으로 쥐고 있어 샘플할 수 없어서다.
        /**
         * 화면 속도(SceneVelocity, R16G16 실수 — 이번 화면 UV 에서 지난 화면 UV 를 뺀 값). 깊이를 쓰는 불투명 지오메트리 패스가 출력으로 쓰고(`RenderPassTraitFlag::kWritesVelocity`),
         * TAA · 모션 블러가 읽는다(`g_VelocityIndex`). 그리지 않은 픽셀(하늘)은 클리어 0 이고 읽는 쪽이 깊이 1 로 가려 카메라 재투영을 쓴다.
         */
        Velocity,
        /**
         * 화면 왜곡 오프셋(SceneDistortion, R16G16 실수 — 화면 UV 오프셋, 클리어 0). 왜곡 누적 패스(`RenderPassKind::Distortion`)가 쓰고 왜곡 적용 패스가 읽는다(`g_DistortionIndex`).
         */
        Distortion,
        ContactShadow,       ///< 접촉 그림자 마스크(ContactShadow 패스의 출력, 채널 넷 = 빛 넷). 조명이 빛의 채널(`GPULight::_extra.z`)을 곱한다(`g_ContactShadowIndex`) — 없으면 1(가림 없음).
        GBufferCustomData,   ///< G버퍼 사용자 칸 — 셰이딩 모델 번호마다의 값(shading_model_ids.hlsli 표). 디퍼드 조명이 읽는다(`g_GBufferCustomDataIndex`)
        LocalShadowMap,      ///< 점광 · 스폿 그림자 아틀라스(방향광 `ShadowMap` 과 다른 텍스처 — 감사 RN-4). 깊이로 거는 그림자 패스는 점광 · 스폿 타일을 그리고, 조명이 `g_LocalShadowMapIndex` 로 읽는다
        VelocityNeighborMax, ///< 모션 블러 이웃 최대 속도(MotionBlurNeighborMax 패스 출력, 16² 픽셀 타일마다 UV 속도). 모션 블러가 흐리는 방향이다(`g_VelocityNeighborMaxIndex`)
        /**
         * DBuffer 데칼 색(Decal 패스 출력 RGBA8 — rgb 덮인 색의 합, a 남은 비율, 클리어 (0, 0, 0, 1)). 베이스 패스(G버퍼 · 포워드 불투명)가 표면을 셰이딩하기 전에 섞는다(`g_DBufferAIndex`).
         * 언리얼 DBufferA 와 같은 자리다. 데칼이 없는 뷰는 출력이 없어 걸지 않는다 — 셰이더의 기본값 (0, 0, 0, 1)이 곧 "덮지 않음" 이다.
         */
        DBufferA,
        DBufferB,             ///< DBuffer 데칼 노멀(rgb 덮인 월드 노멀 × 0.5 + 0.5 의 합, a 남은 비율 — 언리얼 DBufferB). `g_DBufferBIndex`
        DBufferC,             ///< DBuffer 데칼 거칠기 · 금속도(r · g 덮인 값의 합, a 남은 비율 — 언리얼 DBufferC). `g_DBufferCIndex`
        SkyClouds,            ///< 볼륨 구름(VolumetricClouds 패스의 저해상도 출력: 산란 rgb, 불투명도 a). 스카이 패스가 하늘 위에 얹는다(`g_SkyCloudsIndex`). 없으면 구름이 없다
        SkyTransmittance,     ///< 대기 전달률 LUT(SkyTransmittanceLUT 패스 출력, 첨부 SkyTransmittanceLUT). 대기 LUT 패스 · 스카이 패스가 읽는다(`g_SkyTransmittanceIndex`)
        SkyView,              ///< 하늘 보기 LUT(SkyViewLUT 패스 출력, 첨부 SkyViewLUT). 스카이 패스가 읽는다(`g_SkyViewIndex`). 다중 산란 LUT 는 LUT 패스끼리만 읽어 원본(SourceColor) 역할로 건다
        SkyAerialPerspective, ///< 공중 원근 LUT(SkyAerialPerspective 패스 출력, 첨부 SkyAerialPerspectiveLUT). 안개 패스가 장면 위에 덮는다(`g_SkyAerialPerspectiveIndex`). 없으면 공중 원근이 없다
        CloudShadow,          ///< 구름 그림자 맵(CloudShadow 패스 출력, 첨부 CloudShadowMap). 조명이 방향광에 곱한다(`g_CloudShadowIndex`). 없으면 1(그늘 없음)
        FogVolume,            ///< 볼륨 안개의 누적 froxel(VolumetricFogIntegrate 출력: 조각 끝까지의 산란 rgb, 투과율 a). 안개 패스가 읽는다(`g_FogVolumeIndex`). 없으면 평범한 안개다
        Count,
    };

    /** @brief 역할의 셰이더 이름을 반환합니다. `g_<Name>Index` 의 `<Name>` 이자 FrameResourceRegistry 의 키입니다. */
    SW_API const utf8* getRenderPassInputRoleName( RenderPassInputRole role );

    /** @brief 역할 이름(`getRenderPassInputRoleName` 의 문자열, Invalid 제외)을 역할로 읽습니다. 모르는 이름이면 false 입니다. */
    [[nodiscard]] bool tryParseRenderPassInputRole( string_view roleName, RenderPassInputRole& outRole );
    /**
     * @brief 셰이더 상수 이름 `g_<Role>Index`(엔진 PassCB 의 역할 텍스처 번호)가 가리키는 역할을 읽습니다. 그 꼴이 아니거나 모르는 역할이면 false 입니다.
     * @details 런타임 PSO 검사(`FramePSOManager`)와 쿠커(`ShaderCookDriver`)가 같은 규칙으로 셰이더 리플렉션을 읽는다.
     */
    [[nodiscard]] SW_API bool tryParseRoleIndexVariable( string_view variableName, RenderPassInputRole& outRole );

    /**
     * @brief 첨부의 역할을 정합니다. 첨부가 선언한 역할(`RenderPassAttachment::_role`)이 먼저입니다.
     * @details 선언이 없거나 모르는 문자열이면(검증이 오류로 알립니다) 고정 역할 이름(GBufferAlbedo, GBufferNormal, GBufferMaterial, GBufferCustomData, AOColor, BloomBright, SceneColorCopy, SceneDepthCopy)은 그 역할,
     *          그 밖의 깊이 포맷은 SceneDepth, 나머지 컬러는 SourceColor 입니다. 그림자 역할(ShadowMap · LocalShadowMap)은 이름으로 짐작하지 않는다 — 첨부가 `_role` 로 적는다(검증 `PassShadowDepthRole`).
     */
    RenderPassInputRole resolveRenderPassInputRole( string_view attachmentName, bool bDepthFormat, string_view declaredRole );

    /**
     * @struct RenderPassInputSignature
     * @brief 패스 타입 하나가 읽는 역할 목록입니다. 필수가 빠지면 검증 오류이고, 목록에 없는 역할을 선언해도 오류입니다.
     * @details 패스 타입마다의 계약은 `RenderPassKindInfo::_inputContract` 에 있습니다.
     */
    struct SW_API RenderPassInputSignature
    {
        static constexpr uint32 kMaxRole = 7; ///< 디퍼드 조명이 G버퍼 넷(알베도 · 노멀 · 머티리얼 · 사용자 칸) + 깊이를 필수로 읽고, 포워드 불투명이 선택 입력 일곱(그림자 둘 · 접촉 그림자 · DBuffer 셋 · 구름 그림자)을 읽는다

        RenderPassInputRole _arrRequired[kMaxRole]{};
        uint32              _requiredCount{ 0 };
        RenderPassInputRole _arrOptional[kMaxRole]{};
        uint32              _optionalCount{ 0 };

        /** @brief 이 역할을 읽는지(필수 또는 선택) 확인합니다. */
        bool hasRole( RenderPassInputRole role ) const;

        /**
         * @brief 풀스크린 패스 타입의 입력 계약을 반환합니다(`RenderPassKindInfo` 의 항목). 메시 패스(Shadow, GBuffer, ForwardOpaque, Transparent …)는 nullptr 입니다.
         * @details 메시 패스의 입력은 지오메트리 드로우가 정하고(그림자, 인스턴스, 머티리얼), 선언은 그래프 순서용입니다.
         */
        [[nodiscard]] static const RenderPassInputSignature* find( RenderPassKind type );
    };
} // namespace sw
