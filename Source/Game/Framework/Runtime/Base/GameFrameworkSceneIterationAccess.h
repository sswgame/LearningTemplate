/**
 * @file GameFrameworkSceneIterationAccess.h
 * @brief GameFramework 런타임의 씬 순회 주인이 씬 전체 순회 열쇠(`SceneIterationKey`)를 받는 곳입니다.
 * @details 엔진의 열쇠는 이 형식을 모르고 `PassKeyAccess<SceneIterationKey>` 만 친구로 받는다. 어느 클래스가 씬을 도는지는 아래 친구 목록이 정한다.
 *          개발 도구 공급자(`DevSceneIterationAccess`)와 달리 누구나 꺼내 쓰지 못한다. 이 층에는 컴포넌트 틱 코드가 있어서다.
 *          키트 클래스는 이 목록에 두지 않는다. 런타임 헤더가 키트 이름을 알게 되기 때문이다. 키트는 런타임 틀이 인자로 넘긴 열쇠를 쓴다
 *          (넷 키트의 번호표 잡기는 `NetSessionComponent::onNetSessionBegin` 의 열쇠).
 */
#pragma once
#include "Engine/Base/SceneIterationKey.h"

namespace sw
{
    class GameStateSnapshot;
    class ControlSystem;
    class NetSessionComponent;

    /** @struct GameFrameworkSceneIterationAccess @brief 아래 GameFramework 주인에게만 씬 순회 열쇠를 냅니다. */
    struct GameFrameworkSceneIterationAccess : private PassKeyAccess<SceneIterationKey>
    {
    private:
        friend class GameStateSnapshot;   // 저장 · 복원(씬 오브젝트 직렬화, 컴포넌트 상태 캡처)
        friend class ControlSystem;       // 리플레이 상태 해시 — 기록과 재생 모두 조종 단계 첫머리 한 곳에서만 잰다(게임 스레드 프레임 시스템)
        friend class NetSessionComponent; // 넷 세션 시작 훅에 넘긴다(파생 키트가 넷 번호표를 잡는다)

        static SceneIterationKey getKey() { return makeKey(); }
    };
} // namespace sw
