/**
 * @file ServerDirectoryLogic.h
 * @brief 서버 디렉터리 로직입니다. 배정, 상태, 목록은 메모리에서 바로 응답하고, 점검과 공지의 변경은 영속 레코드와 감사 기록을 한 트랜잭션으로 씁니다. 전송은 모르며 서비스 스레드 하나에서 씁니다.
 * @details - 점검과 공지는 영속 테이블(`sd_maintenance`, `sd_notice`)에 있다. 주기(기본 30초)마다 다시 읽고, 다른 서버가 바꿨다는 버스 알림(`notifyChanged`, 바인딩이 부른다)이 오면 바로 읽는다.
 *            버스는 최대 한 번만 배달하므로 주기적인 읽기가 놓친 변경을 메운다. 바꾼 서버는 쓰기가 끝나면 버스 `sd.changed` 를 낸다.
 *          - 보이는 내용(기간 안의 점검과 공지)의 해시가 바뀌면 `takeStatusChange` 가 true 이다. 다시 읽기나 기간 경계에서 바뀌며, 시작과 끝은 다시 읽지 않아도 보이는 내용이 바뀐다. 바인딩이 이 서버의 모든 클라이언트에 알린다.
 *          - 배정은 서버 종류마다 기반 계층의 `ServerDirectoryReader` 하나(설정 `_listServerKind`)의 스냅샷으로 고른다. 기반 계층의 `ServerSelectionQuery` 규칙을 따른다.
 *            점검이 걸린 종류는 허용 계정만 배정받으며, 그들은 Maintenance 상태의 서버도 후보가 된다.
 *          - 게임 포트도 같은 점검을 본다. 로직이 든 받아들이기 정책(`MaintenanceConnectAdmission`)을 키트가 문맥에 내놓고, 계정 키트의 `gameConnect` 가 배정을 거치지 않고
 *            바로 붙는 연결을 그 정책으로 거절한다.
 *          - 변경 API 는 클라이언트 네트워크 메서드로 열지 않는다. GM 도구(Game_Admin)는 서버 조립 문맥의 `IServerDirectoryControl` 로 부르고 완료를 `takeControlCompletions` 로 받는다.
 *            같은 프로세스의 다른 코드와 테스트는 `setMaintenance` 등을 직접 부르고 `takeCompletions` 로 받는다. 한 서비스의 완료를 두 쪽이 함께 거두지 않는다.
 *
 *          PlayFab Title News(공지)와 타이틀 점검, 국내 MMO 의 "서버 선택과 점검 화이트리스트" 와 같은 구조이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IConnectAdmission.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IServerDirectoryControl.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServerDirectoryReader.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceAuditedWriteQueue.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryTypes.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryKitConfig.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CacheStoreRouter;
    class Deadline;
    class ServiceStore;
    struct ServiceTTLRule;
    template <typename TRecord>
    class ServiceRecordTable;
    class ServerBus;

    /** @brief 서버 디렉터리 설정입니다. */
    struct ServerDirectoryLogicDesc : ServerDirectoryPolicy
    {
        vector<string> _listServerKind{};     ///< 배정과 목록을 받는 서버 종류이다(예: "game")
        string         _connectKind{};        ///< 이 서버의 종류(온라인 설정 `_serverKind`)이다. 게임 포트의 받아들이기 정책이 이 종류에 걸린 점검을 본다
        Duration       _seatReservationTTL{}; ///< 필수 — 서버 사이의 좌석 예약 창(서버 설정 `_seatReservation`)
    };
} // namespace sw

namespace sw
{
    /**
     * @class MaintenanceConnectAdmission
     * @brief 게임 포트의 점검 받아들이기 정책입니다. 이 서버 종류에 걸린 점검 창이 기간 안이면 그 창의 허용 계정만 받습니다.
     * @details - 로직이 점검 표를 다시 읽을 때마다 창을 넘기고(`replaceWindows`) 틱마다 시각을 넣는다. 접속 인증기는 네트워크 스레드에서 물으므로 창은 잠금 하나로 지킨다.
     *          - 점검 표를 한 번도 읽지 못했으면 모두 거절한다. 키트는 `start` 에서 표를 읽어야 서므로(`ServerDirectoryLogic::loadNow`) 운영에서 이 상태로 묻는 일은 없다.
     */
    class SW_KIT_SERVER_API MaintenanceConnectAdmission final : public IConnectAdmission
    {
    public:
        MaintenanceConnectAdmission();

        MaintenanceConnectAdmission( const MaintenanceConnectAdmission& )            = delete;
        MaintenanceConnectAdmission& operator=( const MaintenanceConnectAdmission& ) = delete;

        /** @brief 이 서버의 종류를 받습니다. 창을 넘기기 전에 서비스 스레드에서 부릅니다. */
        void setServerKind( string_view kind ) { _kind = string( kind ); }
        /** @brief 다시 읽은 점검 창 전체 @p listWindow 에서 이 서버 종류에 걸리는 것만 남깁니다. 서비스 스레드에서 부릅니다. */
        void replaceWindows( const vector<MaintenanceWindow>& listWindow );
        void setNow( UnixMilliseconds now ) { _now.store( now, std::memory_order_relaxed ); }

