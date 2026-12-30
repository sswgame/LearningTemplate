/**
 * @file AdminStoreLogic.h
 * @brief GM 명령의 저장 부분입니다. 권한 확인, 효과, 감사 기록, 멱등 기록을 한 트랜잭션에 처리하는 저장소 스레드의 동기 함수입니다.
 * @details 처리 순서는 다음과 같다. 먼저 등급을 읽는다(`admin_role`). 상태를 바꾸는 명령이면 멱등 기록을 확인한다(`ServiceIdempotency`, 주인은 운영자 계정, 범위 `gm`).
 *          그다음 효과를 붙이고 감사 기록과 멱등 기록을 같은 트랜잭션에 넣어 커밋한다. 버전 충돌이 나면 다시 시도하며, 멱등 기록이 생겼으면 지난 결과를 돌려준다.
 *          감사 기록의 고유 값이 멱등 키이므로 같은 명령은 감사 기록도 하나뿐이다. 효과만 있고 기록이 없는 일은 생기지 않는다.
 *          회수는 음수가 되지 않게 막는다. 다만 환불 회수(`_bRefund`)는 빚을 허용한다. 사용자가 정한 정책이며 빚이 있는 동안은 그 재화를 쓸 수 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IAccountNameIndex;
    class ILedgerPolicy;
    class IUserContentModeration;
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
     * @brief 등급마다의 상한입니다. 기한 있는 제재(채팅 금지 · 정지)의 최대 길이와, 명령 하나가 자산 하나에 새로 만들어 내는 양(지급 · GM 우편 첨부)의 최대치입니다.
     * @details 제재 길이에 상한이 없으면 Operator 가 `INT64_MAX` 까지의 정지로 영구 정지(Super 등급)를 대신한다(감사 O-16). Super 는 영구 정지를 걸 수 있어 제재 길이 상한이 없다.
     *          지급 상한은 Super 에도 둔다. 오타 한 번이나 털린 GM 계정 하나가 찍어 낼 수 있는 양을 묶는다.
     *          값은 키트 설정(필수)에서 온다 — 이 형식이 설정의 `_roleLimit` 객체 그대로다(`AdminKitConfig`). 설정 칸과 쓰는 칸을 따로 두고 옮겨 적지 않는다.
     *          빠지거나 범위 밖인 칸은 설정 읽기가 거절하고, 등급 표의 빈 칸(`None`)은 `isSet` 이 거절해 서비스가 서지 않는다(낮은 등급으로 열리지 않는다).
     */
    REFLECT()
    struct AdminRoleLimit
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Max = 87600, Units = h )
        Duration _supportMaxSanction{}; ///< Support 가 걸 수 있는 최대 길이(채팅 금지, 감사 O-16)
        /** @brief Operator 가 걸 수 있는 채팅 금지 · 정지의 최대 길이입니다. 영구 정지와 그보다 긴 제재는 Super 의 일이다. */
        PROPERTY( Required, Min = 1, Max = 87600, Units = h )
        Duration _operatorMaxSanction{};
        /** @brief Operator 가 걸 수 있는 매칭 제한의 최대 길이입니다. 그보다 긴 제한은 Super 의 일이다. */
        PROPERTY( Required, Min = 1, Max = 87600, Units = h )
        Duration _operatorMaxMatchBan{};
        /** @brief Operator 가 명령 하나로 자산 하나에 만들어 낼 수 있는 최대 양입니다(지급, GM 우편은 같은 자산의 첨부 합). 넘는 명령은 거절 감사 줄을 남긴다. */
        PROPERTY( Required, Min = 1, Max = 1000000000 )
        int64 _operatorMaxGrant{ 0 };
        /** @brief Super 의 같은 상한입니다. Super 도 상한을 둬 오타 · 털린 계정 하나의 피해를 묶는다. */
        PROPERTY( Required, Min = 1, Max = 1000000000 )
        int64 _superMaxGrant{ 0 };
        /** @brief 명령 하나가 받는 계정 하나에 발행하는 장비 개체 수의 최대치입니다. 장비 한 개는 값이 커 화폐와 같은 양 상한으로는 묶이지 않는다. 원장 한 이동의 다리 수(16)를 넘지 못한다. */
        PROPERTY( Required, Min = 1, Max = 16 )
        int64 _operatorMaxEquipmentGrant{ 0 };
        PROPERTY( Required, Min = 1, Max = 16 )
        int64 _superMaxEquipmentGrant{ 0 };
        /** @brief 제재 종류별로 걸거나 풀 수 있는 가장 낮은 등급입니다(Support 이상). 설정의 키는 제재 종류 이름이다. */
        PROPERTY( Required )
        EnumArray<ServiceSanctionType, AdminRole> _sanctionRole{};
        /** @brief 채널 · 서버 범위 제재(입장 금지 · 채팅 금지)의 종류별 가장 낮은 등급입니다(Support 이상). */
        PROPERTY( Required )
        EnumArray<ServiceScopedSanctionType, AdminRole> _scopedRole{};
        PROPERTY( Required )
        AdminRole _rollbackRole{ AdminRole::None }; ///< 운영 롤백(미리 보기 · 적용)의 가장 낮은 등급(Operator 이상)
        PROPERTY( Required )
        AdminRole _contentTakeDownRole{ AdminRole::None }; ///< 사용자 제작 콘텐츠 내리기의 가장 낮은 등급(Support 이상)
        PROPERTY( Required, Min = 1, Max = 87600, Units = h )
        Duration _rollbackMaxSpan{}; ///< 롤백 한 번이 고를 수 있는 가장 긴 기간

        /** @brief 롤백에 필요한 등급입니다. 설정이 Operator 아래면 누구도 가질 수 없는 등급(`Count`)입니다. */
        [[nodiscard]] AdminRole getRollbackRole() const { return _rollbackRole >= AdminRole::Operator ? _rollbackRole : AdminRole::Count; }
        /** @brief 콘텐츠 내리기에 필요한 등급입니다. 설정이 Support 아래면 누구도 가질 수 없는 등급(`Count`)입니다. */
        [[nodiscard]] AdminRole getContentTakeDownRole() const { return _contentTakeDownRole >= AdminRole::Support ? _contentTakeDownRole : AdminRole::Count; }

        /** @brief 상한이 모두 있으면 true 입니다. */
        [[nodiscard]] bool isSet() const
        {
            const bool bLengthSet = _supportMaxSanction > Duration::zero() && _operatorMaxSanction > Duration::zero() && _operatorMaxMatchBan > Duration::zero();
            for ( const AdminRole role : _sanctionRole )
            {
                const bool bCanSanction = AdminRole::Support <= role && role < AdminRole::Count; // None · Viewer 는 제재하지 않는 등급이다
                if ( bCanSanction == false )
                    return false;
            }
            for ( const AdminRole role : _scopedRole )
            {
                if ( role < AdminRole::Support || AdminRole::Super < role )
                    return false;
            }
            const bool bRollbackSet = getRollbackRole() < AdminRole::Count && _rollbackMaxSpan > Duration::zero();
            const bool bGrantSet    = _operatorMaxGrant > 0 && _superMaxGrant > 0 && _operatorMaxEquipmentGrant > 0 && _superMaxEquipmentGrant > 0;
            const bool bTakeDownSet = getContentTakeDownRole() < AdminRole::Count;
            const bool bRoleSet     = bRollbackSet && bTakeDownSet;
            return bLengthSet && bRoleSet && bGrantSet;
        }
        /** @brief Super 아래의 @p role 이 걸 수 있는 @p type 제재의 최대 길이입니다. 걸 수 없는 조합은 0 이다. */
        [[nodiscard]] Duration getMaxSanction( AdminRole role, ServiceSanctionType type ) const
        {
            if ( role < AdminProtocol::getRequiredRole( AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), type, _sanctionRole ) )
                return Duration::zero();
            const Duration operatorMax = type == ServiceSanctionType::MatchBan ? _operatorMaxMatchBan : _operatorMaxSanction;
            if ( role == AdminRole::Support )
                return _supportMaxSanction < operatorMax ? _supportMaxSanction : operatorMax; // 아래 등급이 위 등급보다 길게 걸지 않는다
            return role == AdminRole::Operator ? operatorMax : Duration::zero();
        }
        /** @brief Super 아래의 @p role 이 걸 수 있는 범위 제재의 최대 길이입니다. 걸 수 없는 등급은 0 이다. */
        [[nodiscard]] Duration getMaxScopedSanction( AdminRole role, ServiceScopedSanctionType type ) const
        {
            if ( role < _scopedRole[type] )
                return Duration::zero();
            if ( role == AdminRole::Support )
                return _supportMaxSanction < _operatorMaxSanction ? _supportMaxSanction : _operatorMaxSanction;
            return role == AdminRole::Operator ? _operatorMaxSanction : Duration::zero();
        }
        /** @brief @p role 이 명령 하나로 자산 하나에 만들어 낼 수 있는 최대 양입니다. 지급 명령을 쓸 수 없는 등급은 0 이다. */
        [[nodiscard]] int64 getMaxGrant( AdminRole role ) const
        {
            if ( role >= AdminRole::Super )
                return _superMaxGrant;
            return role == AdminRole::Operator ? _operatorMaxGrant : 0;
        }
        /** @brief @p role 이 명령 하나로 계정 하나에 발행할 수 있는 장비 개체 수입니다. 지급 명령을 쓸 수 없는 등급은 0 이다. */
        [[nodiscard]] int64 getMaxEquipmentGrant( AdminRole role ) const
        {
            if ( role >= AdminRole::Super )
                return _superMaxEquipmentGrant;
            return role == AdminRole::Operator ? _operatorMaxEquipmentGrant : 0;
        }
    };

    /**
     * @brief 명령 하나의 입력입니다. 값으로 담으며 작업이 들고 저장소 스레드로 갑니다.
     * @details 원장 정책은 참조 멤버라 `AdminCommand command{ policy };` 로만 만든다. 정책을 빠뜨린 명령은 컴파일되지 않는다.
     */
    struct AdminCommand
    {
        const ILedgerPolicy&          _policy;
        AdminRoleLimit                _roleLimit{};
        AdminRequest                  _request{};
        const IAccountNameIndex*      _pNameIndex{ nullptr };         ///< 이름으로 찾기(접속하지 않은 계정 포함)이다. 계정 키트가 없으면 null 이고 이름 찾기는 UnknownAccount 이다
        const IUserContentModeration* _pContentModeration{ nullptr }; ///< 콘텐츠 내리기이다. UserContent 키트가 없으면 null 이고 그 명령은 Unavailable 이다
        AccountID                     _adminID{ kInvalidAccountID };
        uint64                        _keyHigh{ 0 }; ///< 멱등 키이다. 상태를 바꾸는 명령에는 필수이다
        uint64                        _keyLow{ 0 };
        uint64                        _issueSeed{ 0 }; ///< 지급이 발행하는 장비 개체의 서버 보안 난수. 명령 지문에는 들지 않는다(재전송은 멱등 기록이 답한다)
        UnixMilliseconds              _now{ 0 };
        uint16                        _method{ 0 };
    };

    /** @brief GM 명령 저장 함수 모음입니다. 저장소 스레드에서 부릅니다. */
    struct SW_KIT_SERVER_API AdminStoreLogic
    {
        static const ServiceRecordTable<AdminRoleRecord>& getRoleTable(); ///< "admin_role" 이다. 키는 계정 16진 문자열이다
        /** @brief 탈퇴한 계정의 GM 등급(`admin_role`)과 그 계정이 낸 명령의 멱등 기록을 지웁니다(`IAccountDeletionListener`). GM 감사 기록은 감사 보존 기간까지 남긴다. */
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
