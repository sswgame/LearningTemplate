/**
 * @file RunAccountProgress.h
 * @brief 로그라이트 판을 넘는 계정 진행(영구 강화 · 난이도 조건 · 인연 장신구 · 금화 · 횟수)의 저장 형식입니다.
 * @details 저장 자리는 `PlayerStatsSubsystem` 의 진행 파일(스팀 클라우드 자리)이다. 파일은 바깥 입력이라 카탈로그에 없는 id · 다른 종류 · 최대를 넘는 랭크가 있으면 통째로 거절한다.
 *          거절한 파일은 덮어쓰지 않는다(`load` 가 false 면 부르는 쪽이 저장하지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

namespace sw
{
    /** @brief 계정 진행 한 벌입니다. */
    struct SW_GAME_API RunAccountProgress
    {
        RunBuild      _permanent{};  ///< 영구 강화
        RunBuild      _conditions{}; ///< 건 난이도 조건
        RunBuild      _bondBuild{};  ///< 인연 장신구마다 쌓은 랭크
        hashed_string _keepsakeID{}; ///< 건 장신구(비면 없음)
        int32         _gold{ 0 };
        int32         _runCount{ 0 };
        int32         _deathCount{ 0 };
        int32         _heatCleared{ 0 }; ///< 이긴 판의 가장 높은 열기

        /** @brief `gold=3` · `permanent=lamp:2` 꼴의 줄들입니다. */
        string toText() const;
        /** @brief @p text 를 읽습니다. 틀린 줄이 하나라도 있으면 false 이고 상태는 그대로입니다. */
        [[nodiscard]] bool fromText( const RunUpgradeCatalog& catalog, string_view text );
        /** @brief 진행 파일 @p fileName 을 읽습니다. 파일이 없으면 그대로 두고 true, 읽었는데 틀렸으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool load( const RunUpgradeCatalog& catalog, string_view fileName );
        /** @brief 진행 파일에 씁니다. 쓰지 못하면 경고를 남깁니다. */
        void save( string_view fileName ) const;
    };
} // namespace sw
