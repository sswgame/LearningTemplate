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
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

namespace sw
{
    class GameModeComponent;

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

        vector<hashed_string> _rescuedList{}; ///< 판에서 구한 NPC(시설을 연다). 아는 NPC 인지는 규칙을 가진 키트가 본다

        static constexpr StateFormatDesc kStateFormat{ "RNAC" };

        /** @brief 진행 파일의 바이트입니다(고른 랭크 목록과 구한 NPC 만 싣는다). 깨진 바이트 · 음수 횟수 · 비거나 겹친 NPC 는 거절하고 상태는 그대로입니다. */
        SW_DECLARE_STATE_IO();

        /** @brief 랭크 · 장신구가 @p catalog 로 닿을 수 있는 값이면 true 입니다. 읽은 파일은 이것을 거쳐야 쓴다. */
        [[nodiscard]] bool isAllowed( const RunUpgradeCatalog& catalog ) const;
        /**
         * @brief 판 @p gameMode 의 진행 파일(씬 칸 `_progressFile`)을 읽습니다. 파일이 없으면 그대로 둡니다.
         * @details 이름이 틀렸거나, 읽지 못했거나, 읽었는데 @p catalog 와 맞지 않으면(`isAllowed`) 오류를 남기고 그대로 둡니다. 그 파일은 이 실행의 `save` 가 덮지 않습니다 —
         *          거절은 `PlayerStatsSubsystem` 이 기억하므로 디렉터가 "읽었나" 깃발을 들지 않는다.
         */
        void load( const RunUpgradeCatalog& catalog, const GameModeComponent& gameMode );
        /** @brief 판 @p gameMode 의 진행 파일에 씁니다. 쓰지 못하면(이 실행이 거절한 파일 포함) 경고를 남깁니다. */
        void save( const GameModeComponent& gameMode ) const;
    };
} // namespace sw
