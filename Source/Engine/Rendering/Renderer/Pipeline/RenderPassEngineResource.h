/**
 * @file RenderPassEngineResource.h
 * @brief 패스 종류가 스스로 쓰는 엔진 자원의 목록입니다. 종류 표(`RenderPassTypeInfo::usesEngineResource`)가 종류마다 고르고, 이름 · 접근은 렌더러의 뷰 그래프 자원(`ViewGraphResource`)이 정한다.
 * @details 파이프라인 XML 은 첨부만 적는다. 첨부 밖의 자원을 종류마다 if 로 늘어놓지 않고 표 칸 하나로 선언한다 — 언리얼 RDG 의 패스 파라미터 · 유니티 Render Graph 의 `UseTexture` 자리다.
 *          표 헤더(RenderPassTypeInfo.h)를 끌어오지 않도록 열거만 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <limits>

namespace sw
{
    /**
     * @enum RenderPassEngineResource
     * @brief 패스 종류가 쓰는 엔진 자원 하나입니다. 접근의 차례는 열거 차례다.
     */
    ENUM()
    enum class RenderPassEngineResource : uint8
    {
        UpscaleIntermediate,           ///< FSR 1 중간 RT — EASU 가 그리고 같은 패스의 RCAS 가 읽는다(Present)
        DeferredTileArgs,              ///< 타일 분류의 간접 인자 — 같은 패스의 컴퓨트가 쓰고 간접 그리기가 읽는다(Lighting)
        DeferredTileList,              ///< 타일 분류의 타일 목록(Lighting)
        ShadowCacheLayer,              ///< 그림자 캐시 층 — 점광 · 스폿 아틀라스 패스(LocalShadowMap 깊이 역할)만 다시 그리고 같은 패스의 복원이 읽는다
        PostProcessChainBeforeTonemap, ///< 톤맵 앞 자리 후처리 머티리얼의 앞 결과 사본 — 그 자리의 패스만 쓴다
        PostProcessChainAfterTonemap,  ///< 톤맵 뒤 자리 후처리 머티리얼의 앞 결과 사본 — 그 자리의 패스만 쓴다
        DepthHistory,                  ///< 깊이 사본(HZB 의 원본)
        HZB,                           ///< 깊이 피라미드
        HZBTiles,                      ///< 가림 타일(HZB 의 타일 한 단)
        CullArgs,                      ///< 컬링 간접 인자
        CullVisibleInstances,          ///< 컬링이 남긴 인스턴스
        CullLODState,                  ///< 컬링의 LOD 상태
        OccludedOrders,                ///< 앞 단계에서 가려진 차례(2 단계 가림)
        SceneDepthAttachment,          ///< 장면 깊이 첨부의 깊이 쓰기 — 첨부라 뷰 그래프 자원이 아니다(부르는 쪽이 첨부 접근으로 더한다)
        Count,
    };
    static_assert( static_cast<uint32>( RenderPassEngineResource::Count ) <= std::numeric_limits<uint32>::digits, "엔진 자원 칸은 uint32 비트 집합이다" );
} // namespace sw
