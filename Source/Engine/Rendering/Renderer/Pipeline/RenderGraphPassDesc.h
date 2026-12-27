/**
 * @file RenderGraphPassDesc.h
 * @brief 파이프라인 XML 과 렌더 패스 XML 이 함께 쓰는 패스 종류 · 첨부 · 패스 노드 서술을 정의합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineSharedPCH.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RHIAttachmentOps;
    struct RHICapabilities;
    struct ShaderSourceAsset;
    struct EngineDefaultAssets;
    struct RenderPassShaderSelection;
    struct ShaderVariableInfo;
    enum class RenderPassEngineResource : uint8;

    /**
     * @enum RenderPassKind
     * @brief 파이프라인 XML 의 `_type` 이 가리키는 패스 종류입니다.
     * @details 디스패치와 PSO 생성이 같은 값을 본다. 주의: 두 곳이 각자 문자열을 비교하면 받아 주는 표기가 갈려,
     *          디스패치는 되는데 PSO 는 desc 를 찾지 못하고 기본 포맷으로 만들어진다. 리플렉션이
     *          문자열과 값의 변환을 제공하므로 파서도 검증도 이 테이블만 보면 된다.
     * @note 이름은 널리 쓰이는 표기 하나로 통일한다. 아직 개발 중이라 여러 표기를
     *       받아 줄 이유가 없고, 표기가 갈리는 순간 "어느 쪽으로 적었나" 를 매번 확인해야 한다.
     *       XML 에 적히는 철자가 곧 열거자 이름이고, 여기에 없는 표기는 읽기 오류다. 적지 않으면 Invalid 로 남아 RenderPipelineAsset::validate 가 잡는다.
     * @note 이름을 바꾸면 XML 을 새 이름으로 다시 쓴다. `ENUM( ValueAlias = "Old:New" )` 는 실제 게임 데이터가 생겨
     *       다시 쓸 수 없게 된 뒤에 쓰는 수단이다.
     */
    ENUM()
    enum class RenderPassKind : uint32
    {
        Invalid = 0, ///< 알 수 없는 표기이며 검증에서 오류로 보고한다.

        Shadow,
        DepthPrepass,
        ForwardOpaque,
        GBuffer,
        Lighting,
        Transparent,
        SSAO,
        Bloom,
        /**
         * @brief 블룸 피라미드의 다운 단계입니다(post_bloom.hlsl 의 `SW_PASS_BLOOM_DOWNSAMPLE`). 첫 단계는 원본에서 밝은 부분(문턱 · 무릎 · 세기)을 `BloomBright` 에 구한다.
         *        XML 퍼뮤테이션 `SW_BLOOM_PYRAMID_DOWN=1` 단계는 앞 단계를 13 탭 필터(Jimenez 2014)로 반씩 줄인다. 앞 단계는 원본 역할로 걸린다(둘째 단계의 `BloomBright` 는 `_listInputRole` 로).
         */
        BloomDownsample,
        /**
         * @brief 블룸 피라미드의 업 단계입니다(post_bloom.hlsl 의 `SW_PASS_BLOOM_UPSAMPLE`). 아래 단계(원본 역할)를 9 탭 텐트로 키워 이 단계에 산란(`g_BloomParams.w`)만큼 섞는다.
         * @details 섞기는 출력 블렌드(XML `_blendPreset="Premultiplied"`)가 한다. 셰이더가 (텐트 × 산란, 산란)을 내면 블렌드 결과가 lerp(이 단계, 텐트, 산란)이다(유니티 URP 블룸 Scatter 와 같은 식).
         *        그래서 업 단계는 다운 단계가 쓴 첨부에 제자리로 쓰고 입력은 하나다. 마지막 업 단계가 `BloomBright` 에 쓰고 합성(Bloom · Present)이 그것을 읽는다.
         */
        BloomUpsample,
        Outline,
        TAA,
        Tonemap,
        Present,
        /// @brief 인버티드 헐(inverted hull, 뒤집은 껍질) 외곽선입니다. 씬 메시 중 퍼뮤테이션에 `MATERIAL_OUTLINE` 이 있는 배치만 노멀 방향으로 부풀려 앞면을 컬링해 그립니다(toon.hlsl).
        MeshOutline,
        /**
         * @brief 메시 외곽선 껍질의 깊이만 단일 샘플 장면 깊이에 씁니다. 외곽선을 멀티샘플에 그리는 파이프라인이 `MeshOutline` 뒤에 선언합니다.
         * @details 멀티샘플 깊이는 셰이더가 읽지 못하고 푸는 길도 없다. 이 패스가 없으면 안개 · 피사계 심도 · 후처리 머티리얼 · 반투명이 외곽선 자리에서 배경의 깊이를 본다.
         */
        MeshOutlineDepth,
        /**
         * @brief 하늘(`SkyComponent`)입니다. 불투명 패스 뒤 · 반투명 앞에 풀스크린 삼각형을 깊이 1 에 그려, 아무것도 그리지 않은 곳(깊이 클리어 1)만 칠합니다(sky.hlsl).
         *        깊이는 테스트만 하고(LessEqual) 쓰지 않으므로 `_depthAttachment` 가 있어야 합니다(검증). 씬에 하늘이 없으면 그리지 않습니다(배경은 클리어 색).
         */
        Sky,
        /**
         * @brief 화면 2D(UI, 월드 글자)를 주 시점 출력(백버퍼, 게임 뷰 RT, 스크린샷 캡처)에 기존 내용을 유지한 채(Load) 그립니다. Present(톤맵) 뒤에 두고,
         *        Swapchain 을 쓰는 마지막 패스여야 합니다(검증). 추가 뷰에서는 그리지 않습니다(UI 는 주 시점에만 있습니다).
         */
        Canvas,
        /**
         * @brief 디퍼드에서 G버퍼로 나타낼 수 없는 머티리얼(퍼뮤테이션에 `MATERIAL_FORWARD_ONLY` — 툰의 계단 · 림 · 맷캡)만 포워드 셰이딩으로 그리는 불투명 패스입니다.
         *        G버퍼 패스는 그 배치를 빼므로 조명 패스 뒤에 두고 같은 장면 깊이를 테스트 · 쓰기 합니다(유니티 URP 디퍼드의 `UniversalForwardOnly` 패스와 같은 자리).
         */
        ForwardOnlyOpaque,
        /**
         * @brief 피사계 심도입니다. HDR 색(`SourceColor`)과 장면 깊이(`SceneDepth`)를 읽어 초점면에서 먼 픽셀을 착란원 반지름만큼 흐린 같은 형식의 색을 냅니다(depth_of_field.hlsl).
         *        렌즈 값은 뷰 카메라의 `DepthOfFieldSettings` 이고 엔진 상수 `g_CameraLens` 로 받습니다. 조리개 0 · 직교 · 후처리를 끈 뷰는 패스를 기록하지 않고
         *        출력 이름이 원본을 가리킵니다(`RenderPassTraitFlag::kBypassesToSource` — 출력 타깃도 처음 켜질 때 만듭니다). 디퍼드는 TAA 와 Tonemap 사이, 포워드는 후처리 체인(Present) 앞에 둡니다.
         */
        DepthOfField,
        /**
         * @brief 모션 블러입니다. 불투명 지오메트리 패스가 쓴 화면 속도(Velocity 역할 입력 — 물체마다 지난 월드 행렬 · 스킨 위치)를 따라 원본을 섞습니다(motion_blur.hlsl).
         *        그리지 않은 픽셀(하늘)은 깊이로 복원한 월드 위치를 지난 프레임 뷰-투영(`g_PrevViewProj`)으로 다시 투영한 카메라 속도다.
         *        사용자 설정 `graphics.motionBlur`(`gv_motionBlur`)를 끄거나 후처리를 끈 뷰, 컷, 카메라와 물체가 모두 서 있는 프레임(속도가 모두 0)은
         *        피사계 심도와 같이 패스를 기록하지 않고 출력 이름이 원본을 가리킵니다(`kBypassesToSource`).
         *        디퍼드는 피사계 심도와 Tonemap 사이에, 포워드는 피사계 심도와 후처리 체인(Present) 사이에 둡니다.
         */
        MotionBlur,
        /**
         * @brief 인스턴스 강조 외곽선입니다(highlight_outline.hlsl). 강조 방식이 Outline 인 인스턴스(`GPUInstance::_highlight`)만 뒤집은 껍질로 깊이 테스트해 그립니다.
         *        상호작용 대상의 외곽선(언리얼 CustomDepth + 외곽선 후처리, 유니티 Render Objects 의 자리)이며 불투명 패스 뒤에 둡니다.
         */
        HighlightOutline,
        /** @brief 감각 모드 외곽선입니다. 강조 방식이 Sense 인 인스턴스만 깊이 테스트 없이 그려 벽 너머에서도 보입니다(반투명 뒤, 톤맵 앞에 둡니다). */
        HighlightSense,
        /**
         * @brief 가려진 실루엣의 마스크입니다. 실루엣(OccludedFill · OccludedOutline) 인스턴스가 보이는 픽셀에 장면 깊이의 스텐실 비트를 세운다(색은 쓰지 않는다).
         *        언리얼 CustomDepth 의 자기 가림 판정 자리이고 `HighlightOccluded` 바로 앞에 둔다.
         */
        HighlightOccludedMask,
        /** @brief 가려진 실루엣입니다. 장면 깊이보다 뒤(깊이 비교 Greater)이면서 마스크 비트가 없는 픽셀만 단색 · 외곽선으로 칠한다(유니티 URP Render Objects 의 ZTest Greater 자리). */
        HighlightOccluded,
        /**
         * @brief 높이 · 거리 지수 안개입니다(fog.hlsl). 장면 깊이로 시선 위 광학 두께를 구해 선언한 컬러 출력 위에 블렌드(프리멀티플라이: 안개색 × 불투명도 + 장면 × (1 - 불투명도))합니다 —
         *        그래서 입력은 장면 깊이뿐이고 출력은 앞 패스가 칠한 색 첨부입니다(복사 첨부를 따로 두지 않는다). 불투명 · 하늘 · 반투명 뒤, 후처리 앞에 둡니다.
         *        씬에 안개(`FogComponent` · 물속)가 없거나 후처리를 끈 뷰 · 표면 값 보기에서는 그리지 않습니다(전용 실행: `FrameRecorder::executeFogPass`).
         *        볼륨 안개를 켠 씬은 볼륨(froxel 누적, `RenderPassKind::VolumetricFogIntegrate` 출력)의 산란과 투과율을 같은 블렌드로 더합니다.
         */
        Fog,
        /**
         * @brief 장면 색 사본입니다. 원본 색(`SourceColor`)을 선언한 컬러 출력(`SceneColorCopy` 역할)으로 그대로 복사합니다 — 셰이더 · PSO 가 없습니다(`FrameRecorder::executeSceneColorCopyPass`).
         *        반투명 패스는 장면 색에 섞으며 쓰므로 그 색을 읽을 수 없다. 반투명 패스가 이 출력을 같은 역할의 입력으로 선언하면 물의 굴절이 읽습니다(`g_SceneColorCopyIndex`).
         *        하늘 뒤 · 반투명 앞에 둡니다(언리얼의 Scene Color 사본 · 유니티 URP 의 Opaque Texture 와 같은 자리).
         *        원본이 멀티샘플 첨부(`RenderPassAttachment::_sampleCount`)면 같은 복사가 샘플을 평균 내 단일 샘플 출력에 풉니다(리졸브). 멀티샘플을 읽는 길은 이 패스뿐이라 한 파이프라인에 여럿 둘 수 있습니다.
         */
        SceneColorCopy,
        /**
         * @brief 장면 깊이 사본입니다. 장면 깊이(`SceneDepth`)를 선언한 R32 실수 컬러 출력(`SceneDepthCopy` 역할)으로 풀스크린 셰이더(scene_depth_copy.hlsl)가 텍셀 그대로 옮깁니다.
         *        반투명 패스는 장면 깊이를 깊이 붙임으로 쥐고 있어 읽을 수 없다(백엔드마다 읽기 전용 깊이 + SRV 상태를 보장하지 못한다). 반투명 패스가 이 출력을 같은 역할의 입력으로 선언하면
         *        물의 화면 공간 두께(`g_SceneDepthCopyIndex`)가 읽습니다. 반투명 앞에 둡니다(언리얼의 Scene Depth 사본 · 유니티 URP 의 Depth Texture 와 같은 자리).
         */
        SceneDepthCopy,
        /**
         * @brief 화면 왜곡 누적입니다. 반투명 배치 중 머티리얼에 `MATERIAL_DISTORTION` 이 있는 것만 머티리얼 셰이더의 왜곡 훅(`computeMaterialDistortion`)으로 그려
         *        화면 UV 오프셋을 선언한 R16G16 실수 출력(`Distortion` 역할, 클리어 0)에 더한다(가산 블렌드 — 겹친 왜곡이 합쳐진다). 장면 깊이로 테스트만 한다(가려진 왜곡은 없다).
         *        씬에 왜곡 배치가 없으면 기록하지 않는다(`GPUScene::hasDistortionBatches` — 쓰지 않을 때 비용이 없다). 언리얼 Distortion 패스 · 유니티 왜곡과 같은 자리다.
         */
        Distortion,
        /**
         * @brief 화면 왜곡 적용입니다. 장면 색 사본(`SceneColorCopy` 역할)을 왜곡 오프셋(`Distortion` 역할)만큼 비껴 읽어 선언한 컬러 출력(장면 색)에 쓴다(distortion_apply.hlsl).
         *        비껴 읽은 자리의 깊이가 이 픽셀보다 가까우면(앞의 물체) 끌어오지 않는다. 왜곡 누적과 같은 조건으로 돌지 않는다 — 출력이 곧 왜곡 없는 장면 색이라 그대로 둔다(안개와 같은 전용 실행).
         */
        DistortionApply,
        /**
         * @brief 순서 무관 반투명(가중 혼합, McGuire · Bavoil 2013)의 누적입니다. 머티리얼에 `MATERIAL_ORDER_INDEPENDENT` 가 있는 반투명 배치만 정렬 없이 두 컬러 출력에 더한다:
         *        첫째는 rgb 에 무게를 곱한 색의 합 · a 에 투과율의 곱, 둘째는 무게의 합이다. 깊이는 테스트만 한다.
         * @details 두 출력의 블렌드가 같아(색은 더하고 알파는 곱한다) 타깃마다 다른 블렌드가 없는 GPU 에서도 돈다. 평균 색을 장면 색에 섞는 것은 뒤의 `Fullscreen` 패스(weighted_transparent_resolve.hlsl)다.
         *        이 패스가 있는 파이프라인의 정렬 반투명 패스는 `_excludedMaterialDefine` 으로 같은 배치를 뺀다(로드 검증). 그런 배치가 없는 씬은 기록하지 않는다. 언리얼 Order Independent Transparency 와 같은 자리다.
         */
        WeightedTransparent,
        /**
         * @brief 화면 공간 반사입니다(screen_space_reflection.hlsl). G버퍼 노멀로 반사한 광선을 장면 깊이에 대고 나아가 맞은 자리의 장면 색 사본(`SceneColorCopy`)을 읽어
         *        선언한 컬러 출력(장면 색) 위에 프리멀티플라이 블렌드합니다 — 안개와 같은 모양이라 출력이 장면 색 그대로이고 반투명이 그 위에 그린다. 디퍼드에서 하늘 · 사본 뒤, 반투명 앞에 둡니다.
         *        뷰의 후처리 값 `_screenSpaceReflectionIntensity` 가 0 이거나 후처리를 끈 뷰 · 표면 값 보기에서는 그리지 않습니다(전용 실행: `FrameRecorder::executeScreenSpaceReflectionPass`).
         *        끄는 길이 "원본을 가리킴"(`kBypassesToSource`)이 아닌 까닭: 그 길은 출력을 그 패스만 써야 하는데(로드 검증 3-6), 반투명이 같은 장면 색에 그려야 한다.
         */
        ScreenSpaceReflection,
        /**
         * @brief 접촉 그림자입니다(contact_shadow.hlsl). 장면 깊이에서 복원한 점마다 접촉 그림자를 켠 빛(`LightShadowSettings::_contactShadowLength`, 넷까지) 쪽으로 화면 공간에서 짧게 걸어
         *        깊이 버퍼에 가리는 것이 있으면 그 빛의 채널을 0 으로 쓴다(언리얼 Contact Shadows · 유니티 HDRP Contact Shadows 와 같은 자리). 그림자 맵 텍셀보다 작은 가림(발치 · 틈)을 잡는다.
         *        출력은 RGBA 첨부 하나(채널 = 빛, `FrameShadowData::populateContactShadows`)이고 조명(Lighting) · 포워드 불투명이 선택 입력(`ContactShadow` 역할)으로 읽는다.
         *        켠 빛이 없거나 후처리를 끈 뷰는 패스를 기록하지 않고 출력이 없다(`kOmittedWhenOff` — 읽는 쪽은 1). 장면 깊이를 다 쓴 뒤(디퍼드 G버퍼 · 포워드 깊이 프리패스) 조명 앞에 둔다.
         */
        ContactShadow,
        /**
         * @brief 화면 공간 간접 확산광(SSGI)입니다(ssgi.hlsl). 반투명 앞에 떠 둔 장면 색(`SceneColorCopy`)을 깊이 · G버퍼 노멀로 반구에서 걸어 가까운 면이 튕긴 빛을 모으고,
         *        G버퍼 알베도를 곱해 선언한 컬러 출력(조명 첨부)에 더한다(XML `_blendPreset="Additive"`). 프로브 GI(먼 빛)는 조명 패스가 이미 그렸고 이 패스는 가까운 튐만 더한다
         *        (언리얼 UE4 의 화면 공간 GI 가 라이트맵 · 스카이 위에 더하는 것과 같은 자리). 세기 · 반경 · 걸음 수는 XML 퍼뮤테이션 값이다(셰이더에 기본값이 없다 — `kRequiresPassDesc`).
         *        출력(조명 첨부)을 여러 패스가 쓰므로 뷰마다 건너뛰는 효과가 아니다 — 켜고 끄는 것은 파이프라인 XML 이다(engine/pipelines/deferred/deferred_pipeline_gi.xml). SceneColorCopy 뒤 · 반투명 앞에 둔다.
         */
        ScreenSpaceGI,
        /**
         * @brief 빛마다의 렌즈 플레어 스프라이트입니다(lens_flare.hlsl). 플레어를 단 빛(`LightComponent::_lensFlarePath`)을 주 시점에 투영해 데이터(`LensFlareAsset`)의 원소를
         *        빛 → 화면 가운데 축 위에 그리고, 빛 자리 둘레의 장면 깊이로 가림을, 화면 가장자리로 감쇠를 곱한다(`LensFlareSpriteBuffer`). 선언한 HDR 컬러 출력에 가산 블렌드로 더한다
         *        (XML `_blendPreset="Additive"`) — 톤맵 · 블룸 앞에 둔다. 블룸에서 고스트를 뽑는 화면 효과와 별개다. 플레어를 단 빛이 없으면 그리지 않는다(출력 그대로). 주 시점만 그린다.
         */
        LensFlare,
        /**
         * @brief 후처리 머티리얼입니다(언리얼 Post Process Material · 유니티 Full Screen Pass). 뷰의 블렌더블(`PostProcessSettings::_listBlendable`) 가운데 이 패스의 자리(`_blendableLocation`)의 것을
         *        목록 차례로 원본 위에 그린다. 머티리얼마다 풀스크린 삼각형 하나, 머티리얼 셰이더(PostProcess 영역, post_process_material.hlsli)와 원소 버퍼 하나(`FramePostProcessMaterials`).
         *        톤맵 앞 · 뒤 자리는 원본(SourceColor)을 출력에 복사한 뒤 무게만큼 프리멀티플라이 블렌드하고, 그릴 머티리얼이 없는 뷰는 출력이 원본을 가리킨다(`kBypassesToSource`).
         *        톤맵 대신 자리는 HDR 원본을 읽어 톤맵 출력(다른 패스와 함께 쓰는 출력) 위에 무게만큼 덮는다 — 복사도 고르기도 없다(전용 실행 `FrameRecorder::executePostProcessMaterialPass`).
         */
        PostProcessMaterial,
        /**
         * @brief DBuffer 데칼입니다(decal.hlsl — 언리얼 DBuffer Decal · 유니티 HDRP DBuffer). 씬의 데칼(`DecalComponent`)마다 상자 볼륨(뒷면 삼각형, `kDrawsBoxVolume`)을 그려
         *        깊이 프리패스가 쓴 장면 깊이에서 위치를 복원하고, 상자 안의 픽셀만 DBufferA · B · C(색 · 노멀 · 거칠기 금속도 — 선언한 컬러 출력 셋, 이 차례)에 프리멀티플라이로 쌓는다.
         *        베이스 패스(G버퍼 · 포워드 불투명)가 그 셋을 읽어 표면을 셰이딩 전에 바꾼다 — 그래서 디퍼드 · 포워드가 같은 데칼을 받는다. 깊이 프리패스 뒤 · 베이스 패스 앞에 둔다.
         *        이번 뷰에 데칼이 없거나 표면 값 보기면 기록하지 않고 출력이 없다(`kCullWhenUnconsumed` 고르기 — 베이스 패스는 걸지 않아 "덮지 않음"). 전용 실행 `executeDecalPass`.
         */
        Decal,
        /**
         * @brief 모션 블러 타일 최대 속도입니다(motion_blur_tile_max.hlsl — McGuire 2012 TileMax, 언리얼 VelocityFlatten 자리). 화면 속도 · 장면 깊이(하늘의 카메라 재투영)를 읽어
         *        16² 픽셀 타일마다 가장 긴 속도를 1/16 첨부(VelocityTileMax)에 쓴다. 읽는 패스(NeighborMax → MotionBlur)가 꺼진 뷰에서는 돌지 않는다.
         */
        MotionBlurTileMax,
        /**
         * @brief 모션 블러 이웃 최대 속도입니다(motion_blur_neighbor_max.hlsl — McGuire 2012 NeighborMax). 타일 최대 속도(원본 역할)의 3x3 이웃 중 가장 긴 것을 같은 크기 첨부
         *        (VelocityNeighborMax — 역할 VelocityNeighborMax)에 쓴다. 모션 블러가 그 방향으로 흐려 빠른 물체의 흐림이 윤곽 밖으로 번진다.
         */
        MotionBlurNeighborMax,
        /**
         * @brief 2 단계 가림의 뒤 단계입니다 — 깊이 프리패스가 그린 이번 프레임 깊이로 HZB 를 다시 짓고, 앞 단계(프레임 패스 GPUCull)에서 가려져 빠진 차례만 다시 컬링해
         *        이제 보이는 것을 주 시점 간접 인자에 더합니다(gpu_cull.hlsl 머리말 · `FramePassRecorder::recordLateOcclusion`). 셰이더 칸은 비워 둔다(엔진 PSO — HZB 짓기 · 컬링).
         *        XML 에는 자리만 적는다 — 쓰는 자원(장면 깊이 · 깊이 사본 · HZB · 컬링 인자 · 가시 목록 · LOD 상태 · 차례 표시)은 종류가 선언한다(`ViewGraphResource`).
         *        깊이 프리패스 뒤 · 깊이를 다시 쓰는 베이스 패스(G버퍼 · 포워드 불투명) 앞에 둔다. 주 시점에서 앞 단계가 차례를 적은 프레임에만 돈다(언리얼 `FDeferredShadingSceneRenderer` 의
         *        프리패스 뒤 HZB · 가림 재판정 자리).
         */
        LateOcclusion,
        /**
         * @brief 볼륨 구름입니다(volumetric_clouds.hlsl — 언리얼 Volumetric Cloud · 유니티 HDRP Volumetric Clouds 자리). 씬의 하늘이 볼륨 구름(`SkyCloudMode::Volumetric`)이면 저해상도 첨부(SkyCloudColor)에
         *        층을 걷고 뷰의 구름 기록과 섞는다. 스카이 패스(`Sky`)가 그 출력을 하늘 위에 얹으므로 장면 깊이를 쓴 뒤 · 하늘 앞에 둔다.
         *        구름이 없거나 품질이 껐거나(`SkyCloudSettings::_bVolumetric`) 표면 값 보기면 기록하지 않고 출력도 기록 텍스처도 없다(`kCullWhenUnconsumed` 고르기 — 스카이 패스는 걸지 않는다).
         */
        VolumetricClouds,
        /**
         * @brief 대기 전달률 LUT 입니다(sky.hlsl 의 `SW_PASS_SKY_TRANSMITTANCE_LUT` — Hillaire 2020, 언리얼 SkyAtmosphere 의 TransmittanceLUT 자리). 고정 크기 첨부(SkyTransmittanceLUT, 256x64)에
         *        텍셀마다 (반지름, 천정 코사인)에서 대기 끝까지의 전달률을 쓴다. 대기 모드가 아닌 뷰 · 표면 값 보기는 기록하지 않고 출력이 없다(`kCullWhenUnconsumed` 고르기). C++ 거울은 `SkyAtmosphere::createTables`.
         */
        SkyTransmittanceLUT,
        /** @brief 대기 다중 산란 LUT 입니다(`SW_PASS_SKY_MULTI_SCATTERING_LUT`, 32x32 — 구 64 방향의 2 차 산란 ÷ (1 − f_ms)). 전달률 LUT 를 읽는다. 켜지는 조건은 전달률 LUT 와 같다. */
        SkyMultiScatteringLUT,
        /** @brief 하늘 보기 LUT 입니다(`SW_PASS_SKY_VIEW_LUT`, 192x108 — 해 방위 기준 경도 · 지평선에 몰린 위도). 전달률 · 다중 산란을 읽고 스카이 패스가 하늘빛으로 읽는다. 켜지는 조건은 전달률 LUT 와 같다. */
        SkyViewLUT,
        /**
         * @brief 공중 원근 LUT 입니다(`SW_PASS_SKY_AERIAL_PERSPECTIVE` — 언리얼 CameraAerialPerspectiveVolume 자리). 화면 32x32 칸 × 깊이 조각 32 개(1 km 씩)의 (산란 rgb, 평균 전달률)을
         *        조각을 가로로 이은 2D 첨부(SkyAerialPerspectiveLUT, 1024x32)에 쓴다. 안개 패스가 장면 위에 덮는다. 켜지는 조건은 전달률 LUT 와 같다.
         */
        SkyAerialPerspective,
        /**
         * @brief 구름 그림자 맵입니다(volumetric_clouds.hlsl 의 `SW_PASS_CLOUD_SHADOW` — 언리얼 Volumetric Cloud 의 Cloud Shadow 자리). 눈을 가운데 둔 구름 층 가운데 평면의 자리마다
         *        해 쪽으로 층을 지나는 전달률을 고정 크기 첨부(CloudShadowMap)에 굽는다. 조명 · 포워드 불투명이 방향광에 곱한다. 볼륨 구름이 없거나 `gv_cloudShadows` 가 끄면 출력이 없다.
         */
        CloudShadow,
        /**
         * @brief 그림자 모멘트입니다(shadow_moment.hlsl — 지수 · 분산 그림자). 방향광 그림자 맵을 흐릴 수 있는 값으로 바꾸고 한 방향으로 흐려 같은 크기 첨부(ShadowMoment 역할, R32G32_FLOAT)에 쓴다.
         *        두 번 둔다. 첫 패스는 깊이를 읽어 가로로, 둘째는 그 출력을 세로로 흐린다. 조명 · 포워드 불투명은 `ShadowMap` 과 둘째의 출력을 함께 적는다. 도는 뷰에서는 셰이더가
         *        모멘트를 읽고, `gv_shadowFilter` 가 2 · 3 이 아니면 돌지 않아(`kCullWhenUnconsumed` 고르기) 칸이 비어 깊이를 읽는다.
         */
        ShadowMoment,
        /**
         * @brief 먼 구름 맵입니다(volumetric_clouds.hlsl 의 `SW_PASS_CLOUD_FAR_BAKE`). 층까지의 거리가 `SW_CLOUD_FAR_START_KM` 보다 먼 낮은 시선의 구름을 방위 × 높이 맵(CloudFarMap)에 굽는다.
         *        볼륨 구름 패스가 선택 입력으로 읽어 그 시선을 걷지 않는다. 구름 · 빛 값과 바람이 흘린 칸이 그대로면 남은 맵을 다시 읽는다(`CloudFarInputs`). `gv_cloudFarBake` 가 끄면(기본) 돌지 않는다.
         */
        CloudFarBake,
        /**
         * @brief 볼륨 안개의 froxel 주입입니다(volumetric_fog.hlsl — 언리얼 Volumetric Fog 의 Light Scattering 단계와 같은 자리). 고정 크기 첨부(froxel 아틀라스: 화면 칸 X × (Y × 깊이 조각))의
         *        텍셀마다 지터한 자리의 안개 소멸 계수와 빛(앰비언트 + 해 × 그림자 맵 + 라이트 그리드의 점광 · 스폿)을 구해, 지난 froxel 을 재투영한 기록과 섞는다.
         *        그림자 맵(`ShadowMap`)을 선택 입력으로 읽으므로 그림자 패스 뒤에 둔다. 주 시점이고 볼륨 안개를 켠 씬만 돈다(`kCullWhenUnconsumed` 고르기 — 출력 · 기록이 없다).
         */
        VolumetricFog,
        /**
         * @brief 볼륨 안개의 누적입니다(volumetric_fog.hlsl 의 `SW_PASS_VOLUMETRIC_FOG_INTEGRATE`). froxel 주입 결과(원본)를 칸마다 앞에서 뒤로 더해 조각 끝까지의 (산란 rgb, 투과율)을
         *        같은 크기 첨부(`FogVolume` 역할)에 쓴다. 안개 패스(`Fog`)가 그것을 선택 입력으로 읽는다.
         */
        VolumetricFogIntegrate,
        /**
         * @brief 파이프라인 XML 이 고른 컴퓨트 셰이더(`_shaderPath` · `_computeEntryPoint`)를 돌립니다 — 코드 없이 데이터만으로 효과를 더하는 패스입니다(언리얼 RDG 의 컴퓨트 패스 자리).
         *        선언한 컬러 출력 하나에 쓰고 입력(최대 둘, 깊이 형식 제외)을 읽습니다. 첨부는 RW 텍스처로 묶입니다(`compute_pass.hlsli` 의 루트 상수). 디스패치는 출력 크기만큼의 스레드다(그룹 크기는 셰이더 리플렉션).
         */
        Compute,
        /**
         * @brief 파이프라인 XML 이 고른 픽셀 셰이더(`_shaderPath`)로 선언한 컬러 출력 하나에 풀스크린 삼각형을 그립니다 — 컴퓨트 패스의 픽셀 짝입니다(언리얼 AddDrawScreenPass · 유니티 Full Screen Pass 자리).
         *        첨부는 이름으로만 건다(`_inputBinding="Name"`): 셰이더가 PassCB 끝 칸(`SW_PASS_CB_USER_PARAMS`)에 `g_<입력>Index` · `g_<출력>HistoryIndex` · `g_<값>` 을 적고 엔진이 이름으로 채운다.
         *        입력을 번호로 읽으므로 네이티브 bindless(DX12 · Vulkan)에서만 PSO 를 만들고 돈다.
         */
        Fullscreen,

        // --- 아래는 뷰 패스(`_listPass`)로 쓸 수 없다. 프레임 패스(`RenderPassKindInfo::isFramePass` — 깊이 히스토리 · HZB · 입자 · 애니메이션 · 모프 · 스킨 · 컬링 · 라이트 그리드 ·
        //     프로브 · 마커)는 `_listFramePass` 에 선언하고, 나머지는 엔진 내부 PSO 슬롯이라 XML 에 나올 수 없다(검증이 거부한다). ---
        ForwardOpaqueNoDepthWrite,
        GPUCull,
        /// @brief GPUScene 인스턴스 애니메이션 컴퓨트(instance_animation.hlsl)입니다. 인스턴스마다 다른 각속도로 회전시킵니다.
        InstanceAnimation,
        /// @brief 배치 안의 가시 인스턴스를 CPU 정렬 순서(인스턴스 번호)로 되돌리는 컴퓨트(instance_sort.hlsl)입니다. 투명 블렌딩 순서를 맞춥니다.
        InstanceSort,
        /// @brief 워크그룹 하나에 담기지 않는 투명 배치를 여러 디스패치로 정렬하는 커널(instance_sort.hlsl 의 `SW_SORT_MULTI_PASS`)입니다. 컬링 패스 안의 디스패치다.
        InstanceSortMultiPass,
        /// @brief 레스트 정점을 읽어 변형 결과를 쓰는 컴퓨트(mesh_morph.hlsl)입니다. 정점 셰이더가 그 결과를 풀링합니다.
        MeshMorph,
        /// @brief 스킨드 메시의 바인드 포즈 정점을 본 팔레트로 블렌딩해 모프 풀의 스킨 구간에 쓰는 컴퓨트(mesh_skin.hlsl)입니다.
        MeshSkin,
        /// @brief 뷰마다의 라이트 그리드(클러스터드 라이팅의 빛 목록)를 만드는 컴퓨트(light_grid.hlsl)입니다. 그룹 하나가 뷰 하나입니다.
        LightGrid,
        /// @brief GPU 방출기의 입자 시뮬레이션 컴퓨트(vfx_simulate.hlsl)입니다. 그룹 하나가 방출기 하나이고 간접 인자를 씁니다(`VFXGPUSimulation`).
        VFXSimulation,
        /// @brief GPU 메시 입자를 메시 인스턴스 배치의 인스턴스 칸에 쓰는 컴퓨트(vfx_mesh_instance.hlsl)입니다. 시뮬레이션 뒤 · 인스턴스 애니메이션 · 컬링 앞의 프레임 패스다.
        VFXMeshInstance,
        /// @brief GPU 방출기 안 입자의 그리는 순서를 만드는 컴퓨트(vfx_particle_sort.hlsl, `VFXSortMode`)입니다. 시뮬레이션 뒤의 프레임 패스다(워크그룹 하나가 정렬 일 하나).
        VFXParticleSort,
        /// @brief 뷰의 지난 프레임 장면 깊이를 R32 실수 RT(깊이 히스토리)로 옮기는 풀스크린(depth_history.hlsl)입니다. 프레임 그래프 리스트에서 그린다.
        DepthHistory,
        /**
         * @brief 자동 노출의 측정 · 적응 풀스크린(auto_exposure.hlsl)입니다. HDR 원본의 평균 로그 휘도를 재어 지난 EV 에서 목표 EV 로 다가간 값을 뷰의 1x1 R32 실수 RT 에 씁니다.
         *        톤맵하는 패스(Tonemap, 후처리 체인 Present)가 자기 그리기 바로 앞에 같은 리스트로 기록한다(`FrameAutoExposure::recordAutoExposure`).
         */
        AutoExposure,
        /// @brief FSR 1 의 EASU(fsr1.hlsl) — Present 원본(배율 크기)을 뷰포트 크기 중간 RT 로 키웁니다. Present 가 렌더 패스를 열기 전에 기록한다(`FrameUpscale::recordUpscaleEasu`).
        UpscaleEasu,
        /// @brief FSR 1 의 RCAS(fsr1.hlsl 의 `SW_PASS_FSR_RCAS`) — 중간 RT 를 선명하게 해 Present 대상에 그립니다. 대상 포맷마다 PSO 가 다른 출력 패스다(Present 와 같다).
        UpscaleRcas,
        /**
         * @brief HZB 짓기 컴퓨트(hzb_build.hlsl)입니다. 뷰의 깊이 히스토리(지난 프레임 장면 깊이)를 최소 · 최대 깊이 밉 사슬(`HZBLayout`)로 줄여 구조 버퍼에 씁니다(밉마다 디스패치 하나).
         *        컬링(gpu_cull.hlsl)이 경계 상자를 그 프레임의 뷰-투영으로 옮겨 사각형에 맞는 밉의 최대 깊이보다 멀면 가려졌다고 본다(`FramePassRecorder::recordFrameHZBs`).
         *        같은 셰이더 · PSO 를 깊이 프리패스 뒤(2 단계 가림)와 화면 공간 반사 앞(hi-z trace)이 이번 프레임 깊이로 다시 쓴다 — 프레임 패스는 이 자리 하나만 선언한다.
         */
        HZBBuild,
        /**
         * @brief 실시간 프로브의 점유 복셀 칠하기 컴퓨트(scene_voxelize.hlsl)입니다. 장면(`SceneVoxelizeInput`)이 바뀐 프레임에 바뀐 구간의 칸을 지우고, 닿는 메시의 GPU 원본 정점을
         *        삼각형마다 3 축 투영으로 칠한다(`RealtimeProbeUpdater::dispatchVoxelPass`). 프로브 갱신(`ProbeUpdate`)이 이어서 읽는다.
         */
        SceneVoxelize,
        /**
         * @brief 실시간 라이트 프로브 갱신 컴퓨트(probe_update.hlsl)입니다. 프로브마다 점유 복셀(`SceneVoxelize` 가 칠한다)로 광선을 쏘아 SH9 기록을 갱신하고, 소비 셰이더의 프로브 원소로 바꿔
         *        프로브 버퍼(t13)에 쓴다(`RealtimeProbeUpdater`). 라이트 업로드 뒤 · 조명 패스 앞에 한 번 돈다.
         */
        ProbeUpdate,
        /**
         * @brief 화면 마커 투영 컴퓨트(canvas_marker.hlsl)입니다. 마커마다 월드 점을 게임 카메라로 투영해 가시 판정과 함께 캔버스 사각형 버퍼의 앵커 원소(x, y, 배율)에 씁니다(`CanvasRenderer::recordMarkerProjection`).
         *        캔버스 업로드 뒤 · 캔버스 그리기 앞의 프레임 그래프에서 `gv_uiMarkerGpuProjection` 로 올린 마커가 있는 프레임에만 돈다.
         */
        CanvasMarker,
        /**
         * @brief 그림자 캐시 복원 풀스크린(shadow_cache_restore.hlsl)입니다. 점광 · 스폿 타일 칸을 뷰포트로 잡고 캐시 층(정적 메시의 깊이, `ShadowCache`)의 텍셀을
         *        픽셀 깊이(SV_Depth)로 그림자 아틀라스에 옮긴다 — 그 위에 움직이는 메시만 그린다(`FrameRecorder::drawLocalShadowTiles`). 컬러 출력이 없고 픽셀 스테이지가 있다(`kWritesPixelDepth`).
         */
        ShadowCacheRestore,
        /**
         * @brief 가상 그림자 페이지의 칸 지우기 풀스크린(vsm_page_clear.hlsl)입니다. 페이지 칸을 뷰포트로 잡고 깊이 1 을 비교 없이 덮어쓴 뒤 그 페이지의 정적 메시를 그린다
         *        (`FrameRecorder::drawVirtualShadowPages`). 컬러 출력이 없고 픽셀 스테이지가 있다(`kWritesPixelDepth`).
         */
        VirtualShadowPageClear,
        /**
         * @brief 패스 출력의 NaN · Inf 감시 컴퓨트(gpu_nan_check.hlsl)입니다. 부동소수 컬러 출력 텍스처를 텍셀마다 훑어 NaN · Inf 가 든 텍셀 수를 슬롯별 카운터에 더합니다(`GPUNanCheck`, 언리얼 r.CheckNaN 선).
         *        `-gv_nanCheck=1` 일 때만 PSO 가 만들어지고, 그래프가 끝난 뒤 주 시점의 패스 출력마다 한 번 돈다(`FrameRecorder::scanPassOutputsForNan`). 네이티브 bindless(DX12 · Vulkan)만 쓴다.
         */
        NanCheck,
        /**
         * @brief 간접 인자의 인스턴스 개수를 GPU 에서 되돌리는 컴퓨트(gpu_cull.hlsl 의 `SW_CULL_RESET_ARGS`)입니다. 컬링 묶음마다 컬링 앞에서 배치 × 슬롯마다 스레드 하나가
         *        개수를 0 으로 쓴다 — CPU 가 프레임마다 인자 전체를 다시 올리던 일을 대신한다(`FramePassRecorder::dispatchCullGroup`).
         *        컬링과 같은 조건(간접 인자 능력)이고 GPUCull 패스 안의 첫 디스패치라 따로 선언하지 않는다.
         */
        IndirectArgsReset,
        /**
         * @brief 차례 보존 압축의 블록 시작 컴퓨트(gpu_cull.hlsl 의 `SW_CULL_BLOCK_OFFSETS`)입니다. 배치 × 슬롯마다 그룹 하나가 64 칸 블록의 보이는 수를 차례로 더해
         *        블록마다 그리는 칸의 시작 자리와 배치의 인스턴스 개수를 쓴다(언리얼 FInstanceCullingContext 의 블록 접두 합 자리). 컬링 · 2 단계 가림의 뒤 단계 다음 디스패치다.
         */
        VisibleInstanceBlockOffsets,
        /**
         * @brief 차례 보존 압축의 흩뿌리기 컴퓨트(gpu_cull.hlsl 의 `SW_CULL_COMPACT_INSTANCES`)입니다. 블록 × 슬롯마다 그룹 하나가 성긴 칸의 항목을 칸 차례대로 그리는 칸에 옮긴다.
         *        블록 시작 다음 · 투명 정렬 앞에 돈다.
         */
        VisibleInstanceCompact,
        /**
         * @brief 컬링 뒤 살아남은 간접 인자만 구간마다 앞으로 모으고 개수를 적는 컴퓨트(gpu_cull.hlsl 의 `SW_CULL_COMPACT_ARGS`)입니다. 컬링 · 2 단계 가림의 뒤 단계 다음 디스패치다.
         */
        IndirectArgsCompact,
        /**
         * @brief 디퍼드 조명 타일 분류 컴퓨트입니다(deferred_tile_classify.hlsl — 언리얼 Substrate 타일 분류 · 유니티 HDRP 디퍼드 타일). 조명 패스가 렌더 패스를 열기 전에
         *        8² 픽셀 타일마다 G버퍼의 셰이딩 모델 번호를 모아 종류(deferred_tile_class.hlsli)를 고르고 종류마다 타일 목록과 간접 인자를 쓴다 — 조명은 종류마다 그 종류의 엽만
         *        컴파일한 변형으로 타일 사각형을 간접 그리기 한다(`FrameRecorder::executeTiledLighting`). 컴퓨트가 G버퍼를 샘플해야 해 네이티브 bindless 에서만 돈다.
         */
        DeferredTileClassify,
        /**
         * @brief 자동 노출의 휘도 히스토그램 컴퓨트(auto_exposure.hlsl 의 `SW_PASS_AUTO_EXPOSURE_HISTOGRAM`)입니다. 한 그룹이 HDR 원본 표본을 그룹 공유 히스토그램(64 칸)에 모으고
         *        백분위 컷 평균으로 목표 EV 를 정해 지난 EV 에서 다가간 값을 뷰의 노출 기록 칸에 RW 로 쓴다(언리얼 Histogram + Eye Adaptation, Adria). `AutoExposure` 풀스크린을 대신하는
         *        자리라 같은 때(톤맵하는 패스 앞)에 기록한다(`FrameAutoExposure::recordAutoExposure`). 원본을 샘플해야 해 네이티브 bindless 에서만 돈다 — 에뮬은 풀스크린이 같은 식이다.
         */
        AutoExposureHistogram,
        /**
         * @brief HDR10 인코딩 출력입니다(display_encode.hlsl, `SW_DISPLAY_OUTPUT=1`). HDR 출력이면 프레임 끝에 장면 출력 RT(UI 를 합성한 [0,1] 출력 신호)를 nits 로 풀어
         *        BT.2020 + PQ 로 R10G10B10A2 백버퍼에 쓴다(`FrameDisplayEncode`). 백버퍼가 그 포맷일 때만 쓰는 고정 포맷 패스이고, 모니터가 HDR10 을 받을 때만 PSO 가 있다.
         */
        DisplayEncodeHDR10,
        /** @brief scRGB 인코딩 출력입니다(display_encode.hlsl, `SW_DISPLAY_OUTPUT=2`) — 선형 Rec.709 × (nits / 80) 을 R16G16B16A16 실수 백버퍼에 쓴다. 나머지는 `DisplayEncodeHDR10` 과 같다. */
        DisplayEncodeScRGB,
        /**
         * @brief HDR 출력의 UI 합성입니다(display_encode.hlsl, `SW_DISPLAY_UI_COMPOSITE`). SDR UI RT(미리 곱한 알파 — Canvas · 개발 겹치기 · 렌더 스레드 UI 가 그린다)를
         *        종이 흰색 휘도의 출력 신호로 옮겨 장면 출력 RT 위에 섞는다(언리얼 `r.HDR.UI.CompositeMode`). 인코딩 바로 앞에 돈다. 모니터가 HDR 을 받을 때만 PSO 가 있다.
         */
        DisplayCompositeUI,
        /**
         * @brief 메시렛 컬링 컴퓨트입니다(meshlet_cull.hlsl — 언리얼 Nanite 의 클러스터 컬링 · 유니티 GPU Resident Drawer 의 메시렛 컬링 자리). 컬링이 남긴 주 뷰 인스턴스마다
         *        메시의 메시렛을 절두체 · 뒷면 원뿔로 걸러 메시렛 하나당 간접 인자 하나를 쓴다. 간접 인자 압축 다음 디스패치다.
         */
        MeshletCull,
        /** @brief 가닥 머리카락 시뮬레이션 컴퓨트입니다(strand_hair_simulate.hlsl). 그룸 하나가 디스패치 하나이고 스레드 하나가 가닥 하나를 푼다(`StrandHairRenderer`). */
        StrandHairSimulate,
        /** @brief 물 잔물결 층(항적 · 물거품) 시뮬레이션 컴퓨트입니다(water/water_ripple_simulate.hlsl). 디스패치 하나가 시점을 따라가는 격자 전체의 한 걸음이다(`WaterRippleRenderer`). */
        WaterRippleSimulate,
        /** @brief 끝 표식(패스 종류의 수)이라 패스 종류가 아닙니다. */
        Count,
    };

    /**
     * @enum RenderPassExecutionMode
     * @brief 일반 풀스크린 패스의 실행 방식입니다. 파이프라인 XML 의 `_implementation` 이 적는다(블룸 다운샘플 · 피사계 심도 — 표의 실행 종류 `RenderPassExecution::GraphicsOrCompute`).
     * @details Pixel 은 풀스크린 삼각형, Compute 는 같은 셰이더 파일의 `CSMain`(그룹 공유 타일)을 출력 크기로 디스패치한다. 어느 쪽이 나은지는 측정이 정하고 XML 한 줄로 바꾼다.
     *          Compute 는 네이티브 bindless(DX12 · Vulkan)에서만 돌고, 에뮬 백엔드는 Pixel 이 돈다(능력이 정한 길).
     */
    ENUM()
    enum class RenderPassExecutionMode : uint8
    {
        Pixel,   ///< 풀스크린 삼각형(기본)
        Compute, ///< 컴퓨트 디스패치
    };

    /**
     * @enum RenderPassInputBinding
     * @brief 컴퓨트 패스(`_type="Compute"`)와 풀스크린 패스(`_type="Fullscreen"`)가 첨부를 셰이더에 거는 방식입니다. 파이프라인 XML 의 `_inputBinding` 이 적는다.
     * @details Role 은 RW 칸 셋(출력 + 입력 둘, `compute_pass.hlsli` 의 `g_ComputeInput0Index`)이고 모든 백엔드에서 돈다. Name 은 셰이더의 루트 상수를 선언 차례로 채운다 —
     *          `g_ComputeWidth` · `g_ComputeHeight` · `g_<출력>Index`(RW) · 출력이 기록 첨부면 `g_<출력>HistoryIndex`(지난 프레임, 셰이더 읽기) · 입력마다 `g_<입력>Index`(셰이더 읽기) ·
     *          `_listValue` 마다 `g_<이름>`(실수). 입력 수는 루트 상수 칸(`SW_ROOT_DWORD_COUNT`)이 정하고 깊이 형식도 읽는다. 셰이더 읽기를 번호로 하므로 네이티브 bindless(DX12 · Vulkan)에서만 돈다
     *          (유니티 Fullscreen Pass · Godot Compositor Effect 가 셰이더 프로퍼티 이름으로 텍스처를 거는 자리).
     *          풀스크린 패스는 Name 만 받는다. 크기 · 출력 칸이 없고 같은 이름들(기록 · 입력 · 값)이 루트 상수 대신 PassCB 끝 칸으로 간다 — 차례가 아니라 이름으로 맞춘다.
     */
    ENUM()
    enum class RenderPassInputBinding : uint8
    {
        Role, ///< RW 칸(출력 하나 · 입력 둘) — 모든 백엔드
        Name, ///< 선언 차례의 루트 상수(`g_<첨부 이름>Index`) — 네이티브 bindless
    };

    /**
     * @enum RenderPassCapability
     * @brief 패스가 장치에 요구하는 능력입니다. 비트 하나가 `RHICapabilities` 칸 하나이고, 파이프라인이 요구를 모두 밝힌다(`RenderPipelineDesc::_requiredCapabilities`).
     * @details 유니티 `#pragma require` · 언리얼 `ShouldCompilePermutation` 자리다. 없는 장치에서는 패스 하나를 빼고 그리지 않고 렌더러가 그 파이프라인을 고르지 않는다(`FrameRenderer`).
     *          멀티 드로우 · 그래픽스 UAV 쓰기는 엔진이 능력에 따라 길을 바꾸고(하나씩 그리기 · 메시지 채널 초기화 오류), 패스 서술이 고르는 능력이 아니라 여기 두지 않는다.
     *          네이티브 bindless 도 같은 까닭으로 없다. 이름 바인딩 패스는 에뮬에서 머티리얼 칸 띠를 빌린다. 비트 0 은 그 능력이 쓰던 자리라 비워 둔다(구운 파이프라인의 비트 값이 그대로다).
     */
    ENUM( Flags )
    enum class RenderPassCapability : uint8
    {
        None               = 0,
        GeometryStage      = BitUtil::bit( 1 ), ///< `_bGeometryStage` — `_geometryEntryPoint`
        TessellationStages = BitUtil::bit( 2 ), ///< `_bTessellationStages` — `_hullEntryPoint`
    };

    /**
     * @enum RenderPassValueSpace
     * @brief 패스 값을 적은 공간입니다. 색 채널을 적는 값은 `SRGB` 로 두고 로드가 한 번 풀어 셰이더는 늘 선형 값을 받는다(유니티 셰이더 프로퍼티 `[Gamma]` 와 같은 자리).
     */
    ENUM()
    enum class RenderPassValueSpace : uint8
    {
        Linear, ///< 적은 값 그대로(세기 · 비율 · 알파 · HDR 색)
        SRGB,   ///< 적는 색의 채널 하나(Color.h 의 적는 색 규칙)
    };

    /**
     * @struct RenderPassValue
     * @brief 이름 바인딩 패스의 이름 있는 실수 값 하나입니다(`_listValue`). 컴퓨트는 루트 상수, 풀스크린은 PassCB 의 `g_<이름>` 으로 간다(언리얼 RDG 패스 파라미터 · 유니티 머티리얼 프로퍼티 자리).
     * @details 실행은 `_resolvedValue` 만 읽는다. 적은 값 `_value` 를 셰이더에 바로 넘기면 sRGB 로 적은 색이 풀리지 않은 채 간다.
     */
    REFLECT()
    struct RenderPassValue
    {
        REFLECT_BODY();
        PROPERTY( Required, InheritKey )
        string _name;

        PROPERTY()
        float32 _value{ 0.0f };

        PROPERTY()
        RenderPassValueSpace _space{ RenderPassValueSpace::Linear };

        /** @brief PassCB 칸 이름 `g_<이름>` 입니다 — 로드가 한 번 intern 한다(풀스크린 실행이 프레임마다 이 열쇠로 값을 건다). */
        hashed_string _resolvedConstant;
        /** @brief 셰이더에 넘기는 선형 값입니다. 로드가 `_space` 에 따라 한 번 푼다. */
        float32 _resolvedValue{ 0.0f };
    };

    /**
     * @struct RenderPassInputRoleOverride
     * @brief 패스 입력 하나를 이 패스에서 어느 역할(셰이더 칸 `g_<역할>Index` · `SW_EMU_SLOT_<역할>`)로 걸지 적습니다(`RenderGraphPassDesc::_listInputRole`).
     * @details 첨부의 `_role` 은 기본값이고 이 칸이 그 패스에서만 덮는다. 같은 텍스처를 앞 패스는 출력으로, 다음 패스는 원본(SourceColor)으로 읽는 다단 체인(블룸 피라미드)이 쓴다.
     *          언리얼 RDG 는 패스 파라미터 구조체의 멤버가, 유니티 RenderGraph 는 `SetTexture` 의 셰이더 프로퍼티 이름이 이 자리다. 텍스처 이름은 바인딩을 정하지 않는다.
     *          파생 값(`g_SourceTexel`)은 걸린 역할을 따라 그 첨부의 크기로 채워진다(`FrameRecorder::registerPassTexture`).
     */
    REFLECT()
    struct RenderPassInputRoleOverride
    {
        REFLECT_BODY();
        /// 덮을 입력 이름입니다. 같은 패스의 `_listInput` 에 있어야 한다(검증).
        PROPERTY( Required, InheritKey )
        hashed_string _input;

        /// 이 패스에서 걸 역할 이름입니다(`tryParseAttachmentRole` 이 아는 글).
        PROPERTY( Required )
        string _role;
    };

    /**
     * @enum RenderResolutionSpace
     * @brief 첨부가 사는 해상도 공간입니다 — 시간 업스케일(TAAU) 앞의 렌더 해상도와 뒤의 출력 해상도(언리얼 1 차 · 2 차 화면 배율, `ScreenPercentage` 앞 · 뒤).
     * @details 파이프라인 XML 이 첨부마다 선언한다(`RenderPassAttachment::_resolutionSpace`). 렌더 공간은 장면(G버퍼 · 깊이 · 속도 · 조명), 출력 공간은 TAA 가 키운 색과 그 뒤 후처리다.
     *          시간 업스케일을 쓰지 않으면(`RenderSettings::_temporalUpscaleRenderScale` 1 · TAA 없는 파이프라인) 두 공간이 같은 크기라 지금까지와 같은 그림이다.
     *          출력 공간 패스가 렌더 공간 첨부(깊이 · 속도)를 읽는 것은 UV 로 읽어 된다 — 두 공간의 사각형 비율이 같다(`FrameViewTarget::updateViewRect`).
     */
    ENUM()
    enum class RenderResolutionSpace : uint8
    {
        Render, ///< 렌더 해상도(장면 패스 · TAA 의 입력) — 기본
        Output, ///< 출력 해상도(TAA 출력과 그 뒤 후처리 · 톤맵)
    };

    /**
     * @brief 파이프라인 출력에 쓰는 예약어입니다. 디바이스가 주는 백버퍼를 가리킵니다.
     * @details `_attachments` 에 선언되지 않는 유일한 출력이라 검증에서 예외로 다룬다.
     */
    inline constexpr const utf8* kSwapchainOutputName = "Swapchain";

    /**
     * @enum RenderHistoryBlend
     * @brief 기록 첨부(`RenderPassAttachment::_history`)를 쓰는 패스가 지난 기록을 섞는 방식입니다. 사진 앞 정착이 어느 조건으로 그 기록을 기다리는지가 이것으로 정해진다.
     * @details 언리얼은 기법마다(TAA · 볼륨 구름) 기록 비율과 컷 처리를 따로 두고, 렌더 정착은 이 저장소의 자동화 몫이라 기록마다 조건을 고르게 했다.
     */
    ENUM()
    enum class RenderHistoryBlend : uint8
    {
        None = 0, ///< 기록 없음
        /// 패스가 정한 고정 비율로 지난 기록을 섞는다(볼륨 구름 · 볼륨 안개). 패스가 비율을 적고(`FrameRecorder::declarePassHistoryWeight`) 정착 조건 `RenderHistoryConvergence` 가 첫 표본의 남은 몫을 기다린다
        FixedWeight,
        /// 비율이 픽셀마다 바뀐다(TAA, 이웃 범위로 자른다). 정착은 지터 패스의 조건 `RenderTemporalAccumulation`(정지 프레임 · 지터 위상)이 보므로 쓰는 패스가 `_bTemporalJitter` 여야 한다(검증)
        Adaptive,
        /// 일부러 남기는 잔상(피드백 효과)이다. 다다를 그림이 없어 정착이 기다리지 않는다
        Feedback,
    };

    /// @brief 렌더 패스 어태치먼트 하나(이름, 포맷, 첫 사용의 로드 · 저장 동작, 초기값)입니다.

    REFLECT()
    struct RenderPassAttachment
    {
        REFLECT_BODY();

        /// 첨부 이름입니다. 실행이 그래프 자원을 찾는 열쇠와 같은 형식(대소문자 무시)이라 검증 · 실행의 비교가 한 규칙이다.
        PROPERTY( Required, InheritKey )
        hashed_string _name;

        PROPERTY()
        RHIFormat _format{ RHIFormat::R8G8B8A8_UNORM };

        PROPERTY()
        float4 _clearColor = { 0.1f, 0.2f, 0.3f, 1.0f };

        PROPERTY()
        float32 _clearDepth{ 1.0f }; ///< 깊이 첨부를 지우는 값

        PROPERTY()
        uint8 _clearStencil{ 0 }; ///< 깊이 · 스텐실 첨부를 지우는 스텐실 값

        /**
         * @brief 프레임에 이 첨부를 처음 여는 패스의 로드 동작입니다. 그 뒤의 패스는 앞 패스가 쓴 것을 읽는다(`Load`).
         * @details `DontCare` 는 패스가 모든 픽셀을 다시 쓸 때, `Load` 는 지난 프레임 내용을 이어 쓸 때 고른다(언리얼 RDG 의 ERenderTargetLoadAction, 유니티 RenderBufferLoadAction).
         */
        PROPERTY()
        RHIRenderPassLoadOp _loadOp{ RHIRenderPassLoadOp::Clear };

        /** @brief 이 첨부를 여는 패스의 저장 동작입니다. `DontCare` 는 이 첨부를 쓰는 패스가 하나이고 읽는 패스가 없을 때만 받습니다(검증). */
        PROPERTY()
        RHIRenderPassStoreOp _storeOp{ RHIRenderPassStoreOp::Store };

        /**
         * @brief 이 첨부가 패스에 바인딩될 때의 역할입니다(`tryParseAttachmentRole` 이 아는 `EngineTextureRole` 이름). 모든 첨부가 적고, 가공 중간 색(톤맵 · 블룸 단계)은 `SourceColor` 다.
         * @details 역할을 이름 · 포맷으로 짐작하면 첨부 이름을 바꿀 때 입력 계약이 말없이 깨진다(역할을 적지 않은 깊이는 장면 깊이로 걸렸다).
         *          언리얼 RDG 는 패스 파라미터 구조체의 멤버로, 유니티 RenderGraph 는 셰이더 프로퍼티 이름으로 텍스처를 바인딩해 텍스처 이름이 바인딩을 정하지 않는다.
         *          여기서는 첨부가 역할을 선언하고 이름은 파이프라인이 짓는다. 로드가 `_resolvedRole` 로 한 번 푼다.
         */
        PROPERTY( Required )
        string _role;

        /**
         * @brief 첨부 크기는 프레임 크기를 이 값으로 나눈 값(올림)입니다. 1(기본)부터 `kMaxResolutionDivisor` 까지의 2 의 거듭제곱만 받습니다(`RenderPipelineAsset::validate`).
         * @details 반해상도 후처리(블룸, SSAO)처럼 프레임보다 작게 그려도 되는 타깃용이다(언리얼 RDG 에서 텍스처 Extent 를 뷰 크기의
         *          분수로 잡는 것에 해당한다). 한 패스의 출력(컬러, 깊이)은 모두 같은 나눗수여야 한다. 렌더 패스의 타깃은 크기가 같아야 하기 때문이다.
         *          패스는 출력 첨부의 크기로 뷰포트를 잡고, 입력은 UV 로 읽으므로 크기가 달라도 된다(선형 샘플러가 늘리고 줄인다).
         */
        PROPERTY()
        uint32 _resolutionDivisor{ 1 };

        /**
         * @brief 이 첨부가 사는 해상도 공간입니다(기본 렌더). TAA 출력과 그 뒤 후처리 색은 `Output` 으로 적는다 — 시간 업스케일이 켜지면 출력 해상도로 만들어진다.
         * @details 검증(`RenderPipelineAsset::validate`): 한 패스의 출력은 같은 공간이고, 원본(SourceColor)을 읽는 패스는 원본과 같은 공간에 쓴다 — 렌더 → 출력으로 넘기는 것은
         *          시간 누적의 기준 패스(`RenderGraphPassDesc::_bTemporalJitter` — TAA)만이다. 나눗수는 그 공간의 크기를 나눈다.
         */
        PROPERTY()
        RenderResolutionSpace _resolutionSpace{ RenderResolutionSpace::Render };

        /**
         * @brief 고정 픽셀 크기입니다(가로 · 세로를 함께 적는다). 0 이면 프레임 크기를 `_resolutionDivisor` 로 나눈 크기다.
         * @details 화면과 상관없는 타깃(LUT · 작은 분석 타깃)용이다(언리얼 `FRDGTextureDesc::Extent` · 유니티 `TextureDesc` 의 고정 크기). 고정 크기 첨부는 나눗수 · 해상도 공간을 받지 않고
         *          (렌더 배율 · 동적 해상도가 바꾸지 않는다) 앨리어싱에 들지 않는다. 그림자 맵(ShadowMap · LocalShadowMap 역할)은 크기를 렌더 설정이 정해 적을 수 없다(검증).
         */
        PROPERTY()
        uint32 _width{ 0 };

        PROPERTY()
        uint32 _height{ 0 };

        /**
         * @brief 텍셀 하나의 샘플 수입니다(기본 1). `kMultisampleCount`(4)를 적으면 멀티샘플 첨부(MSAA)다. 한 패스가 여는 첨부는 샘플 수가 모두 같아야 하고 PSO 도 이 값을 따른다.
         * @details 셰이더는 멀티샘플 첨부를 읽지 못한다. `RenderPassKind::SceneColorCopy` 패스로 단일 샘플 첨부에 푼 뒤 읽는다. 기록 · 그림자 맵 · RW 로 쓰는 첨부에는 적을 수 없다(검증).
         *          언리얼 포워드 셰이딩의 `r.MSAACount` · 유니티 URP 의 Anti Aliasing(MSAA) 자리다.
         */
        PROPERTY()
        uint32 _sampleCount{ 1 };

        /**
         * @brief 프레임을 넘어 지난 프레임 내용의 복사본(기록)을 뷰마다 두고, 패스가 그 기록을 섞는 방식을 고른다(언리얼 `FTemporalAAHistory` · 유니티 `RTHandle` 기록 자리). None(기본)이면 기록이 없다.
         *        시간 누적 패스(TAA · VolumetricClouds)의 출력은 None 이 아니어야 한다(검증).
         * @details 기록은 출력과 같은 크기 · 형식의 텍스처 하나를 더 잡는다. 메모리 예산에 든다는 것을 데이터가 말한다. 이 첨부를 쓰는 패스는 하나이고(검증) 그 패스가 끝에 출력을 기록으로 복사한다.
         *          패스 종류와 상관없이 칸 하나로 붙는다(`FrameViewTarget::_listAttachmentHistory`, 그래프 자원 `<첨부>History`).
         *          기록을 두려면 섞는 방식을 함께 골라야 하므로, 새 기록이 사진 앞 정착 조건에서 말없이 빠지지 않는다.
         */
        PROPERTY()
        RenderHistoryBlend _history{ RenderHistoryBlend::None };

        /** @brief `_role` 을 푼 역할입니다. XML 로드 시 RenderPipelineAsset 가 채운다(직렬화 대상이 아니다). 모르는 글이면 Invalid 이고 로드가 거절한다. */
        EngineTextureRole _resolvedRole{ EngineTextureRole::Invalid };

        /**
         * @brief `_clearColor` 를 sRGB 로 적은 배경색으로 보고, 선형 장면 색을 담는 첨부(톤맵 · 화면 부호화 앞)를 지울 때 선형으로 풀어 쓴다(`getOps`).
         * @details 적는 색 규칙(`Color`)의 파이프라인 쪽 경계다. 유니티 URP 가 카메라 배경색(sRGB)을 선형 색 타깃을 지울 때 푸는 자리다.
         *          끈 첨부는 적은 값 그대로 지운다: 데이터 첨부(노멀 · 속도 · 마스크)와 이미 화면 신호(sRGB)를 담는 톤맵 뒤 첨부(TonemapColor 류)다.
         *          백버퍼 클리어 색은 첨부가 아니라 파이프라인 칸 `RenderPipelineDesc::_backBufferClearColor` 다(화면 신호라 풀지 않는다).
         */
        PROPERTY()
        uint8 _bClearColorSRGB : 1;
        /**
         * @brief 한 렌더 패스 묶음 안에서만 사는 첨부입니다. 여는 패스가 모두 이어 그리는 사슬(`RenderGraphPassDesc::_bSuspendRenderPass`)이고 뒤에 읽는 쪽이 없다. XML 로드 시 RenderPipelineAsset 가 채운다(직렬화 대상이 아니다).
         * @details 타일 GPU 는 이 첨부를 타일 메모리에만 둔다(`isMemoryless`, Vulkan TRANSIENT_ATTACHMENT + LAZILY_ALLOCATED, 언리얼 TexCreate_Memoryless · 유니티 RenderTextureMemoryless).
         */
        uint8                  _bRenderPassLocal : 1;
        [[maybe_unused]] uint8 _reservedFlags    : 6;

        /** @brief 기록 없는 첨부로 만듭니다(깃발 칸은 비트필드라 생성자가 정한다). */
        RenderPassAttachment() noexcept
            : _bClearColorSRGB{ SW_FALSE }
            , _bRenderPassLocal{ SW_FALSE }
            , _reservedFlags{ 0 }
        {
        }

        /** @brief 첨부를 만들고 여는 데 쓰는 값들입니다. `_bClearColorSRGB` 면 클리어 색을 선형으로 풀어 담는다. */
        [[nodiscard]] SW_API RHIAttachmentOps getOps() const;

        /** @brief 기록을 두는 첨부(`_history` 가 None 이 아님)면 true 입니다. */
        [[nodiscard]] bool hasHistory() const { return _history != RenderHistoryBlend::None; }
        /** @brief 고정 크기 첨부(`_width` · `_height`)면 true 입니다. */
        [[nodiscard]] bool isFixedSize() const { return _width != 0 || _height != 0; }
        /** @brief 멀티샘플 첨부(`_sampleCount` 가 1 보다 큼)면 true 입니다. 셰이더 읽기 · 기록 · 나눠 쓰기를 받지 않는다. */
        [[nodiscard]] bool isMultisample() const { return _sampleCount > 1; }
        /** @brief 그림자 아틀라스(방향광 · 점광 스폿 — 깊이와 모멘트 맵)면 true 입니다. 크기는 화면이 아니라 그림자 맵 해상도 설정이 정한다. */
        [[nodiscard]] bool isShadowAtlas() const { return _resolvedRole == EngineTextureRole::ShadowMap || _resolvedRole == EngineTextureRole::LocalShadowMap || _resolvedRole == EngineTextureRole::ShadowMoment; }
        /**
         * @brief 이 첨부를 메모리 없는 텍스처(타일 메모리만, 셰이더 읽기 · 복사 없음)로 만들면 true 입니다. 한 묶음 안에서만 살고(`_bRenderPassLocal`) 장치에 지연 할당 메모리가 있을 때다.
         * @details 그 밖의 장치는 보통 텍스처다. 묶음이 기록에서 끊겨도 앞 패스의 저장 동작(Store)이 내용을 지켜 그림은 같다. 그때만 드라이버가 메모리를 잡는다.
         */
        [[nodiscard]] bool isMemoryless( bool bLazilyAllocatedMemory ) const { return bLazilyAllocatedMemory && _bRenderPassLocal != SW_FALSE; }

        /** @brief 나눗수(`_resolutionDivisor`)가 받는 값인지 반환합니다(상한 `kMaxResolutionDivisor` 안의 2 의 거듭제곱). */
        [[nodiscard]] static constexpr bool isSupportedResolutionDivisor( uint32 divisor );
    };

    /**
     * @brief 프레임 그래프의 자원 하나(이름, 수명 종류)입니다. 파이프라인 XML 의 `_listResource` 원소입니다.
     * @details 첨부가 아닌 자원, 곧 서브시스템이 가진 버퍼(인스턴스 · 라이트 · 컬링 결과)와 프레임을 넘는 히스토리(깊이 히스토리 · 가림 타일 · 입자 상태 · 프로브)의 이름이다.
     *          프레임 패스가 이 이름으로 읽기 · 쓰기를 선언하면 그래프가 순서를 정한다. 그래프는 버퍼를 만들지 않는다(주인은 서브시스템이다 — 언리얼 RDG 의 외부 버퍼 등록과 같다).
     *          `_kind` 는 Persistent 또는 External 이다(Transient 는 첨부의 몫이라 검증이 막는다).
     *          `_viewable` 은 버퍼(기본) · 텍스처다 — 패스의 입력 · 출력이 그것과 함께 접근을 정한다(`RenderPipelineAsset::makeFramePassAccesses`, 언리얼 RDG 의 버퍼 · 텍스처 등록이 나뉜 것과 같다).
     */
    REFLECT()
    struct RenderGraphResourceDesc
    {
        REFLECT_BODY();
        /// 그래프가 자원을 찾는 열쇠와 같은 형식이다(대소문자 무시). 패스의 입력 · 출력 · 규칙 밖 접근 목록과 해시로 견준다.
        PROPERTY( InheritKey )
        hashed_string _name;

        PROPERTY()
        RenderGraphResourceKind _kind{ RenderGraphResourceKind::External };

        PROPERTY()
        RenderGraphViewableKind _viewable{ RenderGraphViewableKind::Buffer };
    };

    /** @brief 첨부 나눗수의 상한입니다. 가장 큰 쓰임은 블룸 피라미드의 여섯째 단계(1/64, 언리얼 블룸 6 단계 · Godot Glow 깊이)다. */
    inline constexpr uint32 kMaxResolutionDivisor = 64u;

    constexpr bool RenderPassAttachment::isSupportedResolutionDivisor( uint32 divisor )
    {
        return 1u <= divisor && divisor <= kMaxResolutionDivisor && ( divisor & ( divisor - 1u ) ) == 0u;
    }

    /**
     * @brief 렌더 파이프라인 그래프 안의 패스 노드 하나입니다.
     * @details 그래프 연결(입력과 출력)과 PSO 설정(셰이더, 진입점, 렌더 상태, 퍼뮤테이션)을 담는다. 렌더 상태의 칸은 기반 `FixedRenderState` 이고 머티리얼과 같은 형식이다.
     *          여기 적힌 값이 곧 실행되는 값이다(`FramePSOManager::applyPassRenderState`) —
     *          코드를 고치지 않고 데이터로 패스를 바꾼다. 패스 실행이 받아 줄 수 없는 조합(깊이를 붙이지 않는 패스의 깊이 테스트 등)은 무시하지 않고 읽기 오류다(`RenderPipelineAsset::validate`).
     */
    REFLECT()
    struct SW_API RenderGraphPassDesc : public FixedRenderState
    {
        REFLECT_BODY();

        /** @brief `kSwapchainOutputName` 의 첨부 이름 형식입니다. 출력 목록(`RenderGraphPassDesc::_listOutput`)과 같은 규칙(대소문자 무시)으로 견주고, 프레임마다 intern 하지 않는다. */
        static const hashed_string& getSwapchainOutputName()
        {
            static const hashed_string s_name{ kSwapchainOutputName };
            return s_name;
        }

        /// 패스 이름입니다. 그래프 노드 · PSO 의 열쇠와 같은 형식이라(대소문자 무시) 프레임마다 intern 하지 않고, 로그 · GPU 표지 · 프로파일 구간은 적은 철자(`c_str` · `view`)를 그대로 쓴다.
        PROPERTY( Required, InheritKey )
        hashed_string _name;

        /** @brief 패스 종류입니다. 디스패치와 PSO 생성이 같은 값을 본다. */
        PROPERTY()
        RenderPassKind _type{ RenderPassKind::Invalid };

        /// 입력 · 출력 · 깊이 첨부 이름은 실행 열쇠와 같은 `hashed_string`(대소문자 무시)이다. `string` 이면 검사마다 `==` 와 대소문자 무시가 섞여 검증을 지난 `Foo` · `foo` 가 실행에서 한 첨부가 된다.
        PROPERTY( SkipIfEmpty )
        vector<hashed_string> _listInput;

        /** @brief 이 패스에서 입력의 역할을 덮는 목록입니다(`RenderPassInputRoleOverride`). 적지 않은 입력은 첨부 선언의 역할로 걸린다. 역할 바인딩 뷰 패스만 받는다(검증). */
        PROPERTY( SkipIfEmpty )
        vector<RenderPassInputRoleOverride> _listInputRole;

        PROPERTY( SkipIfEmpty )
        vector<hashed_string> _listOutput;

        /**
         * @brief 입력 · 출력 규칙(버퍼 입력 = SRV, 출력 = UAV, `RenderPipelineAsset::makeFramePassAccesses`) 밖의 접근입니다. 프레임 패스만 적는다(검증). 이름은 `_listResource` 의 버퍼다.
         * @details 간접 인자(그리기 · 디스패치가 읽는 인자 버퍼), 복사 원본, 복사 대상. 한 이름은 한 패스에서 한 접근이다(입출력과 겹치면 로드 오류 — 언리얼 RDG 패스 파라미터의 접근 하나).
         */
        PROPERTY( SkipIfEmpty )
        vector<hashed_string> _listIndirectArgs;

        PROPERTY( SkipIfEmpty )
        vector<hashed_string> _listCopySource;

        PROPERTY( SkipIfEmpty )
        vector<hashed_string> _listCopyDestination;

        /**
         * @brief 이 패스가 바인딩할 뎁스 첨부 이름입니다. 비어 있으면 뎁스 없이 엽니다.
         * @details 패스 타입마다 코드에 박으면("GBuffer 면 SceneDepth") "이 패스는 일부러 뎁스를 쓰지 않는다" 를
         *          표현할 방법이 없어, DepthPrepass 를 넣거나 빼는 구성을 바꾸려면 엔진 코드를 고쳐야 한다.
         *          선언으로 두면 파이프라인 XML 만으로 바뀐다.
         * @note 읽기와 쓰기 여부는 `_listInput` 과 `_listOutput` 이 따로 말해 준다. Transparent 는 SceneDepth 를
         *       입력으로 읽으면서 뎁스로 바인딩한다(테스트만 하고 쓰지 않는다). 그래서 출력에서
         *       유추하지 않고 별도 필드로 둔다.
         */
        PROPERTY( SkipIfEmpty )
        hashed_string _depthAttachment;

        /**
         * @brief `_depthAttachment` 의 역할입니다(깊이 첨부가 없으면 Invalid). XML 로드 시 RenderPipelineAsset 가 채웁니다.
         * @details 그림자 패스는 이 값으로 그릴 타일을 고른다 — ShadowMap 이면 방향광 캐스케이드, LocalShadowMap 이면 점광 · 스폿 타일(아틀라스 둘, 감사 RN-4).
         */
        EngineTextureRole _resolvedDepthRole{ EngineTextureRole::Invalid };

        /** @brief `_depthAttachment` 가 선언한 첨부의 번호(`RenderPipelineDesc::_listAttachment` 자리)입니다. 깊이 첨부가 없으면 비어 있다. XML 로드 시 RenderPipelineAsset 가 채웁니다. */
        optional<uint32> _resolvedDepthIndex{};

        /**
         * @brief `_listOutput` 가운데 선언한 첨부(컬러 · 깊이)의 번호입니다(선언 밖 이름 — 스왑체인 — 은 빠진다). XML 로드 시 RenderPipelineAsset 가 채웁니다.
         * @details 뷰마다 프레임마다 도는 패스 고르기(`FrameViewResources::applyViewPassSelection`)가 이름으로 선언 목록을 훑지 않고 번호로 칸을 읽는다.
         */
        vector<uint32> _listResolvedOutputIndex;

        /**
         * @brief 해석한 첨부 하나(이름, 역할)입니다. 입력 목록과 컬러 출력 목록이 같은 구조를 씁니다.
         * @details 역할은 입력이면 패스의 `_listInputRole`, 없으면 첨부가 선언한 역할(`RenderPassAttachment::_resolvedRole`)이다.
         */
        struct ResolvedAttachment
        {
            hashed_string _attachment;
            /// @brief 첨부가 기록을 둘 때(`RenderPassAttachment::_history`) 그 기록의 그래프 자원 이름(`<첨부>History`)입니다. 비면 기록이 없다. 출력이면 이 패스가 끝에 기록으로 복사한다.
            hashed_string _historyResource;
            /// @brief 그 기록의 섞는 방식입니다(`RenderPassAttachment::_history` 그대로, 기록이 없으면 None). 뷰 기록이 옮겨 사진 앞 정착이 읽는다.
            RenderHistoryBlend _historyBlend{ RenderHistoryBlend::None };
            /// @brief 이름 바인딩 풀스크린 패스가 이 첨부의 번호를 적는 PassCB 칸(입력 `g_<첨부>Index`, 기록 있는 출력 `g_<첨부>HistoryIndex`)입니다. 다른 패스는 비어 있다.
            hashed_string     _indexConstant;
            EngineTextureRole _role{ EngineTextureRole::Invalid };
            /// @brief 선언한 첨부의 번호(`RenderPipelineDesc::_listAttachment` 자리)입니다. 선언 밖 이름이면 비어 있다(컬러 출력은 늘 선언한 첨부다).
            optional<uint32> _declaredIndex{};
        };

        /**
         * @brief `_listInput` 하나하나의 (첨부 이름, 역할)입니다. XML 로드 시 RenderPipelineAsset 가 채웁니다.
         * @details 직렬화 대상이 아니다. 실행은 이 목록을 그대로 바인딩하고(역할 이름이 곧 셰이더의 `g_<Role>Index` 다),
         *          검증은 패스 타입의 계약(RenderPassInputSignature)과 대조한다. 둘이 같은 해석을 본다.
         */
        vector<ResolvedAttachment> _listResolvedInput;

        /**
         * @brief `_listOutput` 중 컬러 첨부만 선언 순서대로 모은 목록입니다(뎁스 포맷, 스왑체인, 선언되지 않은 이름은 빠집니다). 역할도 함께 가집니다.
         *        XML 로드 시 RenderPipelineAsset 가 채웁니다.
         * @details 지오메트리 패스(ForwardOpaque, GBuffer, Transparent)는 이 목록에서 컬러 타깃을 고른다. GBuffer 는 역할(GBufferAlbedo,
         *          GBufferNormal, GBufferMaterial)로 고르고, 역할이 없으면 선언 순서([0] 알베도, [1] 노멀, [2] 머티리얼)로 고른다. 주의: 첨부 이름(SceneColor, GBufferAlbedo 등)을 코드에
         *          박으면 다른 이름을 쓰는 파이프라인에서 없는 첨부를 열고, 없는 첨부의 핸들 0 은 무효라 그 패스가 빠진다.
         */
        vector<ResolvedAttachment> _listResolvedColorOutput;

        /** @brief HLSL 경로(engine/... 또는 common/...)입니다. 비면 FrameRenderer 가 패스 타입의 기본 셰이더를 씁니다. */
        PROPERTY( SkipIfEmpty )
        AssetRef<ShaderSourceAsset> _shaderPath;

        /** @brief 정점 셰이더 진입점입니다. 비면 스테이지 기본값을 씁니다(`ShaderStageInfo::resolveEntryPoint`, ShaderStageInfo::find 테이블). */
        PROPERTY( SkipIfEmpty )
        string _vertexEntryPoint;

        /** @brief 픽셀 셰이더 진입점입니다. 비면 스테이지 기본값입니다. */
        PROPERTY( SkipIfEmpty )
        string _pixelEntryPoint;

        /** @brief 컴퓨트 진입점입니다(`Compute` 패스만 적는다). 비면 스테이지 기본값입니다. */
        PROPERTY( SkipIfEmpty )
        string _computeEntryPoint;

        /** @brief 지오메트리 진입점입니다. 적으면 이 패스에 그 스테이지가 붙습니다(소스는 패스 셰이더). 머티리얼 셰이더로 그리는 패스 · 컴퓨트 패스는 쓸 수 없습니다(검증). */
        PROPERTY( SkipIfEmpty )
        string _geometryEntryPoint;

        /** @brief 헐 진입점입니다. 도메인과 함께 적고, 제어점 셋의 패치로 그립니다(검증). */
        PROPERTY( SkipIfEmpty )
        string _hullEntryPoint;

        /** @brief 도메인 진입점입니다. */
        PROPERTY( SkipIfEmpty )
        string _domainEntryPoint;

        /**
         * @brief 셰이더 매크로(퍼뮤테이션)입니다. "NAME" 또는 "NAME=VALUE" 형태로 적습니다. 한 이름은 한 번만 적는다(검증).
         * @details 열쇠는 원소의 글이다(`_base` 자식은 하나씩 더하고 `<item _op="Remove">NAME=VALUE</item>` 로 지운다 — DataInheritance 글 목록).
         *          값만 바꾸려면 옛 글을 지우고 새 글을 더한다.
         */
        PROPERTY( SkipIfEmpty, InheritKey )
        vector<string> _listPermutation;

        /**
         * @brief 이 패스가 그리는 배치의 머티리얼에 있어야 하는 define 입니다(유니티 Pass Tag `LightMode` 자리 — 예: 외곽선 패스의 `MATERIAL_OUTLINE`). 씬 메시 패스만 적는다(검증).
         * @details 비면 패스 종류 표의 기본값이다(`RenderPassKindInfo::getDefaultMaterialFilter`). 표 기본값을 지우는 표기는 두지 않는다. 유니티도 `LightMode` 가 없는 패스를 기본 태그로 그리고, 모든 배치를 그릴 패스는 그 종류의 표 기본값을 비운다.
         */
        PROPERTY( SkipIfEmpty )
        string _requiredMaterialDefine;

        /** @brief 이 패스가 빼는 배치의 머티리얼 define 입니다(G버퍼의 `MATERIAL_FORWARD_ONLY`). 비면 표의 기본값이다. 씬 메시 패스만 적는다(검증). */
        PROPERTY( SkipIfEmpty )
        string _excludedMaterialDefine;

        /** @brief 서술 칸이 표 기본값을 덮은 머티리얼 거르기입니다. XML 로드 시 RenderPipelineAsset 가 채웁니다(직렬화 대상이 아니다). 드로우 · PSO 변형 · 쿠커가 이 값 하나를 본다. */
        MaterialPassFilter _resolvedMaterialFilter;

        /**
         * @brief 모든 렌더 타깃의 블렌드 프리셋 이름입니다(`engine/render/blend_presets/default.blendpresets.xml`). 비면 불투명입니다. `_listBlendTarget` 과 함께 적을 수 없습니다(검증).
         * @details 셰이더의 출력 규약(알파를 곱했는가)에 맞춰 고른다 — 캔버스 · 안개는 `Premultiplied` 다.
         */
        PROPERTY( SkipIfEmpty )
        string _blendPreset;

        /** @brief 렌더 타깃마다 따로 적는 블렌드입니다. 하나면 모든 타깃에 같은 값이고, 둘 이상이면 컬러 출력 수와 같아야 합니다(검증). */
        PROPERTY( SkipIfEmpty )
        vector<BlendTargetState> _listBlendTarget;

        /** @brief `FixedRenderState` 칸과 블렌드를 합친 PSO 값입니다. XML 로드 시 RenderPipelineAsset 가 채웁니다(직렬화 대상이 아니다). */
        RenderState _resolvedRenderState;

        /**
         * @brief 이 패스가 도는 최소 후처리 품질(`gv_postQuality`, 사용자 설정 graphics.postQuality 의 선택지 순번 0 낮음 ~ 3 최고)입니다. 0 이면 늘 돕니다.
         * @details 품질이 이보다 낮으면 후처리를 끈 뷰와 같이 건너뛴다(원본을 넘기거나 기본 클리어 — SSAO 는 가림 없음). 그래서 건너뛸 수 있는 타입
         *          (`RenderPassKindInfo::shouldSkipWithoutPostProcess`)만 0 보다 큰 값을 받는다(검증이 막는다). 언리얼 sg.PostProcessQuality 에 해당한다.
         */
        PROPERTY()
        int32 _minPostQuality{ 0 };

        /**
         * @brief 이 패스가 도는 큐입니다. `AsyncCompute` 는 프레임 패스 중 컴퓨트 종류만 받는다(검증) — 뷰 패스 · 그래픽스 드로우(깊이 히스토리)는 그래픽스 큐다.
         * @details 능력 `RHICapabilities::_bAsyncCompute` 가 있는 백엔드(DX12 · 큐가 둘인 Vulkan 장치)는 컴퓨트 큐에서 뷰 그래프의 드로우와 겹쳐 돈다. 없으면(DX11 · GL · WebGPU)
         *          그래픽스 큐에서 같은 순서로 돈다 — 능력 표가 정한 길이다. 프레임 그래프의 뒤 그래픽스 패스와 자원을 나누는 패스도 그래픽스 큐로 계획한다(`RenderGraphQueueStep`).
         *          언리얼 `ERDGPassFlags::AsyncCompute` 자리.
         */
        PROPERTY()
        RHIQueueKind _queue{ RHIQueueKind::Graphics };

        /** @brief 일반 풀스크린 패스의 실행 방식입니다(`RenderPassExecutionMode`). Compute 는 표가 컴퓨트 구현을 가진 종류만 받는다(검증). */
        PROPERTY()
        RenderPassExecutionMode _implementation{ RenderPassExecutionMode::Pixel };

        /** @brief 컴퓨트 · 풀스크린 패스가 첨부를 거는 방식입니다(`RenderPassInputBinding`). Name 은 Compute · Fullscreen 패스만 적고, Fullscreen 은 Name 이어야 한다(검증). */
        PROPERTY()
        RenderPassInputBinding _inputBinding{ RenderPassInputBinding::Role };

        /** @brief 이름 바인딩 패스의 값입니다 — 컴퓨트는 선언 차례로 입력 번호 뒤의 루트 상수, 풀스크린은 PassCB 칸 `g_<이름>` 이 된다. 이름이 열쇠라 `_base` 자식은 값 하나씩 고친다. 이름 바인딩 패스만 적는다(검증). */
        PROPERTY( SkipIfEmpty )
        vector<RenderPassValue> _listValue;

        /**
         * @brief 첫 컬러 출력의 지난 프레임 기록을 걸 엔진 역할 칸입니다(`EngineTextureRole` 이름. TAA · 볼륨 구름은 `GBufferAlbedo`). 비면 종류 표의 기본값(`RenderPassKindInfo::_defaultHistoryRole`)이다.
         * @details 실행의 공통 단계가 건다(`FrameRecorder::bindOutputHistory`). 기록을 버리는 프레임은 그 칸에 이번 원본(SourceColor 입력)을 걸고, 원본 입력이 없으면 걸지 않는다.
         *          첫 출력이 기록 첨부(`_history`)여야 하고 역할 바인딩으로 그리는 그래픽스 패스만 적는다(검증). 이름 바인딩 패스는 `g_<출력>HistoryIndex` 로 받는다.
         */
        PROPERTY( SkipIfEmpty )
        string _historyRole;

        /** @brief `_historyRole`(비면 표 기본값)을 해석한 역할(없으면 Invalid)입니다. XML 로드 시 RenderPipelineAsset 가 채웁니다(직렬화 대상이 아니다). */
        EngineTextureRole _resolvedHistoryRole{ EngineTextureRole::Invalid };

        /**
         * @brief 이 패스가 시간 누적의 기준이다. 첫 출력의 기록이 이어지는 동안 뷰-투영에 서브픽셀 지터를 싣는다(`FrameRecorder::applyViewProjection`).
         * @details 첫 출력이 기록 첨부여야 하고 파이프라인에 하나만 둔다. TAA 는 적어야 한다(검증). 패스 종류를 보지 않으므로 새 시간 누적 패스(Fullscreen)도 이 칸만 적으면 지터를 받는다.
         */
        PROPERTY()
        uint8 _bTemporalJitter : 1;
        /**
         * @brief 이 패스의 렌더 패스를 닫지 않고 열어 둔다(`IRHIPassCommandList::suspendRenderPass`). 다음에 같은 첨부를 여는 패스가 이어 그린다. XML 로드 시 RenderPipelineAsset 가 채운다(직렬화 대상이 아니다).
         * @details 다음 오프너(이 패스의 첨부를 쓰는 다음 패스)가 같은 첨부 집합 · 차례로 열고 그 첨부를 텍스처로 읽지 않을 때만 켠다(`RenderPipelineAsset::resolveRenderPassGroups`). 예측일 뿐이다 —
         *          사이에 돈 패스 · 전이가 있으면 기록이 그 앞에서 닫으므로 틀려도 그림은 같다(언리얼 RDG 가 컴파일 때 정하는 렌더 패스 병합 자리).
         */
        uint8 _bSuspendRenderPass : 1;
        /**
         * @brief 뷰에서 빠질 수 있는 패스다 — 컬러 출력을 모두 혼자 쓰고 출력 밖에 남는 일이 없다. XML 로드 시 RenderPipelineAsset 가 한 번 구한다(직렬화 대상이 아니다).
         * @details 출력을 혼자 써야 그 이름을 원본에 잇거나 비워도 다른 쓰기와 섞이지 않는다(꺼질 수 있는 효과는 로드 검증 3-6 · 3-7 이 그것을 요구한다).
         *          출력 밖에 남는 일은 표의 칸(`kHasSideEffects` — 바깥 UAV · 되읽기)과 주 출력 쓰기 · 깊이 쓰기 · 기록 첨부 쓰기다(다음 프레임 · 뒤 패스가 읽는다).
         *          일반 풀스크린 · 원본 잇기 · 읽는 쪽 없으면 빠지는 종류는 기록 첨부를 써도 고른다. 서술은 로드 뒤 바뀌지 않아 뷰 · 프레임마다 다시 세지 않는다(`FrameViewResources::applyViewPassSelection`).
         */
        uint8 _bSelectable : 1;
        /** @brief 파이프라인의 다른 패스가 이 패스의 컬러 출력을 읽는다. 없으면(디버그 · 스크린샷용 출력) 읽는 쪽이 없다고 빼지 않는다. XML 로드 시 RenderPipelineAsset 가 한 번 구한다(직렬화 대상이 아니다). */
        uint8                  _bConsumed         : 1;
        [[maybe_unused]] uint8 _reservedPassFlags : 4;

        /**
         * @brief 이 패스가 마지막으로 여는 첨부 가운데 뒤에 읽는 쪽이 없는 것입니다. 패스 끝 저장 동작이 DontCare 다. XML 로드 시 RenderPipelineAsset 가 채운다(직렬화 대상이 아니다).
         * @details 선언된 텍스처 읽기, 기록, 지난 프레임 잇기(`Load`), 엔진 읽기(장면 깊이 · 그림자 맵 역할)가 없을 때만 든다(`RenderPipelineAsset::validate` 의 `resolveDiscardedAttachments`).
         *          그 프레임에 추출을 건 첨부(`FrameRecorder::isAttachmentExtracted`: gpu.show · NaN 감시 · 장면 캡처)는 저장한다. 언리얼 RDG 가 추출 없는 텍스처의 마지막 쓰기를 버리는 자리다.
         */
        vector<hashed_string> _listDiscardedAttachment;

        /**
         * @brief 첨부 @p attachmentName 을 어느 패스가 RW 로 쓰거나 읽으면 true 입니다. 그 첨부는 UAV 용도로 만들어야 합니다(첨부 생성 · 나눠 쓰기 키).
         * @details 그래프 접근(`FrameRecorder` 의 패스 선언)과 같은 판정(`usesUAVOutputs` · `usesUAVInputs`)이라 컴퓨트 구현으로 도는 풀스크린 패스의 출력도 든다.
         */
        [[nodiscard]] static bool isUnorderedAccessAttachment( const vector<RenderGraphPassDesc>& listPass, const hashed_string& attachmentName, bool bNativeBindless );

        /** @brief 풀스크린 패스가 PassCB 끝에 덧붙이는 칸의 상한입니다(4 바이트 칸). PassCB 는 엔진 상수 링 슬롯(`EngineConstantRing::kSlotBytes`) 하나에 든다 — 엔진 칸 뒤에 남은 자리보다 작게 둔다. */
        static constexpr uint32 kMaxNamedPassCBParams = 16;

        /**
         * @brief `PostProcessMaterial` 패스가 맡는 블렌더블 자리입니다. 그 패스는 None 이 아니어야 하고 다른 패스는 None 이어야 한다(검증). 자리마다 패스는 하나다.
         * @details 톤맵 앞은 HDR 사이(모션 블러와 톤맵 사이), 톤맵 뒤는 LDR 사이(톤맵과 Present 사이), 톤맵 대신은 톤맵 바로 뒤에 HDR 원본을 읽어 톤맵 출력에 쓴다(언리얼 Blendable Location).
         */
        PROPERTY()
        PostProcessBlendableLocation _blendableLocation{ PostProcessBlendableLocation::None };

        RenderGraphPassDesc(); // 셰이더 종류(`ShaderSourceAsset`)가 완전한 자리(.cpp)에서 짓는다(깃발 칸은 비트필드라 생성자가 정한다)

        /** @brief 이 패스 끝에서 @p name 의 내용을 버려도 되면(`_listDiscardedAttachment`) true 입니다. 그 프레임의 추출은 부르는 쪽이 본다. */
        [[nodiscard]] bool canDiscardAttachment( const hashed_string& name ) const;

        /** @brief 이 패스가 @p name 을 컬러 출력이나 깊이 첨부로 열면 true 입니다. 여는 첨부는 입력에 적혀 있어도 차례 선언일 뿐 셰이더가 읽지 못한다(`FrameRecorder::registerDeclaredInputs`). */
        [[nodiscard]] bool usesAttachmentAsTarget( const hashed_string& name ) const;

        /** @brief 선언한 입력(`_listResolvedInput`) 중 @p role 인 첫 첨부입니다. 그 역할이 없으면 nullptr 입니다. */
        [[nodiscard]] const ResolvedAttachment* findInputByRole( EngineTextureRole role ) const;

        /**
         * @brief 이름 바인딩 컴퓨트 패스가 쓰는 루트 상수 칸 수입니다(크기 둘 + 출력 + 이름 칸). 로드 검증과 실행이 같은 차례를 이 값 하나로 본다.
         */
        [[nodiscard]] uint32 countNamedRootConstants() const { return 3u + countNamedParams(); }

        /**
         * @brief 이름으로 거는 칸 수입니다(출력 기록 + 입력 + 값). 풀스크린 패스는 이만큼을 PassCB 끝에 덧붙인다 — 상한은 `kMaxNamedPassCBParams`(로드 검증).
         * @details 출력 기록 칸은 해석한 첫 컬러 출력이 기록 첨부일 때만 든다(`ResolvedAttachment::_historyResource` — 로드가 채운 뒤에 부른다).
         */
        [[nodiscard]] uint32 countNamedParams() const
        {
            const bool bOutputHistory = _listResolvedColorOutput.empty() == false && _listResolvedColorOutput[0]._historyResource.empty() == false;
            return ( bOutputHistory ? 1u : 0u ) + static_cast<uint32>( _listResolvedInput.size() + _listValue.size() );
        }

        /**
         * @brief 풀스크린 패스가 이름으로 채우는 칸(입력 · 출력 기록 · 값)이 셰이더 PassCB 의 덧붙인 칸(`shaderslot::kPassUserParamsBegin` 뒤)과 같은 이름 집합인지 봅니다. 어긋나면 알리고 false 입니다.
         * @details PSO 를 만들 때 한 번 부른다(`FramePSOManager`). 실행은 이름으로 값을 넣기만 해서, 셰이더에 없는 이름은 조용히 버려지고 패스가 채우지 않는 칸은 늘 0 이다.
         *          유니티 Full Screen Pass 가 머티리얼 프로퍼티 이름으로 거는 자리인데, 여기는 이름이 패스 데이터라 굽기가 아니라 PSO 리플렉션과 견준다.
         * @param listPassCbMember 그 PSO 리플렉션의 PassCB 멤버(`ShaderBindingSlot::_listCbMember`)
         */
        [[nodiscard]] bool validateNamedPassCBParams( const vector<ShaderVariableInfo>& listPassCbMember ) const;

        /**
         * @brief `_listOutput` 의 컬러 첨부 포맷을 차례대로 모읍니다. 반환값은 컬러 RT 수입니다.
         * @details PSO 의 RT 포맷(`FramePSOManager::makePassPSODesc`)과 패스의 셰이더 단계(`RenderPassKindInfo::enumerateShaderStages` — 컬러가 없으면 픽셀 단계가 없다)가 같은 답을 본다.
         *          출력 선언이 아예 없으면 알 수 없으므로 @p fallbackCount 를 돌려준다(부르는 쪽이 종류 표로 정한 값). Swapchain 출력은 컬러 하나로 세고 포맷은 Unknown 이다
         *          (대상 포맷은 출력 패스가 정한다). 첨부에 없는 다른 이름은 파이프라인 로드가 이미 거절했으므로 세지 않는다 — 선언이 있으면 넘긴 수로 물러나지 않는다.
         * @param pOutFormat 컬러 포맷을 받을 배열입니다. nullptr 이면 개수만 셉니다.
         * @param capacity   @p pOutFormat 의 크기입니다. 그보다 많은 컬러 출력은 버립니다.
         */
        [[nodiscard]] uint32 collectColorOutputFormats( const vector<RenderPassAttachment>& listAttachment, RHIFormat* pOutFormat, uint32 capacity, uint32 fallbackCount ) const;

        // 아래 판정은 종류 표(`RenderPassKindInfo`)를 읽는다. 표 헤더가 이 헤더를 포함하므로 몸통은 RenderPassKindInfo.cpp 에 둔다(패스마다 한 번이라 인라인을 잃어도 된다).
        /**
         * @brief 이 패스가 이 장치에서 컴퓨트 구현(`_implementation="Compute"`)으로 도는지 반환합니다. 네이티브 bindless(DX12 · Vulkan)에서만 돌고 에뮬 백엔드는 픽셀 구현이다.
         * @details PSO 생성(`FramePSOManager`) · 실행(`FrameRecorder::prepareGenericFullscreenPass`) · 그래프 접근 · 첨부 RW 생성이 이 답 하나를 본다. 하나만 컴퓨트로 보면 UAV 용도 없는 첨부를 RW 로 묶는다.
         */
        [[nodiscard]] bool usesComputeImplementation( bool bNativeBindless ) const;
        /** @brief 지오메트리 · 헐 · 도메인 진입점이 하나라도 있는지 반환합니다. 그런 패스의 그림은 풀스크린 삼각형 하나라고 볼 수 없다. */
        [[nodiscard]] bool hasOptionalStage() const;
        /** @brief 이 패스가 컬러 출력을 컴퓨트로 쓰는지(그래프 접근 UAV · 첨부를 RW 로 만든다) 반환합니다. 컴퓨트 종류이거나 컴퓨트 구현으로 도는 패스다. */
        [[nodiscard]] bool usesUAVOutputs( bool bNativeBindless ) const;
        /**
         * @brief 이 패스가 엔진 자원 @p resource 를 이번에 쓰는지 반환합니다. 종류 표가 고르고, 종류가 같아도 서술이 고르는 자원만 서술을 본다.
         * @details 그림자 캐시 층은 점광 · 스폿 아틀라스 패스(LocalShadowMap 깊이 역할)만, 후처리 자리 사본은 그 자리(`_blendableLocation`)의 패스만 쓴다.
         */
        [[nodiscard]] bool usesEngineResource( RenderPassEngineResource resource ) const;
        /** @brief 이 패스가 입력을 RW 텍스처로 읽는지(UAV 읽기) 반환합니다. RW 칸 바인딩(`_inputBinding="Role"`)의 파이프라인 컴퓨트 패스다. 이름 바인딩은 셰이더 읽기 번호로 읽는다. */
        [[nodiscard]] bool usesUAVInputs() const;
        /** @brief 이 패스가 장치에 요구하는 능력입니다. 로드 검증이 파이프라인이 밝힌 능력과 맞대고, 렌더러는 밝힌 능력을 장치와 맞댄다. */
        [[nodiscard]] RenderPassCapability computeRequiredCapabilities() const;
        /** @brief 장치 능력 @p caps 가 받는 패스 능력입니다. 능력과 장치 칸의 대응은 `computeRequiredCapabilities` 와 같은 표 한 곳이다. */
        [[nodiscard]] static RenderPassCapability computeSupportedCapabilities( const RHICapabilities& caps );
        /** @brief 이 패스가 HDR 색을 톤맵하는지 반환합니다. 표시 부호화만 하는 것(`kPostDisplayEncodeDefine`)이 아닌 Tonemap 이거나, 퍼뮤테이션 `kPostTonemapDefine` 을 켠 Present(후처리 체인)입니다. */
        [[nodiscard]] bool usesTonemap() const;
        /**
         * @brief 이 패스가 보기 모드의 화면 버퍼를 출력 대신 낼 수 있는지 반환합니다(post_grade.hlsli `CameraGrade::applyScreenBuffer` 를 부르는 패스).
         * @details 톤맵하는 패스와, 톤맵 없이 퍼뮤테이션 `kPostDisplayEncodeDefine` 으로 표시 부호화만 하는 Tonemap(2D · 툰) · Present 다.
         */
        [[nodiscard]] bool supportsScreenBufferView() const;
        /** @brief 퍼뮤테이션 목록에 @p define 이 켜져 있는지입니다("이름" 또는 "이름=값"의 이름 부분을 견준다 — 셰이더는 `defined()` 로 본다). */
        [[nodiscard]] bool hasPermutationDefine( string_view define ) const;
        /**
         * @brief 이 패스의 컴퓨트 구현(`_implementation="Compute"`)이 컴파일할 셰이더 경로와 define 입니다. 픽셀 구현과 같은 파일 · define 에 `kPassComputeImplementationDefine` 을 더한다.
         * @details 런타임 PSO(`FramePSOManager`)와 쿠커가 함께 부른다. 진입점은 컴퓨트 스테이지 기본값(`CSMain`)이다.
         */
        [[nodiscard]] RenderPassShaderSelection selectComputeShader( const EngineDefaultAssets& engineDefaultAssets ) const;
        /**
         * @brief 이 조명 패스의 타일 종류 @p tileClass 변형이 컴파일할 셰이더 경로와 define 입니다. 조명 패스의 것에 `SW_DEFERRED_TILE_CLASS=<종류>` 를 더한다.
         * @details 런타임 PSO(`FramePSOManager` 의 타일 PSO)와 쿠커가 함께 부른다. 정점 진입점은 `kDeferredTileVertexEntryPoint` 다.
         */
        [[nodiscard]] RenderPassShaderSelection selectDeferredTileShader( uint32 tileClass, const EngineDefaultAssets& engineDefaultAssets ) const;
    };
} // namespace sw
