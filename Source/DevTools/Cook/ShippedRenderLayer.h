/**
 * @file ShippedRenderLayer.h
 * @brief 배포 렌더러가 읽을 수 있는 엔진 설정 층(바탕 · 플랫폼 층 × 품질 단계)의 렌더 설정입니다. 쿠커가 플랫폼마다의 파이프라인 계열 · 스케일러빌리티를 묻는 자리입니다.
 * @details 셰이더 쿠킹(머티리얼 × 파이프라인, `ShaderCookRequestCollector`)과 씬 쿠킹(씬 컴포넌트 기능 × 파이프라인, `SceneCooker`)이 같은 목록을 읽는다.
 *          언리얼 쿠커가 대상 플랫폼 ini · 장치 프로필을 읽는 자리다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Config/EngineConfig.h"
#include "Engine/Config/PackEngineSettings.h"

namespace sw
{
    /**
     * @struct ShippedRenderLayer
     * @brief 설정 층 하나(출처 파일 + 품질 단계)를 런타임과 같은 합치기 · 엄격 읽기로 읽은 렌더 설정입니다.
     */
    struct ShippedRenderLayer
    {
        string       _sourceName; ///< 로그에 쓰는 출처(설정 파일, 품질 단계가 있으면 `파일 [단계]`)
        RenderConfig _render;     ///< 그 층의 렌더 설정(`EngineConfig::_render`)

        /**
         * @brief 이 층이 기능 @p feature 를 일부러 끄면(스케일러빌리티) true 입니다. 끈 기능은 파이프라인에 패스가 없어도 쿠킹 오류가 아닙니다.
         * @details 볼륨 구름은 `SkyCloudConfig::_bVolumetric`, 볼륨 안개는 `VolumetricFogConfig::_bVolumetric` 이 끈다(런타임도 같은 칸으로 끈다). 언리얼 장치 프로필의 `r.VolumetricCloud` · `r.VolumetricFog` 자리다.
         *          피사계 심도 · 모션 블러는 `RenderConfig::_bDepthOfField` · `_bMotionBlur` 가 끈다(`r.DepthOfFieldQuality` · `r.MotionBlurQuality`).
         *          끄는 칸이 없는 기능(DBuffer 데칼 · 깊이 프리패스 · 화면 효과)은 false 다.
         */
        [[nodiscard]] bool isScaledOff( RenderPipelineFeature feature ) const;
        /** @brief 이 층에서 기능 @p feature 를 켜고 끄는 칸입니다(`isScaledOff` 가 읽는 칸). 층에 칸이 없는 기능이면 nullptr 입니다. */
        [[nodiscard]] const bool* findEnabledFlag( RenderPipelineFeature feature ) const;

        /**
         * @brief 프로젝트의 바탕 설정(Config/Engine/EngineConfig.json), 플랫폼 층(Config/Platform/<플랫폼>/EngineConfig.json, `PlatformConfigOverride::apply`), 품질 단계(RenderQuality.json, `RenderQualityOverride::apply`)를
         *        모두 곱해 @p outList 끝에 더합니다. 단계 없는 판도 하나씩 든다.
         * @return 파일을 읽지 못했거나 합친 설정이 엄격 읽기를 통과하지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool collect( vector<ShippedRenderLayer>& outList );
        /** @brief @p listLayer 의 파이프라인 계열(`RenderConfig::_listRenderPipeline`) 합집합을 처음 나온 차례로 @p outListPath 에 모읍니다. */
        static void collectPipelinePaths( const vector<ShippedRenderLayer>& listLayer, vector<string>& outListPath );
    };
} // namespace sw
