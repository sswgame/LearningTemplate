/**
 * @file RunAccountProgress.h
 * @brief 로그라이트 판을 넘는 계정 진행(영구 강화 · 난이도 조건 · 인연 장신구 · 금화 · 횟수)의 저장 형식입니다.
 * @details 저장 자리는 `PlayerStatsSubsystem` 의 진행 파일(스팀 클라우드 자리)이다. 파일은 바깥 입력이라 카탈로그에 없는 id · 다른 종류 · 최대를 넘는 랭크가 있으면 통째로 거절한다.
 *          거절한 파일은 덮어쓰지 않는다(`PlayerStatsSubsystem` 이 기억한다).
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

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameModeComponent;

    /** @brief 계정 진행 한 벌입니다. */
    REFLECT( DevReflect )
    struct SW_GAME_API RunAccountProgress
    {
        REFLECT_BODY( DevReflect );
        RunBuild      _permanent{};  ///< 영구 강화
        RunBuild      _conditions{}; ///< 건 난이도 조건
        RunBuild      _bondBuild{};  ///< 인연 장신구마다 쌓은 랭크
        hashed_string _keepsakeID{}; ///< 건 장신구(비면 없음)
        int32         _gold{ 0 };
        int32         _runCount{ 0 };
        int32         _deathCount{ 0 };
        int32         _heatCleared{ 0 }; ///< 이긴 판의 가장 높은 열기

        vector<hashed_string> _listRescued{}; ///< 판에서 구한 NPC(시설을 연다). 아는 NPC 인지는 규칙을 가진 키트가 본다

        static constexpr StateFormatDesc kStateFormat{ "RNAC" };

        /** @brief 진행 파일의 바이트입니다(고른 랭크 목록과 구한 NPC 만 싣는다). 깨진 바이트 · 음수 횟수 · 비거나 겹친 NPC 는 거절하고 상태는 그대로입니다. */
        SW_DECLARE_STATE_IO();

        /**
         * @brief 판 @p gameMode 의 진행 파일을 읽습니다(`PlayerStatsSubsystem::openProgress`). 파일 이름이 틀렸으면 false 입니다 — 디렉터는 판을 열지 않습니다.
         * @details 읽혔어도 @p catalog 와 맞지 않으면(`isAllowed`) 거절을 알리고(`refuseProgress`) 값을 그대로 둔다. 저장 · 비우기는 `PlayerStatsSubsystem` 을 바로 부른다.
         */
        [[nodiscard]] bool open( const RunUpgradeCatalog& catalog, const GameModeComponent& gameMode );

    private:
        /** @brief 랭크 · 장신구가 @p catalog 로 닿을 수 있는 값이면 true 입니다. 읽은 파일은 이것을 거쳐야 쓴다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool isAllowed( const RunUpgradeCatalog& catalog ) const;
    };
} // namespace sw
