/**
 * @file Engine/Foundation/EngineSubsystemHost.h
 * @brief 엔진의 호스트 종류 비트입니다 — 서브시스템이 선언하는 `SubsystemHostMask` 의 뜻을 엔진이 정한다(Core 는 비트만 안다).
 * @details 언리얼 모듈의 호스트 종류(`Runtime` · `ServerOnly` · `ClientOnly`)와 서브시스템의 `ShouldCreateSubsystem` 처럼, 서브시스템이 자기가 올라갈 호스트를
 *          말하고 목록(`SubsystemCollection::initializeAll`)이 호스트 종류로 거른다. 어디서나 도는 것은 `SubsystemHostMask::All` 이다.
 */
#pragma once
#include "Core/Subsystem/Subsystem.h"

namespace sw
{
    /** @brief 엔진 호스트 종류의 비트입니다. 종류를 늘리면 비트 하나를 더하고, 그 호스트에서 돌 서브시스템 선언만 고친다. */
    struct EngineSubsystemHost
    {
        /** @brief 창 · 렌더러 · 플레이어 설정이 있는 호스트(App · 에디터)입니다. */
        static constexpr SubsystemHostMask kClient = static_cast<SubsystemHostMask>( 1 << 0 );
        /** @brief 전용 서버(Server 실행 파일)입니다. */
        static constexpr SubsystemHostMask kServer = static_cast<SubsystemHostMask>( 1 << 1 );
        /**
         * @brief 테스트 하네스입니다. 창 · GPU · 플레이어 설정 · 글꼴 · UI · 텔레메트리를 세우지 않는다(클라이언트 전용인 것은 서비스 표의 자리로만 있다).
         * @details 어디서나 도는 것(`SubsystemHostMask::All`)만 이 호스트에서 돈다 — 하네스가 클라이언트 전용 서브시스템을 넣어도 서지 않는다.
         */
        static constexpr SubsystemHostMask kTestHarness = static_cast<SubsystemHostMask>( 1 << 2 );
    };

    /**
     * @brief 호스트가 에디터를 띄우는지입니다(`-EnableEditor`). 명령줄을 읽는 호스트(App)가 한 번 정하고 개발 계층 · 모듈 관리자 · 개발 콘솔 · 런타임 UI 연결(`UIPlatformBinding`)이 그대로 받는다.
     * @details 전용 서버는 늘 Runtime 이다. 유니티의 Runtime · Editor 구분, 언리얼 `GIsEditor` 자리다. 엔진의 낮은 층에 두어 엔진 쪽 연결도 bool 없이 이 값을 받는다.
     */
    enum class HostKind : uint8
    {
        Runtime, ///< 에디터 없이 게임 · 서버만 돈다
        Editor,  ///< 에디터 인스턴스를 든다(`EditorGameModuleManager`)
    };
} // namespace sw
