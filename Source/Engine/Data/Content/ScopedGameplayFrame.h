/**
 * @file ScopedGameplayFrame.h
 * @brief 동기 읽기가 없어야 하는 플레이 프레임 구간(`ScopedGameplayFrame`)과, 그 안에서 읽어도 되는 구간(`ScopedSyncReadAllowance`)입니다.
 * @details 플레이 프레임 안에서 이 스레드가 에셋 입구(`AssetIO`)로 읽거나 다른 스레드의 로드를 기다리면(`AssetLoadOperation::wait`) 개발 도구가 경로마다 한 번 알린다.
 *          언리얼이 게임 스레드의 `FlushAsyncLoading` 을 로그로 알리는 자리다(기억에 의존한 비교). 배포에는 저장도 호출도 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @class ScopedGameplayFrame
     * @brief 게임 스레드가 플레이 중인 월드의 한 프레임 몫(틱 · 이벤트 · UI · 게임 인스턴스)을 도는 동안입니다. 시작 · 씬 전환 · 다시 읽기 · 미리보기 단계는 열지 않는다.
     */
    class SW_API ScopedGameplayFrame
    {
    public:
        /** @brief @p bGameplayRunning(`SceneSubsystem::isGameplayRunning`)이 false 면 아무것도 하지 않습니다. */
        explicit ScopedGameplayFrame( bool bGameplayRunning );
        ~ScopedGameplayFrame();
        ScopedGameplayFrame( const ScopedGameplayFrame& )            = delete;
        ScopedGameplayFrame& operator=( const ScopedGameplayFrame& ) = delete;

    private:
        uint8 _bActive : 1;
    };

    /**
     * @class ScopedSyncReadAllowance
     * @brief 사는 동안 이 스레드의 동기 읽기를 허용합니다. 화면이 가려진 로딩 화면과, 결정적 실행이 비동기 요청을 낸 자리에서 끝내는 로드 일감만 쥔다.
     * @details 만든 스레드에서 없앤다. 읽는 곳마다 달아 경고를 끄는 데 쓰지 않는다 — 그 읽기는 미리 읽거나 비동기로 바꾼다.
     */
    class SW_API ScopedSyncReadAllowance
    {
    public:
        ScopedSyncReadAllowance();
        ~ScopedSyncReadAllowance();
        ScopedSyncReadAllowance( const ScopedSyncReadAllowance& )            = delete;
        ScopedSyncReadAllowance& operator=( const ScopedSyncReadAllowance& ) = delete;
    };
} // namespace sw
