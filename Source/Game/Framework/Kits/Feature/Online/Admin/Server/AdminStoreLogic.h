/**
 * @file AdminStoreLogic.h
 * @brief GM 명령의 저장 부분입니다. 권한 확인, 효과, 감사 기록, 멱등 기록을 한 트랜잭션에 처리하는 저장소 스레드의 동기 함수입니다.
 * @details 처리 순서는 다음과 같다. 먼저 등급을 읽는다(`admin_role`). 상태를 바꾸는 명령이면 멱등 기록을 확인한다(`ServiceIdempotency`, 범위 `gm.<16진>`).
 *          그다음 효과를 붙이고 감사 기록과 멱등 기록을 같은 트랜잭션에 넣어 커밋한다. 버전 충돌이 나면 다시 시도하며, 멱등 기록이 생겼으면 지난 결과를 돌려준다.
 *          감사 기록의 고유 값이 멱등 키이므로 같은 명령은 감사 기록도 하나뿐이다. 효과만 있고 기록이 없는 일은 생기지 않는다.
 *          회수는 음수가 되지 않게 막는다. 다만 환불 회수(`_bRefund`)는 빚을 허용한다. 사용자가 정한 정책이며 빚이 있는 동안은 그 재화를 쓸 수 없다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IAccountNameIndex;
    class ILedgerPolicy;
    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 계정 하나의 GM 등급 레코드(`admin_role`)입니다. `None` 은 레코드를 지워 나타낸다. */
    REFLECT()
    struct AdminRoleRecord
    {
        REFLECT_BODY();
        PROPERTY()
        AdminRole _role{ AdminRole::None };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /**
     * @brief 등급마다 걸 수 있는 기한 있는 제재(채팅 금지 · 정지)의 최대 길이입니다. Super 는 영구 정지까지 걸 수 있어 상한이 없습니다.
     * @details 상한이 없으면 Operator 가 `INT64_MAX` 까지의 정지로 영구 정지(Super 등급)를 대신한다(감사 O-16). 값은 키트 설정(필수)에서 온다.
     */
    struct AdminSanctionLimit
    {
        Duration _supportMax{};  ///< Support 가 걸 수 있는 최대 길이(채팅 금지)
        Duration _operatorMax{}; ///< Operator 가 걸 수 있는 최대 길이(채팅 금지 · 정지)

        /** @brief 두 상한이 모두 있으면 true 입니다. */
        [[nodiscard]] bool isSet() const { return _supportMax > Duration::zero() && _operatorMax > Duration::zero(); }
    };

    /**
     * @brief 명령 하나의 입력입니다. 값으로 담으며 작업이 들고 저장소 스레드로 갑니다.
     * @details 원장 정책은 참조 멤버라 `AdminCommand command{ policy };` 로만 만든다. 정책을 빠뜨린 명령은 컴파일되지 않는다.
     */
    struct AdminCommand
    {
        const ILedgerPolicy&     _policy;
        AdminSanctionLimit       _sanctionLimit{};
        AdminRequest             _request{};
        const IAccountNameIndex* _pNameIndex{ nullptr }; ///< 이름으로 찾기(접속하지 않은 계정 포함)이다. 계정 키트가 없으면 null 이고 이름 찾기는 UnknownAccount 이다
        AccountID                _adminID{ kInvalidAccountID };
        uint64                   _keyHigh{ 0 }; ///< 멱등 키이다. 상태를 바꾸는 명령에는 필수이다
        uint64                   _keyLow{ 0 };
        UnixMilliseconds         _now{ 0 };
        uint16                   _method{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief GM 명령 저장 함수 모음입니다. 저장소 스레드에서 부릅니다. */
    struct SW_KIT_SERVER_API AdminStoreLogic
    {
        static const ServiceRecordTable<AdminRoleRecord>& getRoleTable(); ///< "admin_role" 이다. 키는 계정 16진 문자열이다
        /** @brief 탈퇴한 계정의 GM 등급(`admin_role`)을 지웁니다(`IAfterDeleteAccount`). GM 감사 기록은 감사 보존 기간까지 남긴다. */
        [[nodiscard]] static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now );

        static AdminServiceResult execute( IServiceStoreConnection& connection, const AdminCommand& command, AdminReply& outReply );
        /** @brief 등급을 읽습니다. 레코드가 없으면 None 과 버전 0을 반환합니다. */
        [[nodiscard]] static ServiceStoreResult readRole( IServiceStoreConnection& connection, AccountID accountID, AdminRole& outRole, uint64& outVersion );
        /** @brief 운영 쓰기를 거는 키트(라이브 운영)가 같은 저장 일 안에서 @p adminID 의 등급이 @p required 이상인지 보게 하는 가드입니다. 읽은 등급은 그 커밋의 조건이 된다. */
        [[nodiscard]] static shared_ptr<const IServiceWriteGuard> makeRoleGuard( AccountID adminID, AdminRole required );
        /** @brief 서버 설정의 첫 관리자를 넣습니다. 레코드가 없을 때만 넣으며 감사 기록의 instigator 는 "system.bootstrap" 입니다. 운영 중에 바뀐 등급은 덮어쓰지 않습니다. */
        static AdminServiceResult seedRole( IServiceStoreConnection& connection, AccountID accountID, AdminRole role, UnixMilliseconds now );
    };
} // namespace sw
