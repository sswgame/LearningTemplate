/**
 * @file UserContentService.h
 * @brief 사용자 제작 콘텐츠 공유 서비스(서버)입니다. 올리기 · 목록 · 받기 · 신고 · 지우기를 저장소 작업으로 맡기고 완료에서 응답합니다.
 * @details - 프로토콜 표로 선다(`OnlineProtocolService`). 로그인 · 본문 상한 · 멱등 키는 기반이 먼저 거른다 — 모든 메서드가 로그인한 계정의 것이다.
 *          - 올리기는 종류(설정의 허용 목록)와 크기(설정 상한)를 저장소에 닿기 전에 가른다. 받지 않을 올리기는 올리기 창을 쓰지 않는다.
 *          - 올리기와 신고는 계정마다 서버 전체 창(`SharedWindowCounter`)으로 센 뒤에 저장소로 간다. 캐시가 세지 못하면 거절한다(fail-closed).
 *            창이 찬 올리기는 이미 받은 것의 재전송인지만 저장소에서 본다. 답을 잃은 클라이언트가 같은 멱등 키로 다시 물으면 앞의 키를 받는다.
 *          - 저장 규칙(계정 상한 · 소유 확인 · 신고 큐)은 `UserContentStoreLogic` 에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_set.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"
#include "Game/Framework/Kits/Feature/Online/UserContent/Runtime/UserContentProtocol.h"
#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentKitConfig.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"

namespace sw
{
    struct OnlineCallContext;
    struct UserContentCallInput;

    class CacheStoreRouter;
    class IAccountDirectory;
    class MetricRegistry;
    class OnlineServiceHost;
    class ServiceStore;

    /** @class UserContentService @brief 사용자 제작 콘텐츠 요청 처리기입니다. 서비스 스레드에서 씁니다. */
    class SW_KIT_SERVER_API UserContentService final : public OnlineProtocolService<UserContentService, UserContentProtocol>
    {
    public:
        UserContentService();
        ~UserContentService() override;

        UserContentService( const UserContentService& )            = delete;
        UserContentService& operator=( const UserContentService& ) = delete;

        /**
         * @brief 저장소를 잇고 지표를 등록합니다. 설정이 범위 밖이거나 종류 목록이 비었거나 키 글자가 아닌 종류 · 없는 제재가 있으면 오류를 남기고 false 입니다.
         * @param pDirectory 올린 계정의 표시 이름을 찾는 계정 키트의 창구입니다(빌려 쓴다). 없으면 목록의 이름이 빈 글입니다.
         */
        [[nodiscard]] bool initialize( ServiceStore& store, const UserContentKitConfig& config, const IAccountDirectory* pDirectory, MetricRegistry& metricRegistry );
        /** @brief 올리기 · 신고 창을 셀 캐시 라우터를 붙입니다(호스트가 선 뒤). 붙이기 전의 올리기 · 신고는 `kUnavailable` 입니다. */
        void attachCache( CacheStoreRouter& router );
        /** @brief 창 셈을 기다리던 호출을 끝내고, 맡긴 저장 일이 끝날 때까지 기다린 뒤 남은 호출을 버립니다. 저장소를 종료하기 전에 부릅니다. */
        void shutdown();

        /**
         * @brief 프로토콜 표의 메서드입니다. 요청 하나의 저장소 작업을 맡기고 완료에서 응답한다.
         * @details 몸통과 메서드마다의 명시적 인스턴스는 .cpp 에 있다.
         */
        template <typename TMethod>
        void handleCall( OnlineServerCall<TMethod> call, const OnlineCallContext& context, const typename TMethod::Request& request );

        // IOnlineServerService
        void onServiceTick( OnlineServiceHost& host, UnixMilliseconds now ) override;

    private:
        /** @brief 올리기 요청의 종류 · 크기를 설정과 견줍니다. 받을 수 있으면 Ok 입니다. */
        [[nodiscard]] UserContentServiceResult validateUpload( const UserContentUploadRequest& request ) const;
        /** @brief 저장소 작업을 맡기고 완료에서 @p call 을 끝냅니다. 올리기 · 신고는 계정 창을 센 뒤에 온다. */
        template <typename TMethod>
        void submitCall( OnlineServerCall<TMethod> call, const UserContentCallInput& input, typename TMethod::Request request );
        /** @brief 창이 찬 올리기를 끝냅니다. 같은 멱등 키로 이미 올린 콘텐츠가 있으면 그 키이고, 없으면 @p retryAfter 와 함께 `kRateLimited` 입니다. */
        void submitUploadReplay( OnlineServerCall<UserContentMethod::Upload> call, const UserContentCallInput& input, Duration retryAfter );
        /** @brief 기다릴 시간을 실어 `kRateLimited` 로 끝냅니다. */
        void failRateLimited( uint64 callID, Duration retryAfter );

    private:
        UserContentKitConfig     _config;
        const IAccountDirectory* _pDirectory;          ///< 계정 키트의 창구(빌려 쓴다). 없으면 null
        SharedWindowCounter      _rateWindow;          ///< 올리기 · 신고 한도의 서버 전체 셈이다(`attachCache` 가 붙이고 `shutdown` 이 뗀다)
        unordered_set<uint64>    _uniqueSetWindowCall; ///< 창 셈의 답을 기다리는 호출 번호. 창을 떼면 답이 오지 않아 `shutdown` 이 끝낸다
    };

    // 몸통은 .cpp 의 명시적 인스턴스다 — 프로토콜 표를 도는 다른 TU(테스트)가 몸통 없이 링크로 찾게 선언해 둔다.
    extern template void UserContentService::handleCall<UserContentMethod::Upload>( OnlineServerCall<UserContentMethod::Upload>, const OnlineCallContext&, const UserContentUploadRequest& );
    extern template void UserContentService::handleCall<UserContentMethod::List>( OnlineServerCall<UserContentMethod::List>, const OnlineCallContext&, const UserContentListRequest& );
    extern template void UserContentService::handleCall<UserContentMethod::Download>( OnlineServerCall<UserContentMethod::Download>, const OnlineCallContext&, const UserContentKeyRequest& );
    extern template void UserContentService::handleCall<UserContentMethod::Report>( OnlineServerCall<UserContentMethod::Report>, const OnlineCallContext&, const UserContentReportRequest& );
    extern template void UserContentService::handleCall<UserContentMethod::Delete>( OnlineServerCall<UserContentMethod::Delete>, const OnlineCallContext&, const UserContentKeyRequest& );
} // namespace sw