        bool isAccepted( AccountID accountID ) const override;
        /** @brief 점검 표를 한 번이라도 읽었으면 true 입니다. */
        bool isLoaded() const;

    private:
        mutable mutex                         _mutex;                  ///< 창 목록을 지킨다(인증기는 네트워크 스레드)
        vector<MaintenanceWindow> _listWindow SW_GUARDED_BY( _mutex ); ///< 이 서버 종류에 걸리는 점검 창이다(기간은 물을 때 본다)
        string                                _kind;                   ///< 서비스 스레드만 쓴다
        atomic<UnixMilliseconds>              _now;
        uint8 _bLoaded                        SW_GUARDED_BY( _mutex ); ///< 점검 표를 한 번이라도 읽었다
    };
} // namespace sw

namespace sw
{
    /** @brief 빌려 쓰는 객체들입니다. 로직보다 오래 살아야 합니다. */
    struct ServerDirectoryDependencies
    {
        ServiceStore*     _pStore{ nullptr };  ///< 필수
        CacheStoreRouter* _pRouter{ nullptr }; ///< 필수이다. 서버 목록에 쓴다
        ServerBus*        _pBus{ nullptr };    ///< 서버가 한 대이면 null 이다. 바꾼 뒤 알리기만 하며 받기는 바인딩이 구독한다
    };
} // namespace sw

namespace sw
{
    /** @brief 변경 요청의 완료입니다. */
    struct ServerDirectoryCompletion
    {
        uint64                       _requestTag{ 0 };
        ServerDirectoryServiceResult _result{ ServerDirectoryResult::Ok };
    };
} // namespace sw

namespace sw
{
    /** @brief 점검이나 공지를 바꿨다는 버스 신호의 본문입니다. 필드가 없고 받는 서버가 다시 읽습니다. */
    REFLECT()
    struct SW_KIT_SERVER_API ServerDirectoryChanged
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 의미 버전
    };
} // namespace sw

namespace sw
{
    /** @brief 서버 간 버스 주제입니다. 다른 모듈이 값으로 읽으므로 내보내는 클래스 밖에 둡니다. */
    struct ServerDirectoryBus
    {
        static constexpr ServerBusTopic<ServerDirectoryChanged> kChangedTopic{ "sd.changed" }; ///< 점검이나 공지를 바꿨다는 알림이다. 받는 서버가 다시 읽는다
    };
} // namespace sw

namespace sw
{
    /**
     * @class ServerDirectoryLogic
     * @brief 서버 디렉터리 로직 서비스입니다.
     */
    class SW_KIT_SERVER_API ServerDirectoryLogic final : public IServerDirectoryControl
    {
    public:
        static const ServiceRecordTable<MaintenanceWindow>&   getMaintenanceTable();  ///< "sd_maintenance" 이다
        static const ServiceRecordTable<ServiceAnnouncement>& getAnnouncementTable(); ///< "sd_notice" 이다

        ServerDirectoryLogic();
        ~ServerDirectoryLogic() override;

        ServerDirectoryLogic( const ServerDirectoryLogic& )            = delete;
        ServerDirectoryLogic& operator=( const ServerDirectoryLogic& ) = delete;

        void initialize( const ServerDirectoryDependencies& dependencies, const ServerDirectoryLogicDesc& settings );
        /**
         * @brief 점검 · 공지 표를 지금 읽고 끝날 때까지 저장소를 비웁니다(키트 `start`). 읽지 못했거나 @p deadline 이 지나면 false 이고, 키트는 기동을 멈춥니다.
         * @details 게임 포트의 인증기는 이 뒤에 묶인다(`gameConnect` 는 구현 목록의 제공 키트인 이 키트 다음에 선다). 점검을 모르는 채로 받거나 모두 거절하는 창이 없다.
         */
        [[nodiscard]] bool loadNow( UnixMilliseconds now, const Deadline& deadline );
        /** @brief 끝난 공지(`sd_notice`)의 TTL 규칙입니다(커서 규칙, 끝이 없는 공지는 남긴다). */
        static ServiceTTLRule makeAnnouncementTTLRule( Duration expireAfter );
        /** @brief 끝난 점검 창(`sd_maintenance`)의 TTL 규칙입니다(커서 규칙, 끝이 없는 점검은 남긴다). */
        static ServiceTTLRule makeMaintenanceTTLRule( Duration expireAfter );
        /** @brief 서버 목록 읽기를 멈추고 기다리던 캐시 요청을 취소합니다. 맡긴 저장소 작업은 저장소의 `shutdown` 과 `pollCompletions` 가 회수하므로 이 객체는 그때까지 살아 있어야 합니다. */
        void shutdown();

