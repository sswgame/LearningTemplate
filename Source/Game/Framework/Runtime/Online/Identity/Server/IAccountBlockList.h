/**
 * @file IAccountBlockList.h
 * @brief 서버의 계정 차단 목록 포트입니다(`IAccountDirectory` 와 같은 계정 포트 묶음).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class IServiceStoreConnection;
    enum class ServiceStoreResult : uint8;

    /** @brief 차단 조회의 답입니다. "모름" 을 막지 않음으로 접지 않으려고 셋으로 둔다. */
    ENUM()
    enum class AccountBlockState : uint8
    {
        NotBlocked = 0,
        Blocked,
        Unknown, ///< 막은 쪽의 관계를 이 서버가 아직 읽지 않았다(로그인 직후 읽는 중이거나 이 서버에 없다). 실시간 전달은 막힌 것처럼, 기록 읽기는 다시 묻게 한다(채팅)
    };

    // 계정끼리의 차단 목록을 묻는 포트 — 친구 키트(Game_Server_Social)가 구현하고, 채팅처럼 차단을 지켜야 하는 키트가 서버 조립에서 받는다(키트끼리는 include 하지 못한다).
    /**
     * @class IAccountBlockList
     * @brief 서비스 스레드에서 부릅니다. 이 서버에 접속한 계정의 목록만 메모리에서 답합니다(받는 쪽 서버가 판단한다).
     */
    class IAccountBlockList
    {
        // 순수 인터페이스라 내보내지 않는다. 인라인 생성자와 소멸자를 GameFramework.dll 이 내보내지 않으므로 dllimport 로 해석되면 키트 링크가 깨진다(C-3).
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kSocial; ///< 이 인터페이스를 내는 키트다. 받는 키트의 의존 이름이 여기서 나온다(`OnlineServerKit`)

        IAccountBlockList()          = default;
        virtual ~IAccountBlockList() = default;

        IAccountBlockList( const IAccountBlockList& )            = delete;
        IAccountBlockList& operator=( const IAccountBlockList& ) = delete;

        /** @brief @p ownerID 가 @p otherID 를 막았는지입니다. @p ownerID 의 관계를 이 서버가 아직 읽지 않았으면 Unknown 입니다. */
        virtual AccountBlockState getBlockState( AccountID ownerID, AccountID otherID ) const = 0;
        /**
         * @brief @p ownerID 가 @p otherID 를 막았는지 저장소에서 읽습니다. 저장소 스레드에서 부르며 두 계정이 어느 서버에 접속했든 답한다.
         * @details 받는 사람이 다른 서버에 있을 수 있는 쓰기(거래 초대)가 쓴다. 쓰는 일의 시도 연결로 부르면 읽은 줄이 그 커밋의 조건이 된다.
         *          읽지 못하면 Ok 가 아니고 @p outState 는 Unknown 이다. 부르는 쪽은 그 쓰기를 거절한다(막음을 없는 것으로 읽지 않는다).
         */
        [[nodiscard]] virtual ServiceStoreResult readBlockState( IServiceStoreConnection& connection, AccountID ownerID, AccountID otherID, AccountBlockState& outState ) const = 0;
    };
} // namespace sw
