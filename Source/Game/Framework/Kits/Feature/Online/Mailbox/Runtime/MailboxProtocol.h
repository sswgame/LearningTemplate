/**
 * @file MailboxProtocol.h
 * @brief 우편함 서비스의 와이어 형식입니다. 메서드와 요청 · 응답의 짝(`MailboxMethod`), 결과, 화면에 보이는 우편을 정의합니다. 프로토콜 서술자로 옮긴 첫 키트이고, 나머지 키트의 본보기입니다.
 * @details 메서드마다 요청과 응답 타입이 있어 메서드가 쓰지 않는 칸이 없다. 본문은 스키마 결합형이고 바이트 배치는 `PROPERTY` 선언 순서와 키가 정한다.
 *          결과는 두 층이다. 업무 결과(`MailboxResult`)는 응답의 `_result` 이고, 로그인 없음 · 깨진 요청 · 충돌 · 일시 장애는 공통 범주(`OnlineError`)로 `OnlineResult::_errorCode` 에 온다.
 *          우편이 캠페인인지는 목록이 실은 종류 칸(`MailView::_kind`)이 말하고, 수령 요청은 그 종류를 되돌려 보낸다. 서버는 종류로 수령 길을 고르고 키는 그 종류의 모양으로만 읽는다.
 *          수령으로 바뀐 잔액은 서버가 경제 키트의 잔액 변경 알림(`EconomyMethod::BalanceChanged`)으로도 보내 지갑(`EconomyClient`)이 스스로 맞는다. 응답의 잔액은 표시용이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Mail/ServiceMailState.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 우편함 메서드 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)이고, 이름의 snake_case 가 지표 라벨입니다. 새 메서드는 `Count` 앞에만 더합니다. */
    ENUM()
    enum class MailboxMethodName : uint8
    {
        List,
        MarkRead,
        Claim,
        ClaimAll,
        Delete,
        SendParcel,
        ReturnParcel,
        Count,
    };

    /** @brief 우편함 알림 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)입니다. 새 알림은 `Count` 앞에만 더합니다. */
    ENUM()
    enum class MailboxPushName : uint8
    {
        NewMail,
        Count,
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 우편함 업무 결과입니다. 와이어 값이므로 새 값은 끝에만 추가합니다.
     * @details 공통 범주(로그인 · 충돌 · 일시 장애 · 버전)와 키트가 함께 쓰는 실패는 `OnlineError` 이고 여기 적지 않는다. 없는 우편 · 남의 우편은 `kNotFound`,
     *          받으면 상한을 넘는 수령은 `kCapExceeded`(우편은 그대로 남는다)이다.
     */
    ENUM()
    enum class MailboxResult : uint8
    {
        Ok = 0,
        AlreadyClaimed,
        Expired,
        HasAttachments,   ///< 받지 않은 첨부가 있어서 지울 수 없다
        UnknownRecipient, ///< 그 이름의 계정이 없거나 자기 자신이다
        RecipientRefused, ///< 받는 쪽이 보낸 계정을 차단했다
        NotTradable,      ///< 다른 계정에 보낼 수 없는 자산이다(유료 재화)
        NotEnoughFunds,   ///< 첨부나 요금이 모자란다(착불은 받는 쪽 요금)
        SendLimitReached, ///< 하루 보내기 상한을 채웠다
        ReturnRefused,    ///< 돌려보낼 수 없는 우편이다(운영 · 보상 우편, 이미 받은 우편)
        Count
    };
} // namespace sw

namespace sw
{
    /** @brief 우편의 종류입니다. 와이어 값이므로 새 값은 `Count` 앞에만 더합니다. */
    ENUM()
    enum class MailboxMailKind : uint8
    {
        Account = 0, ///< 계정 앞으로 온 우편(`mail_item`)
        Campaign,    ///< 운영 캠페인. 계정마다 한 번 받는다(`mail_campaign_claim`)
        Count
    };

