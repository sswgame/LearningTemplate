/**
 * @file StashRequestTracker.h
 * @brief 계정 공유 창고 화면이 내는 요청과 그 답의 수입니다. 창고에 든 것과 칸 수는 경제 클라이언트(`EconomyClient::getStashAmount` · `getStashSlotCount`)가 듭니다.
 * @details 칸 · 잔액 · 확장 값은 서버가 판정합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    class OnlineSessionSubsystem;

    /**
     * @class StashRequestTracker
     * @brief 공유 창고 요청과 그 답의 수입니다. 게임 스레드에서 씁니다.
     */
    class SW_KIT_API StashRequestTracker final
    {
    public:
        StashRequestTracker();
        StashRequestTracker( const StashRequestTracker& )            = delete; // 응답 델리게이트가 this 를 가리킨다
        StashRequestTracker& operator=( const StashRequestTracker& ) = delete;

        /** @brief 창고를 읽습니다. */
        void requestStash( OnlineSessionSubsystem& session );
        /** @brief @p asset 을 창고에 넣거나(@p bDeposit) 뺍니다. */
        void requestMove( OnlineSessionSubsystem& session, const LedgerAssetAmount& asset, bool bDeposit );
        /** @brief 창고 칸을 늘립니다. 값은 서버 설정이 정한다. */
        void requestExpand( OnlineSessionSubsystem& session );

        /** @brief 서버가 적용한 창고 요청 수입니다. */
        int32 getDoneCount() const { return _doneCount; }
        /** @brief 서버가 거절한 창고 요청 수입니다. */
        int32 getRefusedCount() const { return _refusedCount; }
        /** @brief 답을 받을 때마다 커지는 수입니다. 화면이 다시 그릴지 판단합니다. */
        uint64 getRevision() const { return static_cast<uint64>( _doneCount ) + static_cast<uint64>( _refusedCount ); }

    private:
        void onReply( const OnlineResult<EconomyStashReply>& result );

    private:
        int32 _doneCount;
        int32 _refusedCount;
    };
} // namespace sw
