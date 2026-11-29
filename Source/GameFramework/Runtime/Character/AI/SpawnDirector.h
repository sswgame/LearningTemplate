/**
 * @file SpawnDirector.h
 * @brief 시간에 따라 쌓이는 위협 예산으로 무엇을 언제 낼지 정하는 스폰 감독을 정의합니다.
 * @details 리썰 컴퍼니, 공포 게임의 몬스터, 배틀로얄 보급, 로그라이트 웨이브가 쓴다.
 */
#pragma once
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Curve/FloatCurve.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Foundation/GameData/GameCatalog.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalog.h"
#include "GameFramework/Runtime/Foundation/Random/GameRandom.h"

namespace sw
{
    class Archive;
    class XMLNode;

    /** @brief 낼 수 있는 것 하나입니다. */
    REFLECT()
    struct SW_GF_API SpawnEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "tags" )
        vector<hashed_string> _listTag{}; ///< 비면 태그 거르기와 상관없이 늘 낸다(`tags="a,b"` 는 손으로 푼다)
        PROPERTY( Min = 0.0 )
        float32 _cost{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
        PROPERTY( Min = 0.0, Units = s )
        float32 _minTime{ 0.0f }; ///< 이 시각(초) 전에는 내지 않는다
        /** @brief `_max` 가 이 값이면 동시에 살아 있는 수에 상한이 없다. */
        static constexpr int32 kUnlimitedAlive = -1;

        PROPERTY( Min = -1 )
        int32 _max{ kUnlimitedAlive }; ///< 동시에 살아 있는 상한(`kUnlimitedAlive` 이면 없음)

        bool hasAnyTag( const vector<hashed_string>& listTag ) const;
        /** @brief 살아 있는 수 @p aliveCount 에서 하나를 더 낼 수 있는지입니다(상한이 없으면 늘 된다). */
        bool canSpawnMore( int32 aliveCount ) const { return _max == kUnlimitedAlive || aliveCount < _max; }
    };
} // namespace sw

namespace sw
{
    /** @brief 스폰 표 루트(`<SpawnTable budgetPerMinute maxBudget startBudget refund>`)의 칸입니다. 표가 지금 값으로 채운 뒤 읽는다. */
    REFLECT()
    struct SW_GF_API SpawnTableRootParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _budgetPerMinute{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _maxBudget{ 0.0f };
        PROPERTY( Min = 0.0, Max = "_maxBudget" )
        float32 _startBudget{ 0.0f };
        PROPERTY()
        bool _bRefund{ SW_FALSE };
    };

    /**
     * @class SpawnTable
     * @brief 스폰 테이블(`<SpawnTable>`)을 읽습니다.
     * @code
     *     <SpawnTable budgetPerMinute="4" maxBudget="12" startBudget="0" refund="false">
     *         <Entry id="bracken" cost="3" weight="2" max="1" minTime="60" tags="Indoor"/>
     *         <Curve time="0" scale="0.5"/><Curve time="600" scale="2"/></SpawnTable>
     * @endcode
     */
    class SW_GF_API SpawnTable : public XMLCatalog<SpawnTable>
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

    private:
        static constexpr const utf8* kXMLRootName = "SpawnTable"; ///< 루트 원소(`XMLCatalog`)
        uint32                       loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadEntry( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadCurve( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<SpawnEntryDef> _catalog;
        FloatCurve                 _curve;
        float32                    _budgetPerMinute;
        float32                    _maxBudget;
        float32                    _startBudget;
        uint8                      _bRefundOnDespawn;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<SpawnTable>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GF_API_EXTERN_TEMPLATE, SpawnTable );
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
     * @brief 예산을 쌓아 개체를 내는 스폰 감독입니다.
     * @details 예산은 `budgetPerMinute × 곡선 배율` 로 쌓이고 `maxBudget` 에서 멈춘다.
     *          다음에 낼 것을 가중치로 미리 골라 두고(비용이 상한 안인 것 중), 예산이 그 비용에 닿으면 낸다.
     *          그래서 싼 것만 계속 나와서 비싼 것이 영영 못 나오는 일이 없다.
     *          고를 수 있는 것은 최소 시각이 지났고, 동시 상한 아래이고, 태그 거르기를 지나는 것이다. 골라 둔 것이 그 조건에서 빠지면 다시 고른다.
     *          씨앗이 같고 같은 순서로 부르면 같은 것을 같은 때에 낸다. 테이블은 빌려 쓴다.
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

    REFLECT()
    class SW_GF_API SpawnDirector
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kMaxSpawnsPerUpdate = 16; ///< 한 번에 내는 수 상한(긴 dt · 큰 시작 예산에서 한 프레임에 몰리지 않게)

        SpawnDirector();

        /** @brief 테이블(빌려 씀)과 씨앗을 정하고, 시계와 예산과 살아 있는 개체와 태그 거르기를 처음으로 돌립니다. */
        void initialize( const SpawnTable* pTable, uint32 seed );
        /** @brief 이 태그 중 하나를 가진 항목과 태그 없는 항목만 냅니다. 비우면 모두 냅니다. */
        void setAllowedTags( const vector<hashed_string>& listTag );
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
        int32   getAliveCount( const hashed_string& entryID ) const;
        int32   getTotalAliveCount() const { return static_cast<int32>( _listAlive.size() ); }
        /** @brief 다음에 낼 것으로 골라 둔 항목을 반환합니다. 없으면 빈 이름입니다. */
        hashed_string getPendingEntry() const;
        /** @brief 살아 있는 개체의 스폰 id 를 낸 순서로 @p outListSpawnID 에 채웁니다. */
        void collectAliveSpawnIDs( vector<uint32>& outListSpawnID ) const;
        /**
         * @brief 살아 있는 것, 항목별 수, 허용 태그, 예산, 시간, 골라 둔 것, 다음 id, 환불(리플렉션 상태 칸)과 난수(손 본문)를 씁니다. 표는 `initialize` 의 것이라 싣지 않으며, 읽을 때 항목 수가 지금 표와 다르면 거절합니다. 알림은 읽을 때 비웁니다.
         *        `writeState` 의 바이트를 읽어 한 번에 바꿉니다. 테이블의 항목 수와 맞지 않거나 끝까지 읽지 못하면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        bool isEligible( int32 entryIndex ) const;
        void pickPending();

    private:
        PROPERTY( RuntimeState )
        vector<SpawnAlive> _listAlive;
        PROPERTY( RuntimeState )
        vector<int32> _listAliveCount; ///< 항목마다
        PROPERTY( RuntimeState )
        vector<hashed_string> _listAllowedTag;
        SW_TRANSIENT NotificationBuffer<SpawnEvent> _eventBuffer;
        const SpawnTable*                           _pTable;
        SW_CODEC_STATE GameRandom                   _random;
        PROPERTY( RuntimeState )
        float32 _budget;
        PROPERTY( RuntimeState )
        float32 _budgetScale;
        PROPERTY( RuntimeState )
        float32 _time;
        PROPERTY( RuntimeState, Min = -1 )
        int32 _pendingIndex; ///< -1 이면 골라 둔 것이 없다
        PROPERTY( RuntimeState )
        IDAllocator<uint32> _spawnIDAllocator;
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRefundOnDespawn;
    };
} // namespace sw