    /** @brief 화면에 보이는 우편 하나입니다. */
    REFLECT()
    struct MailView
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServiceMailConstant::kMaxAttachmentCount )
        vector<LedgerAssetAmount> _listAttachment{}; ///< 상한은 `ServiceMailConstant::kMaxAttachmentCount` 와 같다
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _mailKey{}; ///< 상한은 `OnlineLimit::kMaxKeySize` 와 같다
        PROPERTY( MaxCount = ServiceMailConstant::kMaxTitleSize )
        string _titleKey{}; ///< 상한은 `ServiceMailConstant::kMaxTitleSize` 와 같다
        PROPERTY( MaxCount = ServiceMailConstant::kMaxBodySize )
        string _body{}; ///< 상한은 `ServiceMailConstant::kMaxBodySize` 와 같다
        PROPERTY( MaxCount = ServiceMailConstant::kMaxSenderNameSize )
        string _senderName{}; ///< 상한은 `ServiceMailConstant::kMaxSenderNameSize` 와 같다
        PROPERTY( Name = "_createdMs" )
        UnixMilliseconds _created{};
        PROPERTY( Name = "_expiresMs" )
        UnixMilliseconds _expires{};
        PROPERTY()
        ServiceMailState _state{ ServiceMailState::Unread };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bLiteralText{ SW_FALSE };
        PROPERTY()
        MailboxMailKind _kind{ MailboxMailKind::Account };
        PROPERTY()
        LedgerAssetAmount _feeDue{}; ///< 착불 요금이다. 수량 0 = 없음
    };
} // namespace sw

namespace sw
{
    /** @brief 소포 보내기 요청입니다. 보낸이 이름 · 요금 · 도착 시각 · 분실은 서버가 정합니다. 자유 본문은 받지 않는다(채팅 금칙어 필터를 거치지 않는다). */
    REFLECT()
    struct MailboxParcelRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServiceMailConstant::kMaxSenderNameSize )
        string _recipientName{}; ///< 받는 계정의 표시 이름
        PROPERTY( MaxCount = ServiceMailConstant::kMaxAttachmentCount )
        vector<LedgerAssetAmount> _listAttachment{};
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bCashOnDelivery{ SW_FALSE }; ///< 착불: 요금을 받는 쪽이 수령할 때 낸다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bInsured{ SW_FALSE }; ///< 보험: 요금이 붙고 분실되지 않는다
    };

    /** @brief 소포 보내기 응답입니다. 분실 여부는 알리지 않습니다. */
    REFLECT()
    struct MailboxParcelReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxBalanceCount )
        vector<LedgerBalance> _listBalance{}; ///< 바뀐 보낸 계정 잔액
        PROPERTY()
        LedgerAssetAmount _fee{}; ///< 이 소포의 요금(착불이면 받는 쪽 몫)
        PROPERTY( Name = "_arrivalMs" )
        UnixMilliseconds _arrival{};
        PROPERTY()
        MailboxResult _result{ MailboxResult::Ok };
    };

    /** @brief 목록 요청입니다. */
    REFLECT()
    struct MailboxListRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _cursor{}; ///< 앞 응답의 `_nextCursor` 이며 처음에는 빈 문자열이다. 상한은 `OnlineLimit::kMaxKeySize` 와 같다
        PROPERTY( Min = 1, Max = MailboxProtocol::kMaxListCount )
        int32 _maxCount{ 20 }; ///< 상한은 `MailboxProtocol::kMaxListCount` 와 같다
    };

    /** @brief 우편 하나를 가리키는 요청입니다(읽음 · 수령 · 지우기). */
    REFLECT()
    struct MailboxMailRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _mailKey{}; ///< 상한은 `OnlineLimit::kMaxKeySize` 와 같다
        PROPERTY()
        MailboxMailKind _kind{ MailboxMailKind::Account }; ///< 목록이 준 `MailView::_kind` 이다. 수령이 길을 고른다
    };

    /** @brief 목록 응답입니다. */
    REFLECT()
    struct MailboxListReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = MailboxProtocol::kMaxViewCount )
        vector<MailView> _listMail{}; ///< 캠페인이 개인 우편 앞에 끼어들므로 상한은 `MailboxProtocol::kMaxListCount` 의 두 배이다
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _nextCursor{};
    };

    /** @brief 수령과 모두 받기의 응답입니다. */
    REFLECT()
    struct MailboxClaimReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxBalanceCount )
        vector<LedgerBalance> _listBalance{}; ///< 바뀐 잔액이다. 지갑은 같은 값을 잔액 변경 알림으로 받는다
        PROPERTY()
        int32 _claimedCount{ 0 };
        PROPERTY()
        MailboxResult _result{ MailboxResult::Ok };
        PROPERTY()
        uint8 _bMoreRemaining{ SW_FALSE }; ///< 모두 받기가 한 번의 상한(받는 수 · 훑는 수)에서 멈췄다 — 받을 우편이 더 있을 수 있어 다시 부른다
    };

    /** @brief 결과만 있는 응답입니다(읽음 · 지우기). */
    REFLECT()
    struct MailboxResultReply
    {
        REFLECT_BODY();
        PROPERTY()
        MailboxResult _result{ MailboxResult::Ok };
    };
} // namespace sw

