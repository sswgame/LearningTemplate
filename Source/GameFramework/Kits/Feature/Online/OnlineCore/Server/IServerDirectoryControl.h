/**
 * @file IServerDirectoryControl.h
 * @brief 서버 디렉터리의 점검과 공지를 바꾸는 인터페이스입니다. 서버 디렉터리 키트가 구현해 서버 조립 문맥(`OnlineServerKitContext::_kits`)에 내놓고, GM 키트가 읽어 부릅니다.
 * @details - 키트끼리 include 하지 않도록 값은 기반 타입으로만 주고받습니다. 서버 디렉터리 키트가 자기 형식(`MaintenanceWindow`, `ServiceAnnouncement`)으로 옮기고 같은 규칙으로 검사합니다.
 *          - 변경은 운영자 권한 증명(`ServiceOperator`)을 받아야만 부를 수 있습니다. 가드가 쓰는 저장 일 안에서 허락을 보고, 거절하면 Forbidden 과 거절 감사 줄을 남깁니다.
 *          - 변경은 비동기입니다. 결과는 부른 쪽이 준 요청 태그와 함께 `takeControlCompletions` 로 받습니다. 감사 기록은 구현이 변경과 같은 트랜잭션에 씁니다.
 *          - 서비스 스레드 하나에서만 씁니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Time/TimePoint.h"

#include "GameFramework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "GameFramework/Runtime/Online/Identity/AccountIdentity.h"
#include "GameFramework/Runtime/Online/Service/OnlineServerKitName.h"

namespace sw
{
    /** @brief 점검 창 하나의 변경입니다. 범위는 `all` 이거나 서버 종류 이름입니다. */
    struct ServerDirectoryMaintenanceChange
    {
        vector<AccountID> _listAllowedAccount{}; ///< 점검 중에도 들어갈 수 있는 계정(GM, 테스터)이다
        string            _scope{};
        string            _messageKey{}; ///< 안내 문구의 로컬라이제이션 키이다
        UnixMilliseconds  _start{};
        UnixMilliseconds  _end{}; ///< 0이면 해제할 때까지이다
    };
} // namespace sw

namespace sw
{
    /** @brief 공지 하나의 변경입니다. 같은 id 를 다시 올리면 덮어씁니다. */
    struct ServerDirectoryAnnouncementChange
    {
        string           _text{}; ///< `_bLiteralText` 가 false 이면 로컬라이제이션 키이고, true 이면 GM 이 쓴 문구이다
        uint64           _announcementID{ 0 };
        UnixMilliseconds _start{};
        UnixMilliseconds _end{}; ///< 0이면 내릴 때까지이다
        int32            _priority{ 0 };
        uint8            _bLiteralText{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 변경 결과입니다. */
    enum class ServerDirectoryControlResult : uint8
    {
        Ok = 0,
        Invalid,    ///< 규칙에 맞지 않는 값이다
        NotFound,   ///< 없는 공지나 점검이다
        Forbidden,  ///< 운영자 가드가 허락하지 않았다(등급 부족 · 그사이 강등)
        Unavailable ///< 저장소를 쓸 수 없다. 다시 하면 된다
    };

    /** @brief 변경 하나의 완료입니다. */
    struct ServerDirectoryControlCompletion
    {
        uint64                       _requestTag{ 0 };
        ServerDirectoryControlResult _result{ ServerDirectoryControlResult::Ok };
    };
} // namespace sw

namespace sw
{
    /**
     * @class IServerDirectoryControl
     * @brief 점검과 공지를 바꾸는 창입니다. @p instigator 는 감사 기록의 GM 계정과 그 허락 확인입니다(라이브 운영 `ILiveEventControl` 과 같다).
     */
    class IServerDirectoryControl
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kDirectory; ///< 이 인터페이스를 내는 키트다. 받는 키트의 의존 이름이 여기서 나온다(`OnlineServerKit`)

        IServerDirectoryControl()          = default;
        virtual ~IServerDirectoryControl() = default;

        IServerDirectoryControl( const IServerDirectoryControl& )            = delete;
        IServerDirectoryControl& operator=( const IServerDirectoryControl& ) = delete;

        virtual void setMaintenance( const ServerDirectoryMaintenanceChange& change, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag ) = 0;
        virtual void clearMaintenance( string_view scope, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag )                            = 0;
        virtual void postAnnouncement( const ServerDirectoryAnnouncementChange& change, const ServiceOperator& instigator, UnixMilliseconds now, uint64 requestTag )                = 0;
        virtual void removeAnnouncement( uint64 announcementID, const ServiceOperator& instigator, UnixMilliseconds now, uint64 requestTag )                                        = 0;
        /** @brief 끝난 변경을 @p outListCompletion 뒤에 붙입니다. */
        virtual void takeControlCompletions( vector<ServerDirectoryControlCompletion>& outListCompletion ) = 0;
    };
} // namespace sw
