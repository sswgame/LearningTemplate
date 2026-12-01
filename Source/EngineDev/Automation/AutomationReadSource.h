/**
 * @file AutomationReadSource.h
 * @brief 감시 값 · 시나리오 단계가 무엇을 따라 읽는지(`AutomationReadSource`)입니다. 감시 값 등록(`SW_AUTOMATION_WATCH` 계열)과 단계 등록(`SW_AUTOMATION_STEP`)이 함께 쓴다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /**
     * @brief 감시 값 · 단계가 무엇을 따라 읽는가입니다. 등록 매크로의 마지막 인자(`Simulation` · `Render`)로 꼭 적는다. 빠뜨리면 매크로 인자 수가 맞지 않아 컴파일되지 않는다.
     * @details `<WaitUntil>` 은 `Simulation` 감시 값을 그리지 않는 프레임(`SimulationOnlyFrameCounterSubsystem`, `<AdvanceSimulation>` 과 같은 길)으로 기다리고, `Render` 감시 값만 그리며 기다린다.
     *          뒤에 `Render` 단계가 있어도 그리며 기다린다(`AutomationRunner::canWaitWithoutDrawing`).
     *          그리지 않는 프레임에도 게임 스레드 프레임(입력 · 씬 틱 · UI 레이아웃 · ImGui 프레임 · 패킷 짓기의 LOD · 그려진 화면비)은 그대로 돈다. 렌더 스레드가 패스를 기록하거나 GPU 가 돌아야
     *          바뀌는 것(GPU 판독 · 시간 · 정착 · 그린 프레임 수 · 컬링 통계 · 글리프 배치 · 미리보기 장면 · 굽기 · 화면과 창 캡처 · 뷰포트 고르기)을 읽으면 `Render` 다. 애매하면 `Render` 로 둔다.
     *          언리얼 Automation 의 latent command 는 모두 그리는 틱에서 돌고 Gauntlet · 기능 테스트는 `-nullrhi` 로 통째로 그리지 않는다. 여기서는 등록마다 고른다.
     */
    enum class AutomationReadSource : uint8
    {
        Simulation, ///< 게임 상태 · 컴포넌트 값 · 이벤트 · 입력 · 바깥 일(파일 · 프로세스)
        Render,     ///< 렌더 스레드 · GPU 가 낸 것(그린 화면 포함)
    };
} // namespace sw
