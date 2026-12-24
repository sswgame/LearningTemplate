/**
 * @file ServerDirectoryProtocol.h
 * @brief 서버 디렉터리의 메서드, 알림, 키트 오류 번호와 본문 형식, 저장소 레코드 코덱을 정의합니다.
 * @details 요청과 응답은 `REFLECT` 구조체 하나씩이고 본문은 스키마 결합형이다. 바이트 배치는 `PROPERTY` 선언 순서와 키가 정한다.
 *          배정 응답은 결과(`ServerDirectoryResult`)를 본문에 싣는다. 점검과 빈 서버는 오류가 아니라 정상 응답이며 클라이언트가 화면에 그린다.
 *          모르는 서버 종류만 키트 오류(`ServerDirectoryError::kUnknownKind`)이다.
 *          점검 창과 공지의 저장소 레코드는 다른 빌드가 읽으므로 자기 기술형이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ChannelPolicy.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryTypes.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 서버 목록 메서드 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)입니다. 새 메서드는 `Count` 앞에만 더합니다. */
    ENUM()
    enum class ServerDirectoryMethodName : uint8
    {
        GetStatus,
        AssignServer,
        ListServers,
        ListChannels,
        EnterChannel,
        LeaveChannel,
        ModerateChannel,
        Count,
    };

    /** @brief 서버 목록 알림 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)입니다. 새 알림은 `Count` 앞에만 더합니다. */
    ENUM()
    enum class ServerDirectoryPushName : uint8
    {
        Status,
        ChannelChanged,
        Count,
    };
} // namespace sw

namespace sw
{
    /** @brief 키트 오류 코드입니다. `respondError` 로 보내며 영역에 번호를 더한 값입니다. */
    struct ServerDirectoryError
    {
        static constexpr uint16 kUnknownKind = OnlineMethodRange::kServerDirectory + 0x01; ///< 이 서버가 배정과 목록을 받지 않는 종류이다
    };
} // namespace sw

namespace sw
{
    /** @brief 서버 목록(`ListServers`)의 요청입니다. */
    REFLECT()
    struct ServerListRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServerRecord::kMaxNameSize )
        string _kind{}; ///< 상한은 `ServerRecord::kMaxNameSize` 와 같다
    };
} // namespace sw

namespace sw
{
    /** @brief 서버 목록(`ListServers`)의 응답입니다. */
    REFLECT()
    struct ServerListReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServerDirectoryLimit::kMaxServerListCount )
        vector<ServerListEntry> _listEntry{}; ///< 상한은 `ServerDirectoryLimit::kMaxServerListCount` 와 같다
    };
} // namespace sw

namespace sw
{
    /** @brief ServerDirectory 메서드 표입니다. 번호는 열거자 순서에서 나오고, 요청 · 응답의 짝과 호출 규칙은 서술자가 정합니다. */
    struct ServerDirectoryMethod : OnlineMethodTable<ServerDirectoryMethodName, OnlineMethodRange::kServerDirectory, ServerDirectoryPushName>
    {
        using GetStatus       = Method<MethodName::GetStatus, OnlineNoBody, ServerDirectoryStatus, OnlineMethodFlag::ReadOnly | OnlineMethodFlag::Anonymous>;  ///< 상태를 돌려준다. 서버 고르기 · 점검 안내 화면이 로그인 전에 쓴다
        using AssignServer    = Method<MethodName::AssignServer, ServerAssignmentRequest, ServerAssignment, OnlineMethodFlag::RequiresIdempotencyKey>;         ///< 배정을 돌려준다. 점검 허용 목록이 계정을 보므로 로그인한 뒤에 쓴다
        using ListServers     = Method<MethodName::ListServers, ServerListRequest, ServerListReply, OnlineMethodFlag::ReadOnly | OnlineMethodFlag::Anonymous>; ///< 종류를 받아 목록을 돌려준다. 서버 고르기 화면이 쓴다
        using ListChannels    = Method<MethodName::ListChannels, OnlineNoBody, ChannelListReply, OnlineMethodFlag::ReadOnly>;                                  ///< 채널 목록과 지금 채널
        using EnterChannel    = Method<MethodName::EnterChannel, ChannelRequest, ChannelReply, OnlineMethodFlag::IdempotentSet>;                               ///< 채널로 옮긴다. 파티장이면 이 서버의 파티원도 함께
        using LeaveChannel    = Method<MethodName::LeaveChannel, OnlineNoBody, ChannelReply, OnlineMethodFlag::IdempotentRemove>;                              ///< 채널 · 대기열에서 나간다
        using ModerateChannel = Method<MethodName::ModerateChannel, ChannelModerateRequest, ChannelReply, OnlineMethodFlag::IdempotentSet>;                    ///< 채널 운영자의 추방 · 채팅 금지
        using ChannelChanged  = Push<PushName::ChannelChanged, ChannelReply>;                                                                                  ///< 서버가 계정의 채널을 바꿨다
        using Status          = Push<PushName::Status, ServerDirectoryStatus>;                                                                                 ///< 보이는 상태가 바뀌었다는 알림이다
    };
} // namespace sw

namespace sw
{
    /**
     * @struct ServerDirectoryProtocol
     * @brief 서버 디렉터리의 메시지 타입 목록, 등록 항목, 저장소 레코드 코덱입니다. 본문은 스키마 결합형이며 `MessageTypes::write` · `read` 로만 쓰고 읽습니다.
     * @details 상태 응답과 상태 알림의 본문은 `ServerDirectoryStatus` 입니다.
     */
    struct SW_KIT_API ServerDirectoryProtocol
    {
        using Table        = OnlineProtocolTable<ServerDirectoryMethod, OnlineMethodList<ServerDirectoryMethod::GetStatus, ServerDirectoryMethod::AssignServer, ServerDirectoryMethod::ListServers, ServerDirectoryMethod::ListChannels, ServerDirectoryMethod::EnterChannel, ServerDirectoryMethod::LeaveChannel, ServerDirectoryMethod::ModerateChannel>,
                                                 OnlinePushList<ServerDirectoryMethod::Status, ServerDirectoryMethod::ChannelChanged>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = ServerDirectoryResult;

        static const OnlineProtocolEntry kOnlineEntry; ///< 온라인 스키마 해시에 섞이는 이 키트의 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다
    };
} // namespace sw
