/**
 * @file ModuleDependencyOrder.h
 * @brief 모듈 이름 → 의존 모듈 이름 표에서 연쇄 리로드 대상과 순서를 정합니다(`ModuleHotReloadManager` 의 리로드 · 종료가 쓴다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

namespace sw
{
    /** @brief 파일 · 라이브러리 없이 도는 모듈 의존 그래프 계산입니다. */
    struct ModuleDependencyOrder
    {
        /** @brief 모듈 이름 → 의존 모듈 이름입니다. 표에 없는 이름(Engine 처럼 처음부터 링크된 것)은 그래프 밖 의존입니다. */
        using DependsOnMap = unordered_map<string, vector<string>>;

        /**
         * @brief @p root 와 그것에 (간접으로라도) 의존하는 모듈 이름을 @p outListUnique 에 중복 없이 덧붙입니다.
         * @details @p outListUnique 에 이미 든 이름은 다시 넣지 않습니다. 표에 없는 @p root 는 아무것도 더하지 않습니다. 순환이 있어도 끝납니다.
         */
        static void collectDependentClosure( const DependsOnMap& mapDependsOn, string_view root, vector<string>& outListUnique );
        /**
         * @brief @p listModuleName 가운데 표에 든 모듈을 의존 순서(의존되는 쪽 먼저)로 정렬합니다.
         * @details 준비된 모듈 가운데 이름이 앞인 것이 먼저라(`DependencyGraph::sortByName`, 모듈 적재 순서와 같은 규칙) 입력 순서와 무관하게 결과가 같습니다.
         * @return 순환이 있으면 그 경로를 로그로 남기고 false 입니다(@p outListOrdered 는 빕니다).
         */
        [[nodiscard]] static bool sortByDependency( const DependsOnMap& mapDependsOn, const vector<string>& listModuleName, vector<string>& outListOrdered );
    };
} // namespace sw
