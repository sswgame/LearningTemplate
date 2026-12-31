/**
 * @file IGameplayReadListener.h
 * @brief 플레이 프레임 안의 동기 읽기를 알리는 개발 구현의 인터페이스입니다. 런타임은 구간과 읽기를 알리기만 한다.
 * @details 거는 대상은 `DevCallTable::_gameplayRead` 이고 구현은 `Dev/Tools/Profiling/AssetLoadProfilerSubsystem.cpp` 다.
 */
#pragma once
#include "Core/Container/string.h"

namespace sw
{
    /**
     * @class IGameplayReadListener
     * @brief 부른 스레드의 구간 깊이와 읽기를 받습니다. 어느 스레드에서든 부른다 — 구간은 연 스레드의 것이라 워커의 읽기는 플레이 프레임에 들지 않는다.
     */
    class IGameplayReadListener
    {
    public:
        virtual ~IGameplayReadListener() = default;

        /** @brief 플레이 프레임에 들어왔거나(@p bEntered) 나갔습니다(`ScopedGameplayFrame`). 겹칠 수 있다. */
        virtual void onGameplayFrameChanged( bool bEntered ) const = 0;
        /** @brief 동기 읽기를 허용하는 구간에 들어왔거나(@p bEntered) 나갔습니다(`ScopedSyncReadAllowance`). 겹칠 수 있다. */
        virtual void onSyncReadAllowanceChanged( bool bEntered ) const = 0;
        /** @brief 부른 스레드가 파일을 읽거나 다른 스레드의 읽기를 기다리기 시작합니다. */
        virtual void onSyncReadStarted() const = 0;
        /** @brief 앞서 알린 읽기나 기다림이 끝났습니다. @p path 는 에셋 id 나 디스크 경로다. */
        virtual void onSyncReadFinished( string_view path ) const = 0;
    };
} // namespace sw
