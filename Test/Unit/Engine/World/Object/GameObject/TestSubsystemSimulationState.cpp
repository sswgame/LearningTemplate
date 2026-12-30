// SceneSimulationStateTest — 형식의 `kSimulationState` 가 `carried` 인 씬 서브시스템의 상태가 키 덩이로 왕복하고, 모르는 · 빠진 · 판이 다른 덩이는 복원이 거절하는지 본다.
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SubsystemSimulationChunks.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Subsystem/SubsystemSimulationStateTestAccess.h"

SW_TEST_FILE_BEGIN( TestSubsystemSimulationState )

using namespace sw;

namespace
{
    /** @brief 탐침 서브시스템(장면 · 컬렉션 범위)이 키에 싣는 값 하나의 바이트입니다. */
    struct TestValueBytes
    {
        static void write( vector<uint8>& outBytes, uint32 value )
        {
            outBytes.clear();
            ByteOrderCodec::appendUint32( outBytes, value );
        }

        /** @brief @p bytes 가 값 하나로 꼭 맞으면 @p outValue 에 싣고 true 입니다. 아니면 @p outValue 는 그대로입니다. */
        static bool read( span<const uint8> bytes, uint32& outValue )
        {
            ByteReader   reader{ bytes.data(), bytes.size() };
            const uint32 value = reader.readUint32();
            if ( reader.isFullyRead() == false )
                return false;
            outValue = value;
            return true;
        }
    };

    /** @brief 값 하나를 키에 싣는 서브시스템입니다. */
    class StateTestSubsystem : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::snapshotted( 0 );

        uint32 _value{ 0 }; ///< 키에 싣는 값

        explicit StateTestSubsystem( GameObjectManager& manager ) { (void)manager; }
        SW_SUBSYSTEM_NAME( "StateTestSubsystem", MemoryTag::Scene );
        void        onSceneCleared() override {}

