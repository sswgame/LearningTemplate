/**
 * @file RemoteConfig.h
 * @brief 서버의 설정 값과 기능 플래그입니다. 저장소 테이블 `remote_config`(키별 값과 버전)가 원본입니다.
 *        서버는 주기적으로 다시 읽는다(`OnlineServerRuntime`). 클라이언트에 보이는 키(`_bClientVisible`)의 해시는 라이브 운영 응답의 캐시 열쇠에 섞인다(`getSnapshotHash`).
 * @details - 값 종류는 정수, 실수, 문자열, 플래그다. 플래그는 켬/끔(`_integer` 가 0 이 아니면 켬)과 출시 비율(0..10000 만분율)이다. 계정마다
 *            `hash( 플래그 이름, 계정 id ) % 10000 < 비율` 이라 같은 계정은 늘 같은 쪽이다.
 *          - 실험(A/B): 값 `_text` 는 `이름:비중;이름:비중` 이고 비중(만분율)의 합이 10000 이다. 쓰기 · 읽기가 규칙(`parseVariants`)을 본다.
 *          - 키는 `[0-9a-z_.]`(예: "account.minimum_build.windows", "feature.trade_enabled").
 *          - 바꾸기(`submitSet`)는 이 객체가 마지막으로 읽은 버전을 조건으로 건다. 그사이 다른 서버가 바꿨으면 Conflict 이고, 다시 읽고 다시 한다. 감사 줄과 같은 트랜잭션이다.
 *          - 요청한 작업의 `complete` 가 이 객체를 부르므로, 저장소의 완료를 모두 회수하거나 저장소를 먼저 종료한 뒤에 이 객체를 지운다. 서비스 스레드 하나가 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IServiceWriteGuard;
    struct ServiceAuditEntry;
    struct ServiceOperator;

    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 값 종류입니다. */
    ENUM()
    enum class RemoteConfigValueType : uint8
    {
        Integer = 0,
        Real,
        Text,
        Flag,
        Experiment, ///< A/B 실험이다. `_text` 가 변형과 비중이다
        Count,
    };

    /** @brief 값 하나입니다. 원격 설정 표(`remote_config`)의 레코드 형식이기도 하다. */
    REFLECT()
    struct RemoteConfigValue
    {
        REFLECT_BODY();
        static constexpr int32 kMaxTextSize       = 4096;
        static constexpr int32 kFullRolloutPoints = 10000;

        PROPERTY( MaxCount = RemoteConfigValue::kMaxTextSize )
        string _text{};
        PROPERTY()
        int64 _integer{ 0 };
        PROPERTY()
        float64 _real{ 0.0 };
        PROPERTY( Min = 0, Max = RemoteConfigValue::kFullRolloutPoints )
        int32 _rolloutBasisPoints{ kFullRolloutPoints }; ///< Flag 에서 켜진 계정 비율(만분율)
        PROPERTY()
        RemoteConfigValueType _type{ RemoteConfigValueType::Integer };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bClientVisible{ SW_FALSE };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /**
     * @class RemoteConfig
     * @brief 원격 설정의 사본 하나(서버 · 클라이언트)입니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API RemoteConfig
    {
    public:
        /** @brief 실험 변형 하나입니다. */
        struct Variant
        {
            string _name{}; ///< `[0-9a-z_]` 이다
            int32  _weightBasisPoints{ 0 };
        };

        REFLECT_BODY( DevReflect );

        RemoteConfig();
        ~RemoteConfig();

        RemoteConfig( const RemoteConfig& )            = delete;
        RemoteConfig& operator=( const RemoteConfig& ) = delete;

        /** @brief 저장소에서 다시 읽는 작업을 요청합니다. 완료되면 값과 번들 해시가 바뀝니다. 앞 다시 읽기가 아직 끝나지 않았으면 맡기지 않습니다. */
        void requestReload( ServiceStore& store );
        /**
         * @brief 운영자나 GM 이 값 하나를 바꿉니다. 버전 조건과 감사 줄을 한 트랜잭션에 넣습니다. 다른 서버는 주기적으로 다시 읽어 반영합니다.
         * @param instigator 바꾸는 사람과 그 허락 확인이다. 가드가 허락하지 않거나 없으면 쓰지 않고 감사 줄 `<동작>.denied` 를 남긴다
         * @param audit 동작 · 대상 · 전후 · 메모 · 시각이다. 행위자 칸은 @p instigator 로 덮는다
         */
        void submitSet( ServiceStore& store, const ServiceOperator& instigator, string_view key, const RemoteConfigValue& value, ServiceAuditEntry audit );

        [[nodiscard]] bool tryGetInteger( string_view key, int64& outValue ) const;
        [[nodiscard]] bool tryGetText( string_view key, string& outValue ) const;
        /**
         * @brief 클라이언트에 보이는 키(`_bClientVisible`)의 글 · 정수 값을 글로 돌려줍니다. 숨은 키 · 다른 종류 · 없는 키는 빈 값입니다.
         * @details 운영자가 쓴 이름(라이브 운영 매개변수의 '@키')으로 클라이언트에 나가는 값은 이것으로만 푼다 — 서버 전용 설정이 운영자의 다른 권한으로 새지 않고,
         *          값이 바뀌면 보이는 키의 해시(`getSnapshotHash`)도 바뀌어 클라이언트가 다시 받는다.
         */
        [[nodiscard]] optional<string> findClientVisibleText( string_view key ) const;
        /** @brief 플래그가 이 계정에 켜졌는가입니다(없거나 플래그가 아닌 키는 @p bDefault). */
        bool isFeatureEnabled( string_view flag, uint64 accountID, bool bDefault = false ) const;

        /** @brief 클라이언트에 보이는 키(`_bClientVisible`)의 키 · 값 해시입니다. 숨은 키가 바뀌어도 그대로다. */
        uint64 getSnapshotHash() const { return _snapshotHash; }

        static const ServiceRecordTable<RemoteConfigValue>& getTable(); ///< "remote_config"
        /** @brief 실험 값 `이름:비중;이름:비중` 을 읽습니다. 이름 규칙, 비중(1 이상), 합 10000, 같은 이름 두 번이 틀리면 false 입니다. */
        [[nodiscard]] static bool parseVariants( string_view text, vector<Variant>& outListVariant );
        /** @brief 계정의 출시 버킷(0..9999)입니다. `isFeatureEnabled` 가 비율과 비교합니다. */
        static int32 computeRolloutBucket( string_view flag, uint64 accountID );

    public:
        struct Entry
        {
            RemoteConfigValue _value{};
            uint64            _version{ 0 };
        };

    private:
        const Entry* findEntry( string_view key, RemoteConfigValueType type ) const;
        void         computeSnapshotHash();
        void         onReloadCompleted( ServiceStoreResult result, bool bCancelled, map<string, Entry>& inoutMapEntry );
        void         onSetCompleted( ServiceStoreResult result, const string& key, const RemoteConfigValue& value, uint64 version );
        /** @brief 테이블 전체를 읽습니다(저장소 스레드). */
        static ServiceStoreRead<map<string, Entry>> readTable( IServiceStoreConnection& connection );
        /** @brief 가드로 허락을 본 뒤 값 하나를 버전 조건 + 감사 줄로 씁니다(저장소 스레드). 값은 커밋 버전이고, 권한이 없으면 NotFound(가드의 답 그대로)다. */
        static ServiceStoreRead<uint64> writeValue( IServiceStoreConnection& connection, const IServiceWriteGuard* pGuard, const string& key, const RemoteConfigValue& value,
                                                    const ServiceAuditEntry& audit, uint64 expectedVersion );

        FUNCTION( TestCallable )
        static bool isValidKey( string_view key );

    private:
        PROPERTY( NoSave )
        map<string, Entry> _mapEntry;
        map<string, Entry> _mapSetDuringReload; ///< 다시 읽기를 맡긴 뒤 끝난 바꾸기. 늦게 끝난 다시 읽기가 이 서버의 새 값을 옛 값으로 덮지 않게 키마다 버전이 높은 쪽을 남긴다
        uint64             _snapshotHash;
        PROPERTY( NoSave )
        ServiceStoreTracker _store; ///< 저장소에 맡긴 일의 앞이다(`requestReload` · `submitSet` 이 넘긴 저장소). 테스트만 개발 구성 칸으로 읽는다
        PROPERTY( NoSave )
        ServiceStoreResult _lastReloadResult;
        PROPERTY( NoSave )
        ServiceStoreResult     _lastSetResult;
        uint8                  _bReloadInFlight : 1; ///< 맡긴 다시 읽기의 완료가 아직 오지 않았다
        [[maybe_unused]] uint8 _reserved        : 7;
    };
} // namespace sw
