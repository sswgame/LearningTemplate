/**
 * @file SpawnDirector.h
 * @brief 시간에 따라 쌓이는 위협 예산으로 무엇을 언제 낼지 정하는 스폰 감독을 정의합니다.
 * @details 리썰 컴퍼니, 공포 게임의 몬스터, 배틀로얄 보급, 로그라이트 웨이브가 쓴다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Curve/FloatCurve.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ValidationContext;
    class XMLNode;

    /** @brief 낼 수 있는 것 하나입니다. */
    REFLECT()
    struct SW_GAME_API SpawnEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "tags" )
        vector<TagID> _listTag{}; ///< 비면 태그 거르기와 상관없이 늘 낸다. 태그 등록 표에 선언된 태그만 읽힌다
        PROPERTY( Min = 0.0 )
        float32 _cost{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _minTimeSeconds{}; ///< 이 시각 전에는 내지 않는다
        /** @brief `_max` 가 이 값이면 동시에 살아 있는 수에 상한이 없다. */
        static constexpr int32 kUnlimitedAlive = -1;

        PROPERTY( Min = -1 )
        int32 _max{ kUnlimitedAlive }; ///< 동시에 살아 있는 상한(`kUnlimitedAlive` 이면 없음)

        /** @brief @p listTag 가운데 하나를 가지면 true 입니다(같은 태그만, 하위 태그는 보지 않는다). */
        bool hasAnyTag( const vector<TagID>& listTag ) const;
        /** @brief 살아 있는 수 @p aliveCount 에서 하나를 더 낼 수 있는지입니다(상한이 없으면 늘 된다). */
        bool canSpawnMore( int32 aliveCount ) const { return _max == kUnlimitedAlive || aliveCount < _max; }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 스폰 감독이 언제 낼지 정하는 방식입니다.
     * @details 언리얼 Lyra 의 무기 받침대(`ALyraWeaponSpawner`, 주운 뒤 `CoolDownTime` 이 지나면 다시 낸다)는 간격 방식이고, L4D 감독 식 몬스터 · 웨이브는 예산 방식이다.
     *          둘이 표 · 가중치 고르기 · 동시 상한 · 상태 바이트를 함께 쓰므로 감독 하나가 이 값으로 고른다.
     */
    ENUM()
    enum class SpawnPacing : uint8
    {
        Budget = 0, ///< 예산을 쌓다가 골라 둔 것의 비용에 닿으면 낸다
        Interval    ///< [`minInterval`, `maxInterval`] 초마다 하나를 비용 없이 낸다
    };

    /**
     * @brief 스폰 표 루트(`<SpawnTable pacing budgetPerMinute maxBudget startBudget refund minIntervalSeconds maxIntervalSeconds maxAlive>`)의 칸입니다.
     * @details 적지 않은 칸은 이 선언의 기본값이다(`XMLFields::readProperties`). `SpawnTable` 생성자의 초기값과 같게 둔다.
     */
    REFLECT()
    struct SW_GAME_API SpawnTableRootParams
    {
        REFLECT_BODY();

        PROPERTY()
        SpawnPacing _pacing{ SpawnPacing::Budget };
        PROPERTY( Min = 0.0 )
        float32 _budgetPerMinute{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _maxBudget{ 10.0f };
        PROPERTY( Min = 0.0, Max = "_maxBudget" )
        float32 _startBudget{ 0.0f };
        PROPERTY()
        bool _bRefund{ SW_FALSE };
        PROPERTY( Min = 0.0, Units = s )
        Duration _minIntervalSeconds{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = "_minIntervalSeconds", Units = s )
        Duration _maxIntervalSeconds{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = -1 )
        int32 _maxAlive{ SpawnEntryDef::kUnlimitedAlive }; ///< 모든 항목을 합친 동시 상한(`kUnlimitedAlive` 이면 없음)
    };

    /**
     * @class SpawnTable
     * @brief 스폰 테이블(`<SpawnTable>`)을 읽습니다.
     * @code
     *     <SpawnTable budgetPerMinute="4" maxBudget="12" startBudget="0" refund="false">
     *         <Entry id="bracken" cost="3" weight="2" max="1" minTimeSeconds="60" tags="Indoor"/>
     *         <Curve time="0" scale="0.5"/><Curve time="600" scale="2"/></SpawnTable>
     *     <SpawnTable pacing="Interval" minIntervalSeconds="4" maxIntervalSeconds="8" maxAlive="2"><Entry id="spring" weight="3"/></SpawnTable>
     * @endcode
     */
    class SW_GAME_API SpawnTable : public XMLCatalog<SpawnTable>
    {
        friend class XMLCatalog<SpawnTable>;

    public:
        /** @brief 이 데이터 종류입니다(등록은 `SpawnDirector.cpp` 의 공유 캐시 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<SpawnTable>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makeDataFile( "spawntable", AssetPathRule{ {}, {}, ".spawns.xml" }, {} );
        SpawnTable();

        /** @brief @p time 의 예산 배율입니다. 곡선 점 사이는 선형으로 잇고, 끝 밖은 끝 값을 쓰며, 곡선이 없으면 1 입니다. */
        float32 computeScale( float32 time ) const
        {
            const auto scale = _curve.evaluate( time );
            return scale.has_value() ? *scale : 1.0f;
        }

        const SpawnEntryDef*          findEntry( const hashed_string& id ) const { return _catalog.find( id ); }
        [[nodiscard]] optional<int32> findEntryIndex( const hashed_string& id ) const { return _catalog.findIndex( id ); }
        const vector<SpawnEntryDef>&  getEntries() const { return _catalog.getAll(); }
        const FloatCurve&             getCurve() const { return _curve; }
        float32                       getBudgetPerMinute() const { return _budgetPerMinute; }
        float32                       getMaxBudget() const { return _maxBudget; }
        float32                       getStartBudget() const { return _startBudget; }
        bool                          isRefundOnDespawn() const { return _bRefundOnDespawn == SW_TRUE; }
        SpawnPacing                   getPacing() const { return _pacing; }
        Duration                      getMinInterval() const { return _minIntervalSeconds; }
        Duration                      getMaxInterval() const { return _maxIntervalSeconds; }
        int32                         getMaxAlive() const { return _maxAlive; }
        /** @brief 모든 항목을 합쳐 @p totalAliveCount 가 살아 있을 때 하나를 더 낼 수 있는지입니다(상한이 없으면 늘 된다). */
        bool canSpawnMore( int32 totalAliveCount ) const { return _maxAlive == SpawnEntryDef::kUnlimitedAlive || totalAliveCount < _maxAlive; }

        /**
         * @brief 코드가 항목을 더합니다. 같은 id 가 있으면 그 항목을 바꿉니다.
         * @details 감독은 `initialize` 에서 항목 수를 세므로 표를 다 채운 뒤 감독을 연다. 공유 캐시의 표는 읽기 전용이라 이것을 부르지 않는다.
         */
        [[nodiscard]] expected<int32> addEntry( const SpawnEntryDef& entry );
        /** @brief 간격 방식으로 바꿉니다. 0 <= @p minInterval <= @p maxInterval 은 부르는 쪽이 검사한다(파일은 `PROPERTY` 범위가 거절한다). */
        void setIntervalPacing( Duration minInterval, Duration maxInterval );
        /** @brief 모든 항목을 합친 동시 상한입니다(`SpawnEntryDef::kUnlimitedAlive` 이면 없음). */
        void setMaxAlive( int32 maxAlive ) { _maxAlive = maxAlive; }

    private:
        static constexpr const utf8* kXMLRootName = "SpawnTable"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadEntry( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadCurve( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<SpawnEntryDef> _catalog;
        FloatCurve                 _curve;
        float32                    _budgetPerMinute;
        float32                    _maxBudget;
        float32                    _startBudget;
        Duration                   _minIntervalSeconds;
        Duration                   _maxIntervalSeconds;
        int32                      _maxAlive;
        SpawnPacing                _pacing;
        uint8                      _bRefundOnDespawn;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<SpawnTable>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, SpawnTable );
} // namespace sw

namespace sw
{
    /** @brief 감독이 낸 이벤트입니다. */
    struct SpawnEvent
    {
        enum class Kind : uint8
        {
            Spawned = 0, ///< 게임이 `_entryID` 를 실제로 만든다. 죽으면 `_spawnID` 로 `notifyDespawned` 를 부른다
            Despawned
        };
        hashed_string _entryID{};
        float32       _time{ 0.0f };
        float32       _cost{ 0.0f }; ///< 낸 비용(Despawned 는 돌려받은 비용)
        uint32        _spawnID{ 0 };
        Kind          _kind{ Kind::Spawned };
    };
} // namespace sw

namespace sw
{
    /**
     * @class SpawnDirector
     * @brief 표의 방식(`SpawnPacing`)으로 개체를 내는 스폰 감독입니다.
     * @details 예산 방식: 예산은 `budgetPerMinute × 곡선 배율` 로 쌓이고 `maxBudget` 에서 멈춘다.
     *          다음에 낼 것을 가중치로 미리 골라 두고(비용이 상한 안인 것 중), 예산이 그 비용에 닿으면 낸다.
     *          그래서 싼 것만 계속 나와서 비싼 것이 영영 못 나오는 일이 없다.
     *          간격 방식: 첫 것은 `minInterval` 뒤에, 그다음은 [`minInterval`, `maxInterval`] 에서 굴린 간격마다 하나를 비용 없이 낸다.
     *          고를 것이 없거나 표의 동시 상한에 닿으면 간격 타이머가 멈추고, 자리가 나면 남은 시간부터 다시 흐른다.
     *          고를 수 있는 것은 최소 시각이 지났고, 항목 상한 아래이고, 태그 거르기를 지나는 것이다. 골라 둔 것이 그 조건에서 빠지면 다시 고른다.
     *          씨앗이 같고 같은 순서로 부르면 같은 것을 같은 때에 낸다. 테이블은 빌려 쓴다(표와 감독을 함께 든 쪽은 복사 · 이동 뒤 `rebindTable`).
     */
    /** @brief `SpawnDirector` 의 살아 있는 개체 하나입니다. 리플렉션 구조체 — 감독의 상태 칸(`vector`)이 원소로 싣는다. */
    REFLECT()
    struct SpawnAlive
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _spawnID{ 0 };
        PROPERTY()
        int32 _entryIndex{}; ///< 낳을 때 채운다(상태 읽기는 범위를 검사한다)
    };

    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API SpawnDirector
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kMaxSpawnsPerUpdate = 16; ///< 한 번에 내는 수 상한(긴 dt · 큰 시작 예산에서 한 프레임에 몰리지 않게)

        SpawnDirector();

        /** @brief 테이블(빌려 씀)과 씨앗을 정하고, 시계와 예산과 간격과 살아 있는 개체와 태그 거르기를 처음으로 돌립니다. */
        void initialize( const SpawnTable* pTable, uint32 seed );
        /**
         * @brief 같은 내용의 표 사본에 다시 묶습니다. 상태는 그대로입니다. 묶인 표가 없으면(열기 전) 아무것도 하지 않습니다.
         * @details 표와 감독을 한 객체에 함께 든 쪽이 복사 · 이동 생성과 대입 뒤에 부른다. 부르지 않으면 감독이 원본(사라졌을 수도 있는) 표를 읽는다.
         */
        void rebindTable( const SpawnTable& table );
        /** @brief 이 태그 중 하나를 가진 항목과 태그 없는 항목만 냅니다. 비우면 모두 냅니다. */
        void setAllowedTags( const vector<TagID>& listTag );
        /** @brief 죽은 개체의 비용을 예산으로 돌려줄지 정합니다. 테이블 기본값을 덮어씁니다. */
        void setRefundOnDespawn( bool bRefund ) { _bRefundOnDespawn = bRefund ? SW_TRUE : SW_FALSE; }
        /**
         * @brief 쌓이는 예산에 곱할 배율입니다. 기본값은 1 이며 페이싱(`AIDirector`)이 단계마다 바꿉니다.
         * @details 0 이하이면 예산이 쌓이지도 쓰이지도 않는다. 쉬는 단계에서 모아 둔 예산으로 내지 않게 하려는 것이다.
         */
        void    setBudgetScale( float32 scale ) { _budgetScale = scale; }
        float32 getBudgetScale() const { return _budgetScale; }
        /** @brief 시간을 흘리고 낼 수 있는 만큼 내며, 이번에 낸 수를 반환합니다. */
        int32 update( float32 deltaTime );
        /** @brief 게임 쪽 개체가 사라졌음을 알립니다. 모르는 id 이거나 이미 알린 id 면 false 입니다. */
        bool notifyDespawned( uint32 spawnID );
        /** @brief 쌓인 이벤트를 @p outListEvent 뒤에 붙이고 비웁니다. */
        void pollEvents( vector<SpawnEvent>& outListEvent );
        /** @brief 쌓인 알림을 꺼내 돌려줍니다. 다음 `takeEvents` 까지 유효합니다(`EventBuffer::takeAll`). */
        [[nodiscard]] const vector<SpawnEvent>& takeEvents() { return _eventBuffer.takeAll(); }
        /** @brief 쌓인 알림을 꺼내지 않고 버립니다. */
        void discardEvents() { _eventBuffer.clear(); }

        float32 getBudget() const { return _budget; }
        float32 getTime() const { return _time; }
        /** @brief 간격 방식에서 다음 것까지 남은 시간(0 이상)입니다. */
        float32 getIntervalRemaining() const { return _intervalTimer.getRemaining(); }
        int32   getAliveCount( const hashed_string& entryID ) const;
        int32   getTotalAliveCount() const { return static_cast<int32>( _listAlive.size() ); }
        /** @brief 다음에 낼 것으로 골라 둔 항목을 반환합니다. 없으면 빈 이름입니다. */
        hashed_string getPendingEntry() const;
        /** @brief 살아 있는 개체의 스폰 id 를 낸 순서로 @p outListSpawnID 에 채웁니다. */
        void collectAliveSpawnIDs( vector<uint32>& outListSpawnID ) const;
        /**
         * @brief 살아 있는 것, 항목별 수, 허용 태그, 난수, 간격 타이머, 예산, 시간, 골라 둔 것, 다음 id, 환불(리플렉션 상태 칸)을 씁니다. 표는 `initialize` 의 것이라 싣지 않으며, 읽을 때 항목 수가 지금 표와 다르면 거절합니다. 알림은 읽을 때 비웁니다(읽은 뒤 처리기).
         *        `writeState` 의 바이트를 읽어 한 번에 바꿉니다. 테이블의 항목 수 · 동시 상한과 맞지 않거나 끝까지 읽지 못하면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다(표의 항목 수 · 동시 상한, 항목별 수와 살아 있는 목록). 감독을 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;

    private:
        bool isEligible( int32 entryIndex ) const;
        void pickPending();
        /** @brief 표의 동시 상한 아래이면 낼 것을 골라 두고(골라 둔 것이 빠졌으면 다시 고른다) true, 낼 것이 없으면 false 입니다. */
        bool preparePending();
        /** @brief 골라 둔 것을 @p cost 를 치르고 냅니다(살아 있는 목록 · 항목별 수 · 알림). */
        void     spawnPending( float32 cost );
        int32    updateInterval( float32 deltaTime );
        Duration rollInterval();

    private:
        PROPERTY( RuntimeState )
        vector<SpawnAlive> _listAlive{};
        PROPERTY( RuntimeState )
        vector<int32> _listAliveCount{}; ///< 항목마다
        PROPERTY( RuntimeState )
        vector<TagID> _listAllowedTag{}; ///< 낼 항목의 태그(비면 모두). 상태는 표 철자로 싣는다(`StateIO::declaredName`)
        PROPERTY( Transient )
        NotificationBuffer<SpawnEvent> _eventBuffer;
        const SpawnTable*              _pTable;
        PROPERTY( RuntimeState )
        GameRandom _random;
        PROPERTY( RuntimeState )
        Countdown _intervalTimer{}; ///< 간격 방식에서 다음 것까지
        PROPERTY( RuntimeState )
        float32 _budget{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _budgetScale{ 1.0f };
        PROPERTY( RuntimeState )
        float32 _time{ 0.0f };
        PROPERTY( RuntimeState, Min = -1 )
        int32 _pendingIndex{ constant::invalid_index::kInt32 }; ///< -1 이면 골라 둔 것이 없다
        PROPERTY( RuntimeState )
        IDAllocator<uint32> _spawnIDAllocator{};
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRefundOnDespawn{ SW_FALSE };
    };
} // namespace sw