        bool writeSimulationState( vector<uint8>& outBytes ) const
        {
            TestValueBytes::write( outBytes, _value );
            return true;
        }
        bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
        {
            (void)context;
            return TestValueBytes::read( bytes, _value );
        }
    };

    /** @brief 판 번호만 다른 탐침입니다(판이 다른 덩이의 거절을 본다). 형식의 선언이 판을 정하므로 판마다 형식이 하나다. */
    class StateTestV1Subsystem final : public StateTestSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::snapshotted( 1 );

        using StateTestSubsystem::StateTestSubsystem;
    };

    /** @brief 선언은 `derived` 이고 싣는 것이 없는 서브시스템입니다(형식 검사의 짝). */
    class QuietTestSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();

        explicit QuietTestSubsystem( GameObjectManager& manager ) { (void)manager; }
        const utf8* getSubsystemName() const override { return "QuietTestSubsystem"; } // 만들지 않는 형식이라 할당 용도는 적지 않는다
        void        onSceneCleared() override {}
    };

    /** @brief 선언이 없는 서브시스템입니다(등록 매크로가 거절하는 꼴). */
    class UndeclaredTestSubsystem final : public ISceneSubsystem
    {
    public:
        explicit UndeclaredTestSubsystem( GameObjectManager& manager ) { (void)manager; }
        const utf8* getSubsystemName() const override { return "UndeclaredTestSubsystem"; } // 만들지 않는 형식이라 할당 용도는 적지 않는다
        void        onSceneCleared() override {}
    };

    /** @brief `derived` 를 골랐는데 재정의한 서브시스템입니다(등록 매크로가 거절하는 꼴). */
    class MismatchedTestSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();

        explicit MismatchedTestSubsystem( GameObjectManager& manager ) { (void)manager; }
        const utf8* getSubsystemName() const override { return "MismatchedTestSubsystem"; } // 만들지 않는 형식이라 할당 용도는 적지 않는다
        void        onSceneCleared() override {}
        bool        writeSimulationState( vector<uint8>& outBytes ) const
        {
            outBytes.clear();
            return true;
        }
        bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
        {
            (void)bytes;
            (void)context;
            return true;
        }
    };

    // 등록 매크로가 거는 형식 검사: 선언이 있어야 하고, 재정의했으면 `carried`, 아니면 다른 둘만 고를 수 있다.
    static_assert( SubsystemSimulationStateTestAccess::isDeclaredBy<StateTestSubsystem>(), "a subsystem overriding the simulation state hooks is detected" );
    static_assert( SubsystemSimulationStateTestAccess::isDeclaredBy<QuietTestSubsystem>() == false, "a subsystem without the hooks is not detected" );
    static_assert( kSceneSubsystemSimulationStateMatches<StateTestSubsystem> );
    static_assert( kSceneSubsystemSimulationStateMatches<StateTestV1Subsystem> );
    static_assert( kSceneSubsystemSimulationStateMatches<QuietTestSubsystem> );
    static_assert( kSceneSubsystemSimulationStateMatches<UndeclaredTestSubsystem> == false, "a scene subsystem without kSimulationState is rejected" );
    static_assert( kSceneSubsystemSimulationStateMatches<MismatchedTestSubsystem> == false, "a declaration that disagrees with the overrides is rejected" );

    /** @brief 게임 인스턴스 범위처럼 컬렉션에 넣는 서브시스템입니다. 형식의 선언(`kSimulationState`)이 `carried` 라 키에 값 하나를 싣는다. */
    class InstanceStateTestSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::snapshotted( 2 );

        uint32 _value{ 0 }; ///< 키에 싣는 값

        SW_SUBSYSTEM_NAME( "InstanceStateTest", MemoryTag::EngineMisc );

        bool writeSimulationState( vector<uint8>& outBytes ) const
        {
            TestValueBytes::write( outBytes, _value );
            return true;
        }
        bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
        {
            (void)context;
            return TestValueBytes::read( bytes, _value );
        }
    };

    /** @brief 쓰기는 되지만 복원은 늘 거절하는 서브시스템입니다(뒤 서브시스템이 지면 앞 것이 되돌아가는지 본다). */
    class RejectingStateTestSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::snapshotted( 0 );

        SW_SUBSYSTEM_NAME( "RejectingStateTest", MemoryTag::EngineMisc );

        bool writeSimulationState( vector<uint8>& outBytes ) const
        {
            outBytes.clear();
            return true;
        }
        bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
        {
            (void)bytes;
            (void)context;
            return false;
        }
    };

    /** @brief @p collection 의 초기화된 서브시스템을 늘어놓습니다(`ControlSceneRewindTarget` 가 엔진 · 게임 범위를 걷는 길). 선언은 컬렉션이 넣을 때 붙였다. */
    vector<Subsystem*> collectScopeEntries( const SubsystemCollection& collection )
    {
        vector<Subsystem*> listSubsystem;
        collection.collectInitializedSubsystems( listSubsystem );
        return listSubsystem;
    }

    SceneSubsystemRegistration makeTestLine( uint32 version )
    {
        SW_ASSERT( version <= 1 );
        const CreateSceneSubsystemFunction pCreate = version == 0 ? &SceneSubsystemRegistration::createSubsystem<StateTestSubsystem> : &SceneSubsystemRegistration::createSubsystem<StateTestV1Subsystem>;
        return SceneSubsystemRegistration{ "StateTestSubsystem", pCreate, SceneFrameAccess{}, SceneFrameStep::Animation, nullopt, SceneFrameAccess{} };
    }

    /** @brief 탐침이 든 매니저에서 값 @p value 를 실은 키를 뜹니다. */
    bool captureWithTestSubsystem( uint32 value, vector<uint8>& outBytes )
    {
        const SceneSubsystemRegistration  line = makeTestLine( 0 );
        const Subscription scope = SceneSubsystemRegistry::subscribeEntry( &line );
        if ( scope.isActive() == false )
            return false;
        GameObjectManager                 manager;
        manager.getSubsystem<StateTestSubsystem>()._value = value;
        return manager.writeSimulationState( outBytes );
    }
} // namespace

/** @brief [SceneSimulationStateTest] 등록한 덩이는 새 매니저로 왕복한다 */
SW_TEST_CASE( SceneSimulationStateTest, RegisteredChunkRoundTrips )
{
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( captureWithTestSubsystem( 0x5eedu, bytes ) );
    const SceneSubsystemRegistration    line = makeTestLine( 0 );
    const Subscription scope = SceneSubsystemRegistry::subscribeEntry( &line );
    SW_REQUIRE_TRUE( scope.isActive() );
    GameObjectManager                   manager;
    const unordered_map<uint64, uint64> mapObjectID;
    SW_REQUIRE_TRUE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 0x5eedu, manager.getSubsystem<StateTestSubsystem>()._value );
}

/** @brief [SceneSimulationStateTest] 이 빌드에 없는 서브시스템의 덩이는 모르는 덩이로 거절한다 */
SW_TEST_CASE( SceneSimulationStateTest, UnknownChunkIsRejected )
{
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( captureWithTestSubsystem( 7u, bytes ) );
    GameObjectManager                   manager; // 탐침이 없다
    const unordered_map<uint64, uint64> mapObjectID;
    SW_EXPECT_LOG( "SubsystemSimulationChunks.Unknown" );
    SW_EXPECT_FALSE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
}

