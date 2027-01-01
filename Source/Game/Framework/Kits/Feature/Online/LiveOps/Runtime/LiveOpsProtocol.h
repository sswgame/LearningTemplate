/**
 * @file LiveOpsProtocol.h
 * @brief 라이브 운영 서비스의 와이어 형식입니다. 메서드와 알림 번호(영역 `LiveOpsProtocol::kMethodRange`), 본문, 영속 레코드의 형식을 정의하며 클라이언트, 서버, 운영 도구가 함께 씁니다.
 * @details 요청과 응답은 `REFLECT` 구조체 하나씩이고 본문은 스키마 결합형이다. 바이트 배치는 `PROPERTY` 선언 순서와 키가 정한다.
 *          기기 등록 · 해제의 응답은 본문이 없다(`OnlineNoBody`) — 업무 결과가 `Ok` 하나뿐이라 성공은 응답이 왔다는 것이고, 범위 밖 요청 · 일시 장애 · 버전은 공통 범주(`OnlineError`)로 온다.
 *          저장소의 이벤트 정의와 기기 레코드는 다른 빌드가 읽으므로 자기 기술형(A, `BinarySerializer`)이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ReadLimits.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsTypes.h"
#include "Game/Framework/Runtime/Online/Directory/ServerRecord.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 열린 이벤트 조회(`GetLiveState`)의 요청입니다. */
    REFLECT()
    struct LiveOpsStateRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServerRecord::kMaxNameSize )
        string _region{}; ///< 상한은 `ServerRecord::kMaxNameSize` 와 같다
        PROPERTY( MaxCount = LiveOpsLimit::kMaxIDSize )
        string _afterEventID{}; ///< 이 id 다음부터 받는다(앞 응답의 `LiveOpsStateReply::_nextEventID`). 비면 첫 쪽이다
        PROPERTY()
        uint32 _buildVersion{ 0 };
    };

    /** @brief 기기 해제(`UnregisterDevice`)의 요청입니다. 등록 요청은 `PushDeviceRegistration` 입니다. */
    REFLECT()
    struct LiveOpsDeviceKey
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = PushLimit::kMaxProviderIDSize )
        string _providerID{}; ///< 상한은 `PushLimit::kMaxProviderIDSize` 와 같다
        PROPERTY( MaxCount = PushLimit::kMaxTokenSize )
        string _token{}; ///< 상한은 `PushLimit::kMaxTokenSize` 와 같다
    };

    /**
     * @brief 열린 이벤트 조회(`GetLiveState`)의 응답 한 쪽입니다. 끝 쪽까지 모으는 일은 `LiveOpsClient` 가 한다.
     * @details 매개변수 수를 운영이 정해 이벤트마다 크기가 다르므로, 쪽은 이벤트 수가 아니라 바이트(`LiveOpsLimit::kStatePageSize`)로 자른다.
     */
    REFLECT()
    struct LiveOpsStateReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LiveEventState> _listEvent{};
        PROPERTY( MaxCount = LiveOpsLimit::kMaxIDSize )
        string _nextEventID{}; ///< 다음 쪽의 `LiveOpsStateRequest::_afterEventID` 다. 비면 끝 쪽이다

        /** @brief 다음 쪽 커서입니다(`OnlinePagedReply`). */
        const string& getPageCursor() const { return _nextEventID; }
        /** @brief 이어지는 쪽 @p page 의 이벤트를 붙이고 커서를 옮깁니다. */
        void appendPage( const LiveOpsStateReply& page )
        {
            _listEvent.insert( _listEvent.end(), page._listEvent.begin(), page._listEvent.end() );
            _nextEventID = page._nextEventID;
        }
    };

    /**
     * @struct LiveOpsProtocol
     * @brief 라이브 운영 키트의 메시지 타입 목록, 등록 항목, 영속 레코드 코덱입니다. 본문은 스키마 결합형이며 `MessageTypes::write` · `read` 로만 쓰고 읽습니다.
     */
    struct SW_KIT_API LiveOpsProtocol
    {
        static constexpr uint16 kMethodRange = 0x0B00; ///< 메서드 · 알림 번호의 영역(와이어 값, 키트마다 다르다)

        using Table        = OnlineProtocolTable<LiveOpsProtocol, kMethodRange,
                                                 OnlineMethodList<
                                                     // 이 계정에 열린 이벤트 목록을 돌려준다. 출시 비율이 계정을 보므로 로그인한 뒤에 쓴다
                                                     OnlineMethodDesc<struct LiveOpsGetLiveStateMethod, LiveOpsStateRequest, LiveOpsStateReply, OnlineMethodFlag::ReadOnly>,
                                                     // 로그인한 뒤에 쓰며 같은 토큰은 덮어쓴다
                                                     OnlineMethodDesc<struct LiveOpsRegisterDeviceMethod, PushDeviceRegistration, OnlineNoBody, OnlineMethodFlag::IdempotentSet>,
                                                     // 로그아웃이나 알림 끄기에서 쓴다. 해제할 기기가 없으면 공통 범주 `OnlineError::kNotFound` 로 온다
                                                     OnlineMethodDesc<struct LiveOpsUnregisterDeviceMethod, LiveOpsDeviceKey, OnlineNoBody, OnlineMethodFlag::IdempotentRemove>>,
                                                 OnlinePushList<
                                                     // 열린 이벤트 목록이 바뀌었으니 다시 받으라는 알림이다
                                                     OnlinePushDesc<struct LiveOpsLiveStatePush, OnlineNoBody>>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = LiveOpsResult;

        static const OnlineProtocolEntry kOnlineEntry; ///< 온라인 스키마 해시에 섞이는 이 키트의 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다

        /**
         * @brief 이벤트 정의를 리플렉션 JSON 글로 읽고 씁니다(GM 의 이벤트 운영). 읽기는 JSON 이 아니면 false 이며, 규칙 검사는 쓰기 길(`LiveEventRules::isValid`)이 합니다.
         *        쓰기는 글 칸에 잘못된 UTF-8 이 있으면 오류입니다.
         */
        [[nodiscard]] static bool             readEventJSON( string_view definitionJSON, LiveEventDef& outDefinition );
        [[nodiscard]] static expected<string> writeEventJSON( const LiveEventDef& definition );
    };
} // namespace sw
