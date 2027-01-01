/**
 * @file ServiceMailStore.h
 * @brief 우편 넣기와 우편 레코드 형식을 정의합니다(서버). 프로토콜이 싣는 값(첨부 · 상태 · 상한)은 공유 `Mail/ServiceMailState.h` 에 있습니다.
 * @details 우편 레코드, 보낸 기록(멱등), TTL 색인, 첨부 맡김 이동(재원이 발행이 아닐 때)을 부르는 쪽 트랜잭션에 붙인다.
 *          테이블은 세 개다.
 *          `mail_item` 의 키는 `<받는 계정 16 진>/<만든 시각 16 진>.<멱등 키 해시 16 진>` 이다.
 *          `mail_sent` 의 키는 `<받는 계정 16 진>/<멱등 키>` 이고 값은 우편 키이다. 보내기 멱등 기록이라 우편이 지워져도 남고, TTL 규칙(`OnlineServerConfig::_mailSentTTL`)이
 *          보낸 시각(값인 우편 키의 만든 시각)부터 그 기간 뒤에 지운다. 그 뒤 같은 멱등 키로 다시 보내면 새 우편이 된다 — 멱등 키에 TTL 을 두는 PlayFab · Stripe 와 같은 계약이다.
 *          지워도 다른 곳의 합 · 멱등이 깨지지 않는다: 원장 분개 키(`mail.send` · `mail.claim` · `mail.expire`)는 우편 키에서 나오고, 업적 · 시즌 보상은 자기 레코드가 한 번만 보내기를 막는다.
 *          `mail_expiry` 의 키는 `<만료 16 진>/<우편 키>` 이고 값은 없다.
 *          `mail_notice` 의 키는 `<도착 시각 16 진>/<우편 키>` 이고 값은 제목 키다. 새 우편 알림을 보낼 차례이며, 우편함 키트가 도착 시각이 지난 것을 가져가며 지운다(`claimNotifications`).
 *          우편을 넣는 모든 경로가 한 몸통(`stageMail`)을 지나므로 알림을 빠뜨리는 경로가 없다. 우편 하나는 쓰기 네 개(우편, 보낸 기록, 만료, 알림)이다.
 *          입구는 둘이다. 서버가 보내는 우편은 `stageSend`, 플레이어가 보내는 우편은 차단 판정(`AccountContact`)을 받는 `stagePlayerSend` 다.
 *          우편 키는 시각이 앞이라서 받는 계정의 우편은 키 순서가 만든 순서와 같다.
 *          저장소 스레드의 동기 함수이다. 읽기, 수령, 만료 처리는 우편함 키트(Game_Mailbox)가 한다.
 *          거래 실패 반환, GM 지급, 보상이 자기 레코드와 한 트랜잭션에서 우편을 만들어야 하므로 키트가 아니라 기반에 둔다. 키트끼리는 include 하지 못한다.
 *          국내 MMO 우편함과 같은 모양이다. 보낸 순간 보낸 쪽에서 빠지고(맡김), 운영 우편은 재원 없는 발행이라 수령 때 움직인다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Mail/ServiceMailState.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ServiceTTLRule;

    class AccountContact;
    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 만료 때 첨부를 어떻게 할지 정합니다. 저장 값이라 순서를 바꾸면 안 됩니다. */
    ENUM()
    enum class ServiceMailExpiryAction : uint8
    {
        Discard = 0,    ///< 버린다(운영, 보상 우편). 발행한 것은 아무것도 움직이지 않고, 에스크로에 맡긴 것은 소각으로 보낸다
        ReturnToSender, ///< 에스크로에서 보낸 계정으로 돌려준다(플레이어 우편이며 재원이 계정일 때만)
        Count,
    };

    /** @brief 보낼 우편 하나입니다. 저장 레코드(`ServiceMailStoreRecord`)에 그대로 실린다. */
    REFLECT()
    struct ServiceMailMessage
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServiceMailConstant::kMaxAttachmentCount )
        vector<LedgerAssetAmount> _listAttachment{};
        PROPERTY( MaxCount = ServiceMailConstant::kMaxTitleSize )
        string _titleKey{}; ///< 로컬라이제이션 키(`_bLiteralText` 면 GM 이 쓴 글)
        PROPERTY( MaxCount = ServiceMailConstant::kMaxBodySize )
        string _body{};
        PROPERTY( MaxCount = ServiceMailConstant::kMaxSenderNameSize )
        string _senderName{};
        PROPERTY( MaxCount = ServiceMailConstant::kMaxIdempotencyKeySize )
        string _idempotencyKey{}; ///< 필수. 보내는 쪽이 정한다("trade.<id>.return", "admin.<GM>.<요청>", "reward.<퀘스트>.<계정>")
        PROPERTY()
        LedgerHolder _fundingHolder{}; ///< 기본 발행
        PROPERTY()
        uint64 _recipientAccountID{ 0 };
        PROPERTY()
        uint64 _instigatorID{ 0 };
        PROPERTY( Name = "createdMs" )
        UnixMilliseconds _created{};
        PROPERTY( Name = "expiresMs" )
        UnixMilliseconds _expires{}; ///< 0 = 만료 없음
        PROPERTY()
        LedgerInstigatorType _instigatorType{ LedgerInstigatorType::System };
        PROPERTY()
        ServiceMailExpiryAction _expiryAction{ ServiceMailExpiryAction::Discard };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bLiteralText{ SW_FALSE };
        PROPERTY( Name = "availableMs" )
        UnixMilliseconds _available{}; ///< 도착 시각(소포 배송). 0 = 바로. 그 전에는 받는 쪽에 보이지 않고 받지 못한다
        PROPERTY()
        LedgerAssetAmount _feeDue{}; ///< 착불 요금. 수량 0 = 없음. 받는 계정이 수령할 때 낸다
    };

    /** @brief 우편 표(`mail_item`)의 레코드입니다. */
    REFLECT()
    struct SW_GAME_API ServiceMailStoreRecord
    {
        REFLECT_BODY();
        PROPERTY()
        ServiceMailMessage _message{};
        PROPERTY()
        ServiceMailState _state{ ServiceMailState::Unread };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 보낸 기록(`mail_sent`, 키 `<받는 계정>/<멱등 키>`) — 그 우편의 키입니다. */
    REFLECT()
    struct ServiceMailSentRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = 256 )
        string _mailKey{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 보낼 차례인 새 우편 알림(`mail_notice`, 키 `<만든 시각>/<우편 키>`) — 알림 제목 키입니다. */
    REFLECT()
    struct ServiceMailNotificationRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServiceMailConstant::kMaxTitleSize )
        string _titleKey{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 보낼 차례인 새 우편 알림 하나입니다. */
    struct ServiceMailNotification
    {
        string _mailKey{};
        string _titleKey{};
        uint64 _recipientAccountID{ 0 };
    };

    /** @brief 우편 넣기와 레코드 형식 함수 모음입니다. 저장소 스레드에서 부릅니다. */
    REFLECT( DevReflect )
    struct SW_GAME_API ServiceMailStore
    {
        REFLECT_BODY( DevReflect );
        /** @brief 저장된 우편 하나입니다. */
        struct Record
        {
            ServiceMailMessage         _message{};
            string                     _mailKey{};
            ServiceRecordUnknownFields _unknownProperties{}; ///< 저장 레코드의 모르는 칸 — 고쳐 쓸 때 그대로 돌려 새 빌드가 더한 칸을 지우지 않는다(`ServiceRecordUtil`)
            uint64                     _version{ 0 };
            ServiceMailState           _state{ ServiceMailState::Unread };
        };

        static const ServiceRecordTable<ServiceMailStoreRecord>&        getMailTable();
        static const ServiceRecordTable<ServiceMailSentRecord>&         getSentTable();
        static const ServiceIndexTable&                                 getExpiryTable();
        static const ServiceRecordTable<ServiceMailNotificationRecord>& getNotificationTable(); ///< "mail_notice"
        /** @brief 보낸 기록의 TTL 규칙입니다(TTL 색인 + 색인 없는 옛 기록의 백필). 기간은 운영 설정 `_mailSentTTL` 이 정한다. */
        static ServiceTTLRule makeSentTTLRule( Duration expireAfter );

        /** @brief 우편이 도착하는(보이고 알림을 보내는) 시각입니다. 배송이 없으면 만든 시각입니다. */
        static UnixMilliseconds getArrivalTime( const ServiceMailMessage& message ) { return message._available.count() > 0 ? message._available : message._created; }
        /**
         * @brief 우편 하나를 @p inoutTransaction 에 붙입니다. 우편, 보낸 기록, TTL 색인(만료가 있을 때), 재원에서 우편으로 가는 맡김 이동(재원이 발행이 아닐 때)을 붙입니다.
         * @details 운영 · 보상 · 거래 반환처럼 서버가 보내는 우편이다. 플레이어가 보낸 우편(보낸 주체가 `Player` 이거나 재원이 계정이다)은 오류 로그와 `Invalid` 로 거절한다 — `stagePlayerSend` 로 보낸다.
         * @return `Ok` 이면 성공이며, 같은 멱등 키의 우편이 이미 있으면 붙이지 않고 @p outbReplayed 를 켠다.
         *         `Invalid` 는 규칙이나 쓰기 상한을 어겼다는 뜻이고, `InsufficientFunds` 는 재원이 모자란다는 뜻이다. 저장소를 못 읽으면 `Unavailable` 이다.
         */
        [[nodiscard]] static LedgerResult stageSend( IServiceStoreConnection& connection, const ServiceMailMessage& message, ServiceTransaction& inoutTransaction,
                                                     string& outMailKey, bool& outbReplayed );
        /**
         * @brief 플레이어가 다른 계정에 보내는 우편(선물 · 소포)을 `stageSend` 처럼 붙입니다. 차단 판정 @p contact 를 받아야만 보낼 수 있다.
         * @details @p contact 가 허용이 아니거나 우편의 보낸 주체 · 받는 계정과 다르면 오류 로그와 `Invalid` 다. 막힘 · 모름의 답은 부르는 쪽이 그 전에 정한다(`IAccountBlockList` 의 답 규칙).
         *          @p listFeePosting 은 맡김 이동과 같은 분개에 싣는 요금 다리(소포 요금 → 소각)다. 나눠 옮기면 같은 잔액 레코드를 한 트랜잭션에서 두 번 쓰게 된다. 맡김 이동이 없으면 Invalid 다.
         */
        [[nodiscard]] static LedgerResult stagePlayerSend( IServiceStoreConnection& connection, const AccountContact& contact, const ServiceMailMessage& message,
                                                           ServiceTransaction& inoutTransaction, string& outMailKey, bool& outbReplayed, const vector<LedgerPosting>& listFeePosting = {} );

        /** @brief 계정 @p accountID 앞 멱등 키의 보낸 기록을 읽습니다. 있으면 Ok, 없으면 NotFound 입니다. */
        [[nodiscard]] static ServiceStoreResult readSent( IServiceStoreConnection& connection, uint64 accountID, string_view idempotencyKey, string& outMailKey );
        /** @brief 보낸 기록과 그 TTL 색인을 @p inoutTransaction 에 붙입니다. 소포는 보낸 계정 앞에도 한 벌 남겨 재전송을 가립니다. */
        static void stageSentMarker( uint64 accountID, string_view idempotencyKey, const string& mailKey, UnixMilliseconds created, ServiceTransaction& inoutTransaction );
        /**
         * @brief 도착 시각이 @p now 이전인 오래된 새 우편 알림을 @p maxCount 개까지 가져가며 지웁니다. 지우기를 한 트랜잭션으로 커밋한 쪽만 알림을 받으므로 서버가 여럿이어도 한 번만 보냅니다.
         * @return 그사이 다른 서버가 가져갔으면 Conflict 이고 @p outListNotification 는 비어 있습니다. 읽을 수 없는 알림은 오류 로그를 남기고 보내지 않은 채 함께 지웁니다.
         */
        [[nodiscard]] static ServiceStoreResult claimNotifications( IServiceStoreConnection& connection, UnixMilliseconds now, int32 maxCount, vector<ServiceMailNotification>& outListNotification );
        /** @brief 재원을 발행하는 우편(운영 · 보상)의 틀입니다. 받는 계정 · 멱등 키 · 만든 시각과 기본 보관 기간(`ServiceMailConstant::kDefaultRetention`) · 기본 만료 처리를 채우고 첨부 · 글은 부르는 쪽이 채운다. */
        [[nodiscard]] static ServiceMailMessage makeMintMessage( uint64 recipientAccountID, string idempotencyKey, UnixMilliseconds now );
        /** @brief 우편의 맡김 보유자 `esc/mail/<토큰>` 을 반환합니다. 토큰은 우편 키의 `/` 를 `.` 로 바꾼 값입니다. */
        static LedgerHolder makeEscrowHolder( string_view mailKey );
        /**
         * @brief 첨부마다 @p from 에서 @p to 로 가는 다리를 @p inoutRequest 에 붙입니다. 첨부의 자산 id 가 원장 규칙 밖이면 오류 로그를 남기고 false 이며 다리를 붙이지 않습니다.
         * @details 첨부 칸은 아직 글이라 보내기 · 받기 · 만료 · 탈퇴 정리가 모두 여기서 원장 형식으로 바꾼다. 틀린 id 를 빈 id 로 바꿔 넘기지 않는다.
         */
        [[nodiscard]] static bool addAttachmentLegs( const vector<LedgerAssetAmount>& listAttachment, const LedgerHolder& from, const LedgerHolder& to,
                                                     LedgerTransferRequest& inoutRequest );
        /** @brief 우편 키 앞의 받는 계정을 구합니다. 형식이 틀리면 false 입니다. */
        [[nodiscard]] static bool parseRecipient( string_view mailKey, uint64& outAccountID );
        /** @brief 받는 계정 @p accountID 의 우편 키 접두입니다. 계정의 우편함을 열거할 때 넘긴다. */
        static string makeRecipientPrefix( uint64 accountID );

        static ServiceMailStoreRecord encodeRecord( const Record& record );
        /** @brief 받은 레코드를 읽습니다. 깨졌거나 보유자 · 열거가 규칙 밖이면 false 입니다. @p outRecord 의 `_mailKey` 와 `_version` 은 부르는 쪽이 채웁니다. */
        [[nodiscard]] static bool decodeRecord( const ServiceRecord& raw, Record& outRecord );
        /**
         * @brief 제목 · 본문 · 보낸이 길이와 첨부(수 상한 · 빈 자산 · 양)가 규칙 안이면 true 입니다. 우편(`isValidMessage`)과 캠페인(`ServiceMailCampaign::stageCreate`)이 같은 규칙을 쓴다.
         * @details 재원 @p fundingHolder 가 발행이면 장비 개체(`LedgerAssetType::ItemInstance`) 첨부는 false 다. 개체는 상태를 적는 발행(`LedgerTransferRequest::_listMintItem`)으로만
         *          생기므로 상태 없는 첨부는 수령 때 원장이 거절해 받지 못하는 우편이 남는다.
         */
        [[nodiscard]] static bool isValidContent( string_view titleKey, string_view body, string_view senderName, const vector<LedgerAssetAmount>& listAttachment,
                                                  const LedgerHolder& fundingHolder );

    private:
        /** @brief `stageSend` · `stagePlayerSend` 의 몸통입니다. 누가 보내도 되는지는 두 입구가 먼저 본다. */
        [[nodiscard]] static LedgerResult stageMail( IServiceStoreConnection& connection, const ServiceMailMessage& message, ServiceTransaction& inoutTransaction,
                                                     string& outMailKey, bool& outbReplayed, const vector<LedgerPosting>& listFeePosting );

        static const ServiceIndexTable& getSentExpiryTable(); ///< "mail_sent_expiry" — 보낸 기록의 TTL 색인(`<만든 시각>/<보낸 키>`)
        /** @brief 재원에 맞는 기본 만료 처리를 반환합니다. 계정이 낸 첨부(플레이어 우편)는 반환하고, 그 밖(운영, 보상, 거래 반환)은 버립니다. */
        FUNCTION( TestCallable )
        static ServiceMailExpiryAction getDefaultExpiryAction( const LedgerHolder& fundingHolder );
        /** @brief 보낸 기록(`mail_sent`)의 값인 우편 키에서 보낸 시각을 읽습니다(보존 기간 쓸기 `ServiceTTLRule` 용). 형식이 틀리면 false 이고 그 기록은 지우지 않습니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool readSentTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime );
        /** @brief 보낼 수 있는 우편이면 true 입니다. 글자, 개수, 길이, 재원 규칙을 봅니다. */
        FUNCTION( TestCallable )
        static bool isValidMessage( const ServiceMailMessage& message );
    };
} // namespace sw
