/**
 * @file DevSceneIterationAccess.h
 * @brief 개발 층(EngineDev · DevTools · GameFrameworkDev · 에디터)이 씬 전체 순회 열쇠(`SceneIterationKey`)를 받는 공용 공급자입니다(감시 값 · 개발 명령 · 서버 자세 겹침 · 상태 해시 단계 · HUD).
 * @details 런타임 타깃(엔진 · 게임 프레임워크 · 키트 · 게임)의 일반 소스는 `Dev` 칸을 include 할 수 없어(`Config/Build/Layers/TargetLayers.toml` 의 `[guard]`) 컴포넌트 틱이 이 공급자에 닿지 못한다.
 *          게임의 개발 전용 `Dev/` 폴더만 `[devAllow]` 로 `Dev/Engine` 을 보지만 그곳은 틱 코드가 아니다. `Dev/Engine` 에 두는 까닭: EngineDev 가 DevTools 를 볼 수 없어서다.
 */
#pragma once
#include "Engine/Base/SceneIterationKey.h"

namespace sw
{
    /** @struct DevSceneIterationAccess @brief 개발 도구의 순회 열쇠를 냅니다. */
    struct DevSceneIterationAccess : private PassKeyAccess<SceneIterationKey> // 인라인 함수 하나라 내보내지 않는다 — DevTools 를 링크하지 않는 에디터 플러그인도 이 열쇠를 받는다
    {
        static SceneIterationKey getKey() { return makeKey(); }
    };
} // namespace sw
