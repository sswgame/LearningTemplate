/**
 * @file DevToolsAssetWriteAccess.h
 * @brief 개발 도구 층에서 콘텐츠를 쓰는 주인이 쓰는 경로(`AssetWriteAccess::toWritablePath`)를 받는 곳입니다.
 * @details 엔진의 허가는 이 형식을 모르고 `KeyIssuer<AssetWriteAccess>` 만 친구로 받는다. 개발 도구의 어느 클래스가 콘텐츠를 쓰는지는 아래 친구 목록이 정한다(`DevToolsThreadAccess` 와 같은 꼴).
 */
#pragma once
#include "Engine/Data/Content/AssetWriteAccess.h"

namespace sw
{
    class AutomationEvaluator;
    struct MaterialGraphGeneratedPaths;

    /** @struct DevToolsAssetWriteAccess @brief 아래 개발 도구 주인에게만 쓰는 경로를 냅니다. */
    struct DevToolsAssetWriteAccess : private KeyIssuer<AssetWriteAccess>
    {
    private:
        friend class AutomationEvaluator;          // 골든 이미지 · 메타 기록
        friend struct MaterialGraphGeneratedPaths; // 머티리얼 그래프 생성물

        [[nodiscard]] static AbsolutePath toWritablePath( const DiskPath& path ) { return issueKey().toWritablePath( path ); }
    };
} // namespace sw