/** @brief [SceneSimulationStateTest] 싣는 서브시스템의 덩이가 키에 없으면 빠진 덩이로 거절하고, 아무것도 바꾸지 않는다 */
SW_TEST_CASE( SceneSimulationStateTest, MissingChunkIsRejected )
{
    vector<uint8> bytes;
    {
        GameObjectManager recorded; // 탐침 없이 뜬 키
        SW_REQUIRE_TRUE( recorded.writeSimulationState( bytes ) );
    }
    const SceneSubsystemRegistration  line = makeTestLine( 0 );
    const Subscription scope = SceneSubsystemRegistry::subscribeEntry( &line );
    SW_REQUIRE_TRUE( scope.isActive() );
    GameObjectManager                 manager;
    manager.getSubsystem<StateTestSubsystem>()._value = 3u;
    const unordered_map<uint64, uint64> mapObjectID;
    SW_EXPECT_LOG( "SubsystemSimulationChunks.Missing" );
    SW_EXPECT_FALSE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 3u, manager.getSubsystem<StateTestSubsystem>()._value );
}

/** @brief [SceneSimulationStateTest] 형식 선언이 `carried` 인 컬렉션 범위 서브시스템(엔진 · 게임 인스턴스 범위)의 덩이가 새 범위로 왕복한다 */
SW_TEST_CASE( SceneSimulationStateTest, ScopeCarriedChunkRoundTrips )
{
    vector<uint8> bytes;
    {
        SubsystemCollection recorded;
        recorded.emplaceSubsystem<InstanceStateTestSubsystem>()._value = 0xbeefu;
        SW_REQUIRE_TRUE( recorded.initializeAll( SubsystemHostMask::All ) );
        SW_REQUIRE_TRUE( SubsystemSimulationChunks::write( collectScopeEntries( recorded ), bytes ) );
    }
    SubsystemCollection          restored;
    InstanceStateTestSubsystem& subsystem = restored.emplaceSubsystem<InstanceStateTestSubsystem>();
    SW_REQUIRE_TRUE( restored.initializeAll( SubsystemHostMask::All ) );
    SW_EXPECT_TRUE( subsystem.getSimulationState().isCarried() );
    const unordered_map<uint64, uint64> mapObjectID;
    SW_REQUIRE_TRUE( SubsystemSimulationChunks::restore( span<const uint8>{ bytes.data(), bytes.size() }, collectScopeEntries( restored ), SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 0xbeefu, subsystem._value );
}

/** @brief [SceneSimulationStateTest] 결함: 뒤 서브시스템이 복원을 거절해도 앞 서브시스템은 키의 상태로 바뀐 채 남았다(부분 복원). 거절하면 앞 것도 복원 전 상태다 */
SW_TEST_CASE( SceneSimulationStateTest, RefusedRestoreLeavesNoPartialState )
{
    // 선언은 컬렉션이 넣을 때 형식의 `kSimulationState` 로 붙인다 — 순서를 정하려고 목록은 손으로 만든다.
    SubsystemCollection                 scope;
    InstanceStateTestSubsystem&        applied   = scope.emplaceSubsystem<InstanceStateTestSubsystem>();
    RejectingStateTestSubsystem&       rejecting = scope.emplaceSubsystem<RejectingStateTestSubsystem>();
    const vector<Subsystem*>            listSubsystem{ &applied, &rejecting };
    applied._value = 0xbeefu;
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( SubsystemSimulationChunks::write( listSubsystem, bytes ) );

    applied._value = 5u;
    const unordered_map<uint64, uint64> mapObjectID;
    SW_EXPECT_FALSE( SubsystemSimulationChunks::restore( span<const uint8>{ bytes.data(), bytes.size() }, listSubsystem, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 5u, applied._value );
}

/** @brief [SceneSimulationStateTest] 판 번호가 다른 덩이는 거절한다 */
SW_TEST_CASE( SceneSimulationStateTest, OtherVersionIsRejected )
{
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( captureWithTestSubsystem( 9u, bytes ) );
    const SceneSubsystemRegistration    line = makeTestLine( 1 );
    const Subscription scope = SceneSubsystemRegistry::subscribeEntry( &line );
    SW_REQUIRE_TRUE( scope.isActive() );
    GameObjectManager                   manager;
    const unordered_map<uint64, uint64> mapObjectID;
    SW_EXPECT_LOG( "SubsystemSimulationChunks.Version" );
    SW_EXPECT_FALSE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
}

SW_TEST_FILE_END()
