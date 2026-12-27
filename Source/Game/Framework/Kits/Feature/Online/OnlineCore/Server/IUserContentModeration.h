/**
 * @file IUserContentModeration.h
 * @brief 사용자 제작 콘텐츠를 운영 쪽에서 내리는 인터페이스입니다. UserContent 키트가 구현하고, GM 키트가 신고된 콘텐츠를 내릴 때 부릅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

namespace sw
{
    /**
     * @class IUserContentModeration
     * @brief 콘텐츠 내리기입니다. 저장소 스레드에서 부릅니다(상태가 없어야 한다).
     * @details 권한 확인 · 감사 기록 · 커밋은 부르는 쪽이 한다. 지우기를 그 트랜잭션에 붙이므로 기록 없이 지워지거나 지우지 못한 채 기록만 남지 않는다.
     */
    class IUserContentModeration
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kUserContent; ///< 이 인터페이스를 내는 키트다

        IUserContentModeration()          = default;
        virtual ~IUserContentModeration() = default;

        IUserContentModeration( const IUserContentModeration& )            = delete;
        IUserContentModeration& operator=( const IUserContentModeration& ) = delete;

        /**
         * @brief 콘텐츠 @p contentKey 를 올린 계정과 상관없이 지우는 쓰기를 @p inoutTransaction 에 붙입니다. 올린 계정의 상한 자리도 돌아온다.
         * @param connection 커밋할 시도의 연결입니다. 여기서 읽은 콘텐츠가 그 커밋의 조건이 되어, 그사이 지워지면 충돌로 다시 읽는다.
         * @param outAuthorID 올린 계정입니다(감사 기록의 대상).
         * @return Ok, 없으면 NotFound, 키 모양이 아니면 Invalid, 저장소 문제면 그 결과입니다. Ok 가 아니면 아무것도 붙이지 않습니다.
         */
        [[nodiscard]] virtual ServiceStoreResult stageTakeDown( IServiceStoreConnection& connection, string_view contentKey, ServiceTransaction& inoutTransaction,
                                                                AccountID& outAuthorID ) const = 0;
    };
} // namespace sw
