#pragma once
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/System/Config/GameCookRules.h"
#include "Engine/System/Config/IConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 돌리는 게임의 프리셋(`Config/Game/<게임>.json`)입니다 — 팩을 찾는 팩 루트와, 팩 쿠커가 엔진 규칙 뒤에 합치는 그 게임의 쿠킹 규칙을 가집니다.
     * @details 게임의 나머지 설정은 팩의 `*.gamesettings.xml` 하나가 원본이다(엔진이 읽는 칸은 `<Engine>` 요소 — `PackEngineSettings`, 시작 씬 등은
     *          `GameSettings`). Dev 는 빌드의 활성 게임의 파일을 읽는다(`GameSelection::getConfigPath`, 폴더는 `config::kDirRuntimeGamePreset`).
     *          Shipping 은 베이크한 게임의 파일을 생성 헤더로 베이크해 넣어 디스크의 Config/Game 을 요구하지 않습니다.
     *          팩 루트는 `DataPath` 라 데이터 읽기만 넣는다 — 파일 없이 만든 `GameConfig{}` 는 쓸 수 있는 값이 아니다(읽기 전에 쓰면 Debug 어서션).
     */
    REFLECT()
    struct SW_API GameConfig : IConfig
    {
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _packRoot; ///< 활성 게임 팩의 에셋 경로(`game`) — 팩 마운트 · 게임 도메인 경로가 이것으로 풀린다

        PROPERTY( Required )
        string _gameName; ///< 게임 이름(소문자, 예: `hub`). 텔레메트리 · 사용자 설정 · 플레이어 통계 · 전역 변수 프리셋의 게임별 자리가 이 이름을 쓴다

        PROPERTY()
        GameCookRules _cookRules; ///< 팩 쿠커가 엔진 쿠킹 규칙 뒤에 합치는 이 게임의 규칙(`PackCookRules::mergeGameRules`). 쿠킹만 읽는다

        // 정적 창구는 두지 않는다 — 소유자는 `ConfigSubsystem` 이고 쓰는 쪽이 범위 창구(`EngineScopeUtil` · `GameInstanceSubsystem` · `EditorSubsystem` 의 `getSubsystem<const GameConfig>()`)로 찾는다.

        SW_SUBSYSTEM_SLOT_WITH( GameConfig, const GameConfig, SubsystemSlot, Required, GameVisible );
    };
} // namespace sw
