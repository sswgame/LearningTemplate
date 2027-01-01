/**
 * @file ServiceSanctionStore.h
 * @brief 계정 제재입니다. 종류(채팅 금지, 정지, 영구 정지)마다 끝 시각과 사유 코드를 계정마다 레코드 하나(`service_sanction`, 키는 계정 16 진)에 둡니다.
 * @details GM 키트(Game_Admin)가 버전 조건으로 쓰고, 계정 키트는 로그인 · 재접속에서, 채팅 키트는 말하기에서 읽는다(저장소 스레드). 지난 제재 이력은 감사 로그가 갖는다.
 *          쓰는 쪽과 읽는 쪽이 다른 키트라 기반에 둔다. 넥슨과 엔씨 GM 툴의 "계정 제재(종류, 기간, 사유)" 항목과 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Sanction/ServiceSanctionState.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 채널 운영자 지정(`channel_operator`, 키는 계정 16 진)입니다. 지정 · 해제는 Super 만(GM 키트) 하고 채널 로직이 읽습니다. */
    REFLECT()
    struct SW_GAME_API ServiceChannelOperatorRecord
    {
        REFLECT_BODY();
        static constexpr int32 kMaxChannelCount = 16; ///< 계정 하나가 맡을 수 있는 채널 수

        PROPERTY( MaxCount = kMaxChannelCount )
        vector<uint32> _listChannel{}; ///< 맡은 채널 번호

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 제재 버스(`ServiceSanctionStore::kChangedTopic`)의 본문입니다. 제재가 바뀐 계정입니다. */
    REFLECT()
    struct SW_GAME_API ServiceSanctionChanged
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 의미 버전
        PROPERTY()
        uint64 _accountID{ 0 };
    };

    /** @brief 제재 레코드 읽기 · 쓰기입니다(저장소 스레드). */
    REFLECT( DevReflect )
    struct SW_GAME_API ServiceSanctionStore
    {
        REFLECT_BODY( DevReflect );

        /**
         * @brief 제재가 바뀌었다는 서버 버스 주제입니다. GM 키트가 쓴 뒤 내고, 제재를 묵혀 보는 키트(채팅)는 그 계정의 묵힌 값을 버리고, 게임 포트(계정 키트 `gameConnect`)는 정지된 계정을 내보낸다.
         * @details 버스는 최대 한 번 배달한다. 놓치면 채팅은 캐시 시한(60 초) 안에 다시 읽고, 게임 포트는 다음 알림까지 그 연결을 둔다.
         */
        static constexpr ServerBusTopic<ServiceSanctionChanged> kChangedTopic{ "sanction.changed" };

        /** @brief 읽습니다. 레코드가 없으면 `Ok` 와 빈 상태(버전 0)입니다. */
        [[nodiscard]] static ServiceStoreResult readState( IServiceStoreConnection& connection, uint64 accountID, ServiceSanctionState& outState );
        /** @brief 지금(@p now) @p type 가 걸려 있는가입니다. */
        static bool isActive( const ServiceSanctionState& state, ServiceSanctionType type, UnixMilliseconds now );
        /** @brief 계정에 지금 @p type 가 걸려 있는지 읽어 공통 범주로 답합니다. 없으면 `kOk`, 걸려 있으면 `kForbidden`, 읽지 못하면 `kUnavailable` 입니다(읽지 못한 제재를 없음으로 보지 않는다). */
        [[nodiscard]] static uint16 validateAllowed( IServiceStoreConnection& connection, uint64 accountID, ServiceSanctionType type, UnixMilliseconds now );
        /** @brief 로그인을 막는 제재(정지 · 영구 정지, @p serverScope 의 입장 금지)가 걸려 있으면 그 끝 시각(가장 늦은 것), 아니면 기준점(0)입니다. @p serverScope 가 비면 범위 제재는 보지 않는다. */
        static UnixMilliseconds getLoginBlockedUntil( const ServiceSanctionState& state, UnixMilliseconds now, string_view serverScope = {} );
        /** @brief 지금 @p type 의 범위 제재가 @p scope 나 서버 범위 @p serverScope 에 걸려 있으면 그 끝 시각(늦은 것), 아니면 기준점(0)입니다. 빈 글은 아무것에도 맞지 않는다. */
        static UnixMilliseconds getScopedUntil( const ServiceSanctionState& state, ServiceScopedSanctionType type, string_view scope, string_view serverScope, UnixMilliseconds now );
        /** @brief 범위 제재를 @p until 까지 겁니다(@p until 이 지금보다 이르면 풉니다). 끝난 항목은 지웁니다. 새 항목을 넣을 자리가 없으면 false 이고 상태는 바뀌지 않습니다. */
        [[nodiscard]] static bool setScoped( ServiceSanctionState& inoutState, ServiceScopedSanctionType type, string_view scope, UnixMilliseconds until, UnixMilliseconds now );
        /** @brief 범위 글로 받을 수 있는가입니다(`[0-9a-z_.]`, 48 바이트 이하, 점이 하나 이상). */
        static bool isValidScope( string_view scope );

        static const ServiceRecordTable<ServiceChannelOperatorRecord>& getOperatorTable();
        /** @brief 계정의 채널 운영자 지정을 읽습니다. 레코드가 없으면 `Ok` 와 빈 목록(버전 0)입니다. */
        [[nodiscard]] static ServiceStoreResult readOperator( IServiceStoreConnection& connection, uint64 accountID, ServiceChannelOperatorRecord& outRecord, uint64& outVersion );
        /** @brief @p record 를 버전 조건으로 붙입니다. 채널이 없으면 레코드를 지웁니다. */
        static void stageOperator( ServiceTransaction& inoutTransaction, uint64 accountID, const ServiceChannelOperatorRecord& record, uint64 version );
        /** @brief 새 상태를 버전 조건(@p state 의 `_version`. 0 이면 "없어야 한다")으로 붙입니다. 모든 종류가 0 이면 레코드를 지운다. */
        static void stageWrite( ServiceTransaction& inoutTransaction, uint64 accountID, const ServiceSanctionState& state );

    private:
        FUNCTION( TestCallable )
        static const ServiceRecordTable<ServiceSanctionState>& getTable();
    };
} // namespace sw
