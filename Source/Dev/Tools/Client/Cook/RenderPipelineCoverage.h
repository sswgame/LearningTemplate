/**
 * @file RenderPipelineCoverage.h
 * @brief 파이프라인 파일이 머티리얼과 기능을 빠짐없이 그리는지 쿠킹 때 묻는 판정입니다. 런타임은 없는 패스를 조용히 빼고 그리므로 쿠커가 먼저 멈춘다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/System/Config/Pack/PackEngineSettings.h"

namespace sw
{
    class RenderPipelineAsset;

    /** @struct RenderPipelineCoverage @brief 쿠커가 파이프라인마다 묻는 두 판정(머티리얼을 그리는 패스 · 답하지 않은 기능)입니다. */
    struct SW_DEV_TOOLS_API RenderPipelineCoverage
    {
        /// @brief `findMissingMaterialPass` 가 "장면 색을 그리는 패스가 없다" 를 알리는 글입니다(define 이름과 겹치지 않는다).
        static constexpr const utf8* kMissingSceneColorPass = "scene color pass";

        /**
         * @brief 파이프라인 @p pipeline 이 define 목록 @p listMaterialDefine 의 머티리얼에서 그리지 못하는 것입니다. 모두 그리면 nullptr 입니다.
         * @details 장면 색 패스(뷰 모드를 받는 메시 패스: 불투명 · 반투명 · 포워드 전용) 가운데 이 머티리얼의 블렌드 목록을 그리고 거르기가 받는 것이 없으면 `kMissingSceneColorPass` 다.
         *          디퍼드 G버퍼가 뺀 포워드 전용 머티리얼, 반투명 패스가 없는 파이프라인의 유리가 그렇다. 기능 패스(장면 색 패스가 아니면서 define 을 요구하는 메시 패스 종류: 외곽선 · 왜곡)의
         *          define 이 있는데 그 define 을 요구하는 패스가 없으면 그 define 을 돌려준다. 런타임은 그 기능을 조용히 빼고 그리므로 쿠커가 배포 계열 파이프라인마다 묻는다.
         *          판정은 드로우 루프와 같은 거르기(`RenderGraphPassDesc::_resolvedMaterialFilter`)다. 언리얼은 머티리얼 사용 깃발로 셰이더 맵을 거를 뿐 파이프라인에 그 패스가 있는지는 묻지 않는다.
         */
        [[nodiscard]] static const utf8* findMissingMaterialPass( const RenderPipelineAsset& pipeline, const vector<string>& listMaterialDefine );

        /**
         * @brief 패스도 없고 `_listUnsupportedFeature` 에도 적히지 않은 첫 기능입니다. 모든 기능에 답했으면 비어 있습니다.
         * @details 셰이더 쿠커가 콘텐츠의 파이프라인 파일마다 묻고 하나라도 있으면 쿠킹을 멈춘다. 로드 검증에 넣지 않은 까닭은 테스트 · 도구가 패스 몇 개짜리 파일을 읽기 때문이다.
         *          셰이딩 방식 Custom 은 패스 구성을 검사하지 않으므로 묻지 않는다(빈 값).
         */
        [[nodiscard]] static optional<RenderPipelineFeature> findUndeclaredFeature( const RenderPipelineAsset& pipeline );
    };
} // namespace sw
