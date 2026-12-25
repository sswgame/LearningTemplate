/**
 * @file IReplayOtherBuildHook.h
 * @brief 다른 빌드가 기록한 리플레이를 받을지 정하는 자리입니다 — 리플레이는 누가 받게 하는지 모르고 이 창구만 묻습니다.
 * @details 구현은 개발 전용 모듈 GameFrameworkDev(`Dev/Game/Character/Replay/ReplayOtherBuildHook.cpp`)가 정적 등록으로 하나 건다. CPU · CRT 가 다른 빌드끼리
 *          결정성을 대조하는 길이다(x64 가 기록한 리플레이를 ARM64 서버가 튼다). 배포는 그 소스를 짓지 않아 창구가 없고 다른 빌드의 기록을 거절한다(`ISnapshotFaultHook` 과 같은 갈림).
 *          GameFramework 는 리로드하지 않는 공유 모듈이라 등록은 이미지 수명 동안 하나다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    /** @class IReplayOtherBuildHook @brief 다른 빌드의 기록을 받을지 정하는 쪽입니다. 게임 스레드에서 부릅니다. */
    class SW_GAME_API IReplayOtherBuildHook
    {
    public:
        virtual ~IReplayOtherBuildHook() = default;

        /** @brief 빌드 id 가 다른 기록을 읽을지 답합니다. 읽은 쪽(`ReplaySubsystem::readFile`)이 경고를 남긴다. */
        [[nodiscard]] virtual bool shouldReadOtherBuild() const = 0;

        /** @brief 등록된 창구입니다. 개발 전용 소스가 없으면(배포) nullptr 입니다. */
        [[nodiscard]] static const IReplayOtherBuildHook* find();

        /** @brief 창구를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다(이미지에 하나다). */
        [[nodiscard]] static Subscription subscribe( const IReplayOtherBuildHook* pOtherBuildHook );

        /** @struct Registrar @brief 개발 전용 소스가 정적 객체로 창구를 겁니다(이미지에 하나). 공통 틀 `StaticRegistrar` 라 건 이미지가 내려가면 뗀다. */
        SW_DEFINE_STATIC_REGISTRAR( Registrar, const IReplayOtherBuildHook*, &IReplayOtherBuildHook::subscribe );
    };
} // namespace sw