namespace sw
{
    /** @brief 새 우편 알림의 본문입니다. 서버 간 push 중계에도 실립니다. */
    REFLECT()
    struct SW_KIT_API MailboxNewMail
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< push 중계(`OnlinePushRelay`)의 의미 버전
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _mailKey{}; ///< 상한은 `OnlineLimit::kMaxKeySize` 와 같다
        PROPERTY( MaxCount = ServiceMailConstant::kMaxTitleSize )
        string _titleKey{}; ///< 상한은 `ServiceMailConstant::kMaxTitleSize` 와 같다
    };
} // namespace sw

namespace sw
{
    /** @brief 우편함 메서드 표입니다. 번호는 열거자 순서에서 나오고, 요청 · 응답의 짝과 호출 규칙은 서술자가 정합니다. */
    struct MailboxMethod : OnlineMethodTable<MailboxMethodName, OnlineMethodRange::kMailbox, MailboxPushName>
    {
        using List     = Method<MethodName::List, MailboxListRequest, MailboxListReply, OnlineMethodFlag::ReadOnly>;
        using MarkRead = Method<MethodName::MarkRead, MailboxMailRequest, MailboxResultReply, OnlineMethodFlag::IdempotentSet>;
        using Claim    = Method<MethodName::Claim, MailboxMailRequest, MailboxClaimReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using ClaimAll = Method<MethodName::ClaimAll, OnlineNoBody, MailboxClaimReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using Delete   = Method<MethodName::Delete, MailboxMailRequest, MailboxResultReply, OnlineMethodFlag::IdempotentRemove>;
        using NewMail  = Push<PushName::NewMail, MailboxNewMail>; ///< 새 우편이 왔다. 클라이언트는 목록을 다시 읽는다

        using SendParcel   = Method<MethodName::SendParcel, MailboxParcelRequest, MailboxParcelReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using ReturnParcel = Method<MethodName::ReturnParcel, MailboxMailRequest, MailboxResultReply, OnlineMethodFlag::IdempotentRemove>; ///< 받은 소포를 보낸 계정에 돌려보낸다
    };
} // namespace sw

namespace sw
{
    /**
     * @struct MailboxProtocol
     * @brief 우편함 키트의 프로토콜 표, 메시지 목록, 등록 항목, 목록 상한입니다.
     */
    struct SW_KIT_API MailboxProtocol
    {
        using Table        = OnlineProtocolTable<MailboxMethod,
                                                 OnlineMethodList<MailboxMethod::List, MailboxMethod::MarkRead, MailboxMethod::Claim, MailboxMethod::ClaimAll, MailboxMethod::Delete,
                                                                  MailboxMethod::SendParcel, MailboxMethod::ReturnParcel>,
                                                 OnlinePushList<MailboxMethod::NewMail>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = MailboxResult;

        static const OnlineProtocolEntry kOnlineEntry;                             ///< 온라인 스키마 해시에 섞이는 이 키트의 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다
        static constexpr const utf8*     kParcelTitleKey     = "mail.parcel";      ///< 소포 우편의 제목 키(화면이 소포를 고른다)
        static constexpr const utf8*     kParcelLostTitleKey = "mail.parcel.lost"; ///< 분실을 알리는 우편의 제목 키
        static constexpr int32           kMaxListCount       = 50;
        static constexpr int32           kMaxViewCount       = kMaxListCount * 2; ///< 응답 한 번의 우편 수. 캠페인이 개인 우편 앞에 끼어든다
    };
} // namespace sw