        /** @brief 목록 읽기, 주기적인 다시 읽기, 기간 경계 판정을 합니다. 라우터와 저장소의 완료는 호스트(또는 서버 루프)가 비웁니다. */
        void update( UnixMilliseconds now );
        /** @brief 다른 서버가 점검이나 공지를 바꿨음을 버스(`ServerDirectoryBus::kChangedTopic`)로 받았을 때 부릅니다. 다음 tick 에 다시 읽습니다. */
        void notifyChanged();
        /** @brief 보이는 상태가 지난번 이후 바뀌었으면 true 입니다. 읽으면 표시를 지웁니다. */
        [[nodiscard]] bool takeStatusChange();

        // 클라이언트 요청 함수들이며 동기이고 메모리에서 처리한다
        ServerDirectoryStatus makeStatus( UnixMilliseconds now ) const;
        /** @brief 서버를 고릅니다. 모르는 종류 · 틀린 지역 이름은 키트 오류 `kUnknownKind`, 아니면 업무 결과(`Ok` · `NoServer` · `Maintenance`)이고 @p outAssignment 를 채웁니다. */
        [[nodiscard]] ServerDirectoryServiceResult assignServer( AccountID accountID, const ServerAssignmentRequest& request, UnixMilliseconds now, ServerAssignment& outAssignment );
        [[nodiscard]] ServerDirectoryServiceResult listServers( string_view kind, UnixMilliseconds now, vector<ServerListEntry>& outListEntry ) const;
        /** @brief 지금 @p kind 에 걸린 점검이 @p accountID 를 막으면 true 입니다. 배정이 부르고, 막으면 그 점검 창을 @p pOutWindow 에 채웁니다. 게임 포트는 `getConnectAdmission` 으로 같은 규칙을 봅니다. */
        bool isBlockedByMaintenance( string_view kind, AccountID accountID, UnixMilliseconds now, MaintenanceWindow* pOutWindow = nullptr ) const;
        /** @brief 게임 포트의 점검 받아들이기 정책입니다. 키트가 `initialize` 에서 문맥에 내놓습니다(로직과 수명이 같다). */
        IConnectAdmission& getConnectAdmission() { return _connectAdmission; }

        // 변경 함수들이며 비동기이다. 완료는 takeCompletions 로 받는다. @p instigator 는 감사 기록의 GM 계정과 허락 가드이다 — 가드가 거절하면 kForbidden 과 거절 감사 줄이다.
        void setMaintenance( const MaintenanceWindow& window, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag );
        void clearMaintenance( string_view scope, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag ) override;
        void postAnnouncement( const ServiceAnnouncement& announcement, const ServiceOperator& instigator, UnixMilliseconds now, uint64 requestTag );
        void removeAnnouncement( uint64 announcementID, const ServiceOperator& instigator, UnixMilliseconds now, uint64 requestTag ) override;

        void takeCompletions( vector<ServerDirectoryCompletion>& outListCompletion ) { _writeQueue.takeCompletions( outListCompletion ); }

        // IServerDirectoryControl — GM 키트가 서버 조립 문맥으로 부른다
        void setMaintenance( const ServerDirectoryMaintenanceChange& change, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag ) override;
        void postAnnouncement( const ServerDirectoryAnnouncementChange& change, const ServiceOperator& instigator, UnixMilliseconds now, uint64 requestTag ) override;
        void takeControlCompletions( vector<ServiceControlCompletion>& outListCompletion ) override { _writeQueue.takeControlCompletions( outListCompletion ); }

        uint64 getStatusRevision() const { return _statusRevision; }
        int32  getPendingCount() const { return _store.getOpenCount(); }

        /** @brief 저장소 작업의 `complete` 가 호출합니다. 키트 안에서만 씁니다. */
        void applyReload( vector<MaintenanceWindow>&& listMaintenance, vector<ServiceAnnouncement>&& listAnnouncement, bool bReadOk, UnixMilliseconds now );

    private:
        void                   startReload( UnixMilliseconds now );
        void                   markStatusIfChanged( UnixMilliseconds now );
        uint64                 computeVisibleHash( UnixMilliseconds now ) const;
        ServerDirectoryReader* findReader( string_view kind ) const;
        /** @brief 아는 종류 · 맞는 지역의 배정입니다(`assignServer` 가 먼저 가린다). */
        ServerAssignment pickAssignment( AccountID accountID, const ServerAssignmentRequest& request, UnixMilliseconds now );
        void             submitWrite( ServiceAuditedWrite&& job, uint64 requestTag );

    private:
        vector<unique_ptr<ServerDirectoryReader>>           _listReader;
        vector<MaintenanceWindow>                           _listMaintenance;
        vector<ServiceAnnouncement>                         _listAnnouncement; ///< 우선순위 내림차순이다
        ServiceAuditedWriteQueue<ServerDirectoryCompletion> _writeQueue;
        ServerDirectoryLogicDesc                            _settings;
        ServerDirectoryDependencies                         _dependencies;
        uint64                                              _lastVisibleHash;
        uint64                                              _statusRevision;
        ServicePeriodicJob                                  _reloadJob; ///< 다시 읽기 일정(요청 · 주기 · 읽는 중)
        ServiceStoreTracker                                 _store;     ///< 저장소에 맡긴 일의 앞이다
        MaintenanceConnectAdmission                         _connectAdmission;
        uint8                                               _bStatusChanged;
    };
} // namespace sw
