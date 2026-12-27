#include "pch.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    namespace
    {
        /** @brief 걸 카탈로그가 없습니다 — 디렉터가 씬 칸의 경로로 읽습니다. 미니게임의 `features` 가 키트 모듈을 요구하는 이름입니다. */
        [[nodiscard]] bool activateAreaSurvival( ScopedGameFeature& /*scope*/ )
        {
            return true;
        }
    } // namespace

    SW_GAME_FEATURE( AreaSurvival, &activateAreaSurvival );
} // namespace sw
