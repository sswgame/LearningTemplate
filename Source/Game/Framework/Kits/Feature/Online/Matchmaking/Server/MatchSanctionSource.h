/**
 * @file MatchSanctionSource.h
 * @brief 매칭 제한(`ServiceSanctionKind::MatchBan`)이 걸린 계정인지 묻는 창과 저장소 구현입니다. 대기열은 파티원 전원을, 바인딩은 로비에 들어오는 계정을 묻습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

namespace sw
{
    /** @class IMatchSanctionSource @brief 매칭 제한 확인 창입니다. 서비스 스레드에서만 씁니다. */
    class IMatchSanctionSource
    {
    public:
        /** @brief 인자는 (확인 태그, 결과)입니다. Ok, `MatchBanned`, 읽지 못했으면 `kUnavailable`(막힌 것처럼 다룬다)입니다. */
        using ReadDelegate = Delegate<void( uint64, MatchmakingServiceResult )>;

        IMatchSanctionSource()          = default;
        virtual ~IMatchSanctionSource() = default;

        IMatchSanctionSource( const IMatchSanctionSource& )            = delete;
        IMatchSanctionSource& operator=( const IMatchSanctionSource& ) = delete;

        /** @brief @p listAccount 가운데 지금(@p now) 매칭 제한이 걸린 계정이 있는지 묻습니다. 답은 @p onRead 로 오며 부른 자리에서 바로 올 수도 있습니다. */
        virtual void requestMatchBan( uint64 checkTag, const vector<AccountID>& listAccount, UnixMilliseconds now, const ReadDelegate& onRead ) = 0;
    };
} // namespace sw

namespace sw
{
    /** @class MatchSanctionSource @brief 제재 레코드(`service_sanction`)를 읽는 구현입니다. 물을 때마다 읽으므로 새로 건 제한이 다음 줄 서기부터 걸립니다. */
    class SW_KIT_SERVER_API MatchSanctionSource final : public IMatchSanctionSource
    {
    public:
        MatchSanctionSource() = default;

        /** @brief 저장소를 빌려 씁니다. 없으면 모든 확인이 `kUnavailable` 입니다. */
        void linkStore( ServiceStore* pStore ) { _store.linkStore( pStore ); }
        /** @brief 맡긴 읽기를 거두고 저장소를 놓습니다. */
        void shutdown();

        void requestMatchBan( uint64 checkTag, const vector<AccountID>& listAccount, UnixMilliseconds now, const ReadDelegate& onRead ) override;

    private:
        ServiceStoreTracker _store{};
    };
} // namespace sw
