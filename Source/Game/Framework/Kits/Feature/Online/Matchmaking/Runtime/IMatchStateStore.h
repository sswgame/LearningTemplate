/**
 * @file IMatchStateStore.h
 * @brief 전용 게임 서버가 진행 중인 경기 상태를 저장해 두고 재시작 뒤 되찾는 창구입니다. 게임 모듈이 include 하므로 공유 키트(Runtime)에 둡니다 — 구현은 서버 키트(`MatchStateStore`)입니다.
 * @details - 바이트의 뜻은 게임이 정합니다. 저장소 키(서버 id) · 수명 · 크기 상한 · 쓰기 순서는 구현이 맡습니다.
 *          - 언리얼 · 유니티 · Godot 엔 서버 경기 저장이 없습니다. Nakama 의 권위 있는 매치도 상태 저장은 게임 코드가 저장소에 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

namespace sw
{
    class Duration;

    /**
     * @class IMatchStateStore
     * @brief 경기 상태 바이트 한 벌을 저장 · 읽기 · 지우는 인터페이스입니다. 서비스 스레드(서버 루프)에서 부릅니다.
     */
    class IMatchStateStore
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kMatchmaking; ///< 이 인터페이스를 내는 키트다

        IMatchStateStore()          = default;
        virtual ~IMatchStateStore() = default;

        IMatchStateStore( const IMatchStateStore& )            = delete;
        IMatchStateStore& operator=( const IMatchStateStore& ) = delete;

        /**
         * @brief 이 서버가 지난 실행에 저장한 상태를 꺼냅니다. 아직 읽는 중이면 false 입니다(그동안 사람을 앉히지 않는다).
         * @param outBytes 저장한 것이 없거나, 수명이 지났거나, 읽지 못했으면 비웁니다(구현이 로그를 남긴다).
         */
        [[nodiscard]] virtual bool tryGetLoaded( vector<uint8>& outBytes ) const = 0;
        /** @brief 게임이 주기 저장에 쓸 간격입니다. */
        virtual Duration getSaveInterval() const = 0;
        /** @brief 상태를 덮어씁니다. 상한을 넘으면 쓰지 않고 오류 로그입니다. */
        virtual void save( const vector<uint8>& bytes, UnixMilliseconds now ) = 0;
        /** @brief 저장한 상태를 지웁니다(경기가 끝났다). */
        virtual void remove( UnixMilliseconds now ) = 0;
        /** @brief 맡긴 쓰기가 끝날 때까지 기다립니다(시간 제한). 게임 모듈이 내려가기 전의 마지막 저장 뒤에 부릅니다. */
        virtual void flush() = 0;
        /** @brief 명단에서 읽은 계정 @p accountID 의 경기 id 입니다. 명단에 없으면(개발 접속) 0 입니다. */
        virtual uint64 findMatchID( AccountID accountID ) const = 0;
    };
} // namespace sw
