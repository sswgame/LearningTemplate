/**
 * @file ServiceBackfillRecord.h
 * @brief 판 있는 서버 백필입니다. 진행(판 · 커서 · 끝 표지)을 레코드 한 줄에 두고 쪽 단위로 훑는다.
 * @details 쓰는 곳은 TTL 색인 백필(`ServiceTTLRule`), 판이 오른 탈퇴 훅 다시 돌기(`LoginStoreLogic::replayAccountDeletionHook`), 채팅 귓속말 참여자 색인 백필이다.
 *          진행은 `ServiceBackfillRecord::runPage` 가 읽고 적으며, 예약 회차로 돌리는 서비스 쪽 앞은 `ServiceBackfillJob` 이다.
 *          - 쪽 하나는 `IServiceBackfillStep::runPage` 가 읽는다. 채울 쓰기는 진행 줄과 같은 트랜잭션에 붙이고, 겹쳐 넣어도 같은 줄이어야 한다.
 *            스스로 커밋하는 단계(탈퇴 훅)는 멱등이어야 한다. 단계가 Ok 가 아니면 진행을 적지 않아 다음 호출이 같은 쪽부터 다시 돈다.
 *          - 진행 쓰기는 읽은 버전을 조건으로 한다. 서버 둘이 같은 쪽을 돌면 하나가 Conflict 로 진다.
 *          - 판을 올리면 처음부터 다시 훑는다. 진행의 판이 더 높으면 새 빌드가 먼저 돈 것이므로 끝난 것으로 보고 손대지 않는다.
 *            옛 빌드가 새 판의 커서를 옮기면 새 판이 그 사이를 건너뛰기 때문이다.
 *          - 배포 창(`rollout`) 안에 끝난 바퀴는 처음부터 다시 돈다. 순차 배포 중 옛 빌드가 새 꼴 없이 쓴 줄을 창이 지난 뒤 시작한 마지막 바퀴가 줍는다.
 *          - 진행 줄이 깨졌으면 처음부터 다시 훑는다. 백필은 다시 돌아도 결과가 같다.
 *          엔진(언리얼 · 유니티 · Godot)에는 서버 저장소 이전이 없다. MongoDB 의 기존 문서 색인 짓기(index build), DynamoDB GSI backfill,
 *          온라인 스키마 이전 도구(gh-ost · pt-online-schema-change)의 백필 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    template <typename TRecord>
    class ServiceRecordTable;

    class IServiceBackfillStep;
    struct ServiceBackfillReport;

    /**
     * @brief 백필 진행 한 줄과, 그 줄을 읽고 적으며 쪽 하나를 도는 함수입니다.
     * @details 표와 키는 쓰는 쪽이 정한다(TTL 은 `service_ttl_backfill` 의 `<표>/<접두어>`, 탈퇴 훅은 `account_after_delete_replay` 의 키트 이름).
     */
    REFLECT()
    struct SW_GAME_API ServiceBackfillRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = 256 )
        string _cursor{};
        PROPERTY( Name = "_activatedMs" )
        UnixMilliseconds _activated{}; ///< 이 판을 처음 본 시각. 배포 창을 잰다
        PROPERTY( Name = "_passStartMs" )
        UnixMilliseconds _passStart{}; ///< 이 바퀴를 시작한 시각
        PROPERTY()
        uint32 _version{ 0 };
        PROPERTY()
        bool _bDone{ false }; ///< 이 판은 끝났다. 거짓이면 이 바퀴가 도는 중이다

        ServiceRecordUnknownFields _unknownProperties{};

        /**
         * @brief @p progressKey 의 진행을 읽어 판 @p version 의 쪽 하나를 돌고, 진행을 단계의 쓰기와 같은 트랜잭션으로 적습니다.
         * @param rollout 판을 처음 본 뒤 이 시간 안에 끝난 바퀴는 다시 돈다. 0 이면 첫 바퀴가 끝날 때 판을 닫는다
         * @return 단계 · 읽기 · 커밋의 결과입니다. 이미 끝난 판이면 읽기 하나로 Ok 이고 `_bDone` 이 참이다.
         */
        [[nodiscard]] static ServiceStoreResult runPage( IServiceStoreConnection& connection, const ServiceRecordTable<ServiceBackfillRecord>& table, string_view progressKey,
                                                         uint32 version, Duration rollout, UnixMilliseconds now, int32 maxCount, IServiceBackfillStep& step,
                                                         ServiceBackfillReport& outReport );
        /** @brief 판 @p version 이 끝났는지 읽습니다. 진행의 판이 더 높아도 끝난 것이고, 진행이 없거나 깨졌으면 끝나지 않은 것이다. */
        [[nodiscard]] static ServiceStoreResult readDone( IServiceStoreConnection& connection, const ServiceRecordTable<ServiceBackfillRecord>& table, string_view progressKey,
                                                          uint32 version, bool& bOutDone );
    };

    /** @brief 백필 단계가 쪽 하나를 읽은 결과입니다. */
    struct ServiceBackfillPage
    {
        string _nextCursor{}; ///< 다음 쪽은 이 키 뒤부터 읽는다
        int32  _scannedCount{ 0 };
        bool   _bHasMore{ false }; ///< 거짓이면 이 바퀴의 끝에 닿았다
    };

    /** @brief 백필 한 쪽의 일입니다. 저장소 스레드에서 부른다. */
    class IServiceBackfillStep
    {
    public:
        virtual ~IServiceBackfillStep() = default;
        /** @brief @p cursor 뒤에서 @p maxCount 개까지 읽고, 채울 쓰기를 @p inoutTransaction 에 붙입니다. 트랜잭션에는 진행 줄 하나가 더 들어간다. */
        [[nodiscard]] virtual ServiceStoreResult runPage( IServiceStoreConnection& connection, string_view cursor, int32 maxCount, ServiceTransaction& inoutTransaction,
                                                          ServiceBackfillPage& outPage ) = 0;
    };

    /** @brief `ServiceBackfillRecord::runPage` 한 번의 결과입니다. */
    struct ServiceBackfillReport
    {
        int32 _scannedCount{ 0 };
        bool  _bRan{ false };       ///< 쪽 하나를 읽고 진행을 적었다
        bool  _bPassEnded{ false }; ///< 이 쪽에서 바퀴가 끝났다(판을 닫았거나 배포 창 때문에 처음부터 다시 돈다)
        bool  _bDone{ false };      ///< 이 판은 끝났다

        /** @brief 바퀴는 끝났는데 배포 창이 남아 판을 닫지 못했습니다. 새 바퀴는 다음 예약 회차부터 돈다(바로 이으면 창이 끝날 때까지 쉬지 않고 돈다). */
        bool isWaitingForRollout() const { return _bPassEnded && _bDone == false; }
    };
} // namespace sw
