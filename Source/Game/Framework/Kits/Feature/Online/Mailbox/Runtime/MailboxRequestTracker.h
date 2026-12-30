/**
 * @file MailboxRequestTracker.h
 * @brief 우편함 화면이 내는 우편 · 소포 요청과 그 답의 수입니다. 우편 목록은 우편함 클라이언트(`MailboxClient::getMails`)가 듭니다.
 * @details 소유 · 요금 · 도착 · 분실은 서버가 판정합니다. 새 우편 알림이 오면 첫 목록을 스스로 다시 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    class OnlineSessionSubsystem;

    /**
     * @class MailboxRequestTracker
     * @brief 우편 · 소포 요청과 그 답의 수입니다. 게임 스레드에서 씁니다.
     */
    class SW_KIT_API MailboxRequestTracker final
    {
    public:
        MailboxRequestTracker();
        MailboxRequestTracker( const MailboxRequestTracker& )            = delete; // 응답 델리게이트가 this 를 가리킨다
        MailboxRequestTracker& operator=( const MailboxRequestTracker& ) = delete;

        /** @brief 새 우편 알림이 왔으면 첫 목록을 다시 읽습니다. 처음 부를 때 알림 표를 받습니다. 프레임마다 부릅니다. */
        void update( OnlineSessionSubsystem& session );

        void requestMailList( OnlineSessionSubsystem& session );
        void requestClaimAll( OnlineSessionSubsystem& session );
        /** @brief 표시 이름 @p recipientName 의 계정에 @p attachment 를 소포로 보냅니다. @p bCashOnDelivery 면 요금을 받는 쪽이 냅니다. */
        void requestSendParcel( OnlineSessionSubsystem& session, string_view recipientName, const LedgerAssetAmount& attachment, bool bCashOnDelivery );
        /** @brief 첫 우편 목록의 첫 소포를 받습니다(모두 받기가 건너뛰는 착불 소포는 이 길이다). 소포가 없으면 거절로 센다. */
        void requestClaimFirstParcel( OnlineSessionSubsystem& session );
        /** @brief 첫 우편 목록의 첫 소포를 보낸 계정에 돌려보냅니다. 소포가 없으면 거절로 센다. */
        void requestReturnFirstParcel( OnlineSessionSubsystem& session );
        /** @brief 우편 @p mailKey 의 소포를 받습니다(화면은 보이는 줄의 키를 넘긴다). */
        void requestClaimParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type );
        /** @brief 우편 @p mailKey 의 소포를 보낸 계정에 돌려보냅니다. */
        void requestReturnParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type );

        int32 getParcelSentCount() const { return _parcelSentCount; }
        int32 getParcelClaimedCount() const { return _parcelClaimedCount; }
        int32 getParcelReturnedCount() const { return _parcelReturnedCount; }
        /** @brief 서버가 거절했거나 대상 소포가 없던 소포 요청 수입니다. */
        int32 getParcelRefusedCount() const { return _parcelRefusedCount; }
        /** @brief 우편 목록 · 소포 요청이 끝날 때마다 커지는 수입니다. 화면이 다시 그릴지 판단합니다. */
        uint64 getRevision() const { return _revision; }

    private:
        void onMailList( const OnlineResult<MailboxListReply>& result );
        void onClaimAll( const OnlineResult<MailboxClaimReply>& result );
        void onParcelSent( const OnlineResult<MailboxParcelReply>& result );
        void onParcelClaimed( const OnlineResult<MailboxClaimReply>& result );
        void onParcelReturned( const OnlineResult<MailboxResultReply>& result );
        /** @brief 첫 우편 목록의 받지 않은 첫 소포입니다. 없으면 거절로 세고 nullptr 입니다. */
        const MailView* findFirstParcel( const OnlineSessionSubsystem& session );

    private:
        vector<MailboxNewMail> _listPolled;
        ConsumerToken          _consumerToken; ///< 우편 클라이언트의 새 우편 알림 표
        uint64                 _revision;
        int32                  _parcelSentCount;
        int32                  _parcelClaimedCount;
        int32                  _parcelReturnedCount;
        int32                  _parcelRefusedCount;
    };
} // namespace sw
