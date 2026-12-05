/**
 * @file IAfterDeleteAccount.h
 * @brief 탈퇴 뒤 키트 정리 훅(`IAfterDeleteAccount`)과 그 감싸개(`AfterDeleteAccountFunction` · `AfterDeleteAccountMember`), 런타임이 키트마다 모은 항목(`AfterDeleteAccountEntry`)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

namespace sw
{
    class IServiceStoreConnection;
    enum class ServiceStoreResult : uint8;

    // 탈퇴 정리가 계정 레코드를 지운 뒤 키트마다 부르는 훅. 키트가 `IOnlineServerKit::getAfterDeleteAccount` 로 내놓고, 계정 키트의 탈퇴 정리가 재시도 대기열
    // (`account_after_delete`)로 모든 키트를 부른다. Nakama 런타임의 `RegisterAfterDeleteAccount` 훅, PlayFab DeletePlayer 가 타이틀 데이터 · 통계 · 친구를 함께 지우는 자리다.
    // 훅마다 판 번호를 든다. 훅을 고쳐 지난 탈퇴 계정에도 돌아야 하면 판을 올리고, 계정 키트가 탈퇴를 마친 계정 모두에 그 훅을 한 번 다시 부른다
    // (`LoginStoreLogic::replayAfterDeleteAccount`). 일반 서버의 데이터 마이그레이션(스키마 판 + 백필 작업)과 같은 길이라 키트마다 소급 정리 작업을 두지 않는다.
    /**
     * @class IAfterDeleteAccount
     * @brief 저장소 스레드(`ServiceStoreJob::run`)에서 부릅니다. 키트가 소유하며 바뀌지 않는 상태나 잠금으로 지킨 상태만 만져야 합니다(여러 저장소 일이 동시에 부를 수 있다).
     */
    class IAfterDeleteAccount
    {
    public:
        /** @brief 첫 판입니다. 판 1 훅은 탈퇴 때 대기열로만 돈다. 2 이상이면 그 판을 처음 본 회차가 지난 탈퇴 계정 모두에 다시 부른다. */
        static constexpr uint32 kFirstVersion = 1;

        IAfterDeleteAccount()          = default;
        virtual ~IAfterDeleteAccount() = default;

        IAfterDeleteAccount( const IAfterDeleteAccount& )            = delete;
        IAfterDeleteAccount& operator=( const IAfterDeleteAccount& ) = delete;

        /**
         * @brief 지운 계정 @p accountID 를 키나 값으로 둔 이 키트의 레코드를 지우거나 익명화합니다.
         * @details 멱등이어야 한다. 다 끝낼 때까지 대기열의 다음 회차가 다시 부르고, 판을 올리면 이미 정리한 계정에도 다시 부른다. 트랜잭션 상한 안에서 스스로 나눠 커밋한다.
         * @return 남은 것이 없으면 Ok, 충돌로 다 못 했으면 Conflict, 저장소 문제면 Unavailable 입니다. Ok 가 아니면 대기열에 남고, 다시 돌기는 그 쪽을 다음 회차에 처음부터 부릅니다.
         */
        [[nodiscard]] virtual ServiceStoreResult afterDeleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) const = 0;
        /** @brief 이 훅의 판입니다(`kFirstVersion` 이상). 지운 계정에 남는 레코드가 달라지는 수정이면 올린다. */
        [[nodiscard]] virtual uint32 getVersion() const = 0;
    };

    /** @brief 런타임이 키트마다 모은 탈퇴 훅입니다. 키트 이름이 그 훅의 다시 돌기 진행 키다. */
    struct AfterDeleteAccountEntry
    {
        const IAfterDeleteAccount* _pHook{ nullptr }; ///< 키트가 소유하고 탈퇴 정리보다 오래 산다
        string                     _kitName{};
    };

    /** @brief 상태 없는 저장 함수 하나 @p TErase 를 판 @p TVersion 의 훅으로 감쌉니다. 키트가 멤버로 두고 `getAfterDeleteAccount` 가 그 주소를 반환합니다. */
    template <ServiceStoreResult ( *TErase )( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ), uint32 TVersion>
    class AfterDeleteAccountFunction final : public IAfterDeleteAccount
    {
        static_assert( TVersion >= IAfterDeleteAccount::kFirstVersion, "an after-delete hook starts at version 1" );

    public:
        AfterDeleteAccountFunction() = default;

        [[nodiscard]] ServiceStoreResult afterDeleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) const override
        {
            return TErase( connection, accountID, now );
        }
        [[nodiscard]] uint32 getVersion() const override { return TVersion; }
    };

    /** @brief 주인 @p TOwner 의 상수 멤버 함수 @p TErase 를 판 @p TVersion 의 훅으로 감쌉니다(바뀌지 않는 정의를 읽는 서비스). 주인보다 짧게 삽니다. */
    template <class TOwner, ServiceStoreResult ( TOwner::*TErase )( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) const, uint32 TVersion>
    class AfterDeleteAccountMember final : public IAfterDeleteAccount
    {
        static_assert( TVersion >= IAfterDeleteAccount::kFirstVersion, "an after-delete hook starts at version 1" );

    public:
        explicit AfterDeleteAccountMember( const TOwner* pOwner )
            : _pOwner{ pOwner }
        {
        }

        [[nodiscard]] ServiceStoreResult afterDeleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) const override
        {
            return ( _pOwner->*TErase )( connection, accountID, now );
        }
        [[nodiscard]] uint32 getVersion() const override { return TVersion; }

    private:
        const TOwner* _pOwner;
    };
} // namespace sw
