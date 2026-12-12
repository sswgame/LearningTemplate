// SceneSimulationStateTest — 형식의 `kSimulationState` 가 `carried` 인 씬 서브시스템의 상태가 키 덩이로 왕복하고, 모르는 · 빠진 · 판이 다른 덩이는 복원이 거절하는지 본다.
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/Object/GameObject/Subsystem/SubsystemSimulationChunks.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    /** @brief 값 하나를 키에 싣는 서브시스템입니다. */
    class StateProbeSubsystem : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::carried( 0 );

        uint32 _value{ 0 }; ///< 키에 싣는 값

        explicit StateProbeSubsystem( GameObjectManager& manager ) { (void)manager; }
        const utf8* getSubsystemName() const override { return "StateProbeSubsystem"; }
        void        update( GameSeconds deltaTime ) override { (void)deltaTime; }
        void        onSceneCleared() override {}

        bool writeSimulationState( vector<uint8>& outBytes ) const override
        {
            outBytes.clear();
            ByteOrderCodec::appendUint32( outBytes, _value );
            return true;
        }
        bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context ) override
        {
            (void)context;
            ByteReader   reader{ bytes.data(), bytes.size() };
            const uint32 value = reader.readUint32();
            if ( reader.isFullyRead() == false )
                return false;
            _value = value;
            return true;
        }
    };

    /** @brief 판 번호만 다른 탐침입니다(판이 다른 덩이의 거절을 본다). 형식의 선언이 판을 정하므로 판마다 형식이 하나다. */
    class StateProbeV1Subsystem final : public StateProbeSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::carried( 1 );

        using StateProbeSubsystem::StateProbeSubsystem;
    };

    /** @brief 선언은 `derived` 이고 싣는 것이 없는 서브시스템입니다(형식 검사의 짝). */
    class QuietProbeSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();

        explicit QuietProbeSubsystem( GameObjectManager& manager ) { (void)manager; }
        const utf8* getSubsystemName() const override { return "QuietProbeSubsystem"; }
        void        update( GameSeconds deltaTime ) override { (void)deltaTime; }
        void        onSceneCleared() override {}
    };

    /** @brief 선언이 없는 서브시스템입니다(등록 매크로가 거절하는 꼴). */
    class UndeclaredProbeSubsystem final : public ISceneSubsystem
    {
    public:
        explicit UndeclaredProbeSubsystem( GameObjectManager& manager ) { (void)manager; }
        const utf8* getSubsystemName() const override { return "UndeclaredProbeSubsystem"; }
        void        update( GameSeconds deltaTime ) override { (void)deltaTime; }
        void        onSceneCleared() override {}
    };

    /** @brief `derived` 를 골랐는데 재정의한 서브시스템입니다(등록 매크로가 거절하는 꼴). */
    class MismatchedProbeSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived();

        explicit MismatchedProbeSubsystem( GameObjectManager& manager ) { (void)manager; }
        const utf8* getSubsystemName() const override { return "MismatchedProbeSubsystem"; }
        void        update( GameSeconds deltaTime ) override { (void)deltaTime; }
        void        onSceneCleared() override {}
        bool        writeSimulationState( vector<uint8>& outBytes ) const override
        {
            outBytes.clear();
            return true;
        }
        bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context ) override
        {
            (void)bytes;
            (void)context;
            return true;
        }
    };

    // 등록 매크로가 거는 형식 검사: 선언이 있어야 하고, 재정의했으면 `carried`, 아니면 다른 둘만 고를 수 있다.
    static_assert( SubsystemSimulationState::isDeclaredBy<StateProbeSubsystem>(), "a subsystem overriding the simulation state hooks is detected" );
    static_assert( SubsystemSimulationState::isDeclaredBy<QuietProbeSubsystem>() == false, "a subsystem without the hooks is not detected" );
    static_assert( kSceneSubsystemSimulationStateMatches<StateProbeSubsystem> );
    static_assert( kSceneSubsystemSimulationStateMatches<StateProbeV1Subsystem> );
    static_assert( kSceneSubsystemSimulationStateMatches<QuietProbeSubsystem> );
    static_assert( kSceneSubsystemSimulationStateMatches<UndeclaredProbeSubsystem> == false, "a scene subsystem without kSimulationState is rejected" );
    static_assert( kSceneSubsystemSimulationStateMatches<MismatchedProbeSubsystem> == false, "a declaration that disagrees with the overrides is rejected" );

    /** @brief 게임 인스턴스 범위처럼 컬렉션에 넣는 서브시스템입니다. 형식의 선언(`kSimulationState`)이 `carried` 라 키에 값 하나를 싣는다. */
    class InstanceStateProbeSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::carried( 2 );

        uint32 _value{ 0 }; ///< 키에 싣는 값

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return "InstanceStateProbe"; }

        bool writeSimulationState( vector<uint8>& outBytes ) const override
        {
            outBytes.clear();
            ByteOrderCodec::appendUint32( outBytes, _value );
            return true;
        }
        bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context ) override
        {
            (void)context;
            ByteReader   reader{ bytes.data(), bytes.size() };
            const uint32 value = reader.readUint32();
            if ( reader.isFullyRead() == false )
                return false;
            _value = value;
            return true;
        }
    };

    /** @brief 쓰기는 되지만 복원은 늘 거절하는 서브시스템입니다(뒤 서브시스템이 지면 앞 것이 되돌아가는지 본다). */
    class RejectingStateProbeSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::carried( 0 );

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return "RejectingStateProbe"; }

        bool writeSimulationState( vector<uint8>& outBytes ) const override
        {
            outBytes.clear();
            return true;
        }
        bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context ) override
        {
            (void)bytes;
            (void)context;
            return false;
        }
    };

    /** @brief @p collection 의 초기화된 서브시스템을 컬렉션이 붙인 선언과 함께 늘어놓습니다(`ControlSceneRewindWorld` 가 엔진 · 게임 범위를 걷는 길). */
    vector<SubsystemSimulationEntry> collectScopeEntries( const SubsystemCollection& collection )
    {
        vector<Subsystem*> listSubsystem;
        collection.collectInitializedSubsystems( listSubsystem );
        vector<SubsystemSimulationEntry> listEntry;
        for ( Subsystem* const pSubsystem : listSubsystem )
        {
            listEntry.push_back( SubsystemSimulationEntry{ pSubsystem, pSubsystem->getSimulationState() } );
        }
        return listEntry;
    }

    /** @brief 테스트 동안만 등록 줄을 올립니다. */
    struct ScopedSubsystemRegistration
    {
        const SceneSubsystemRegistration* _pRegistration;

        explicit ScopedSubsystemRegistration( const SceneSubsystemRegistration& registration )
            : _pRegistration{ &registration }
        {
            const bool bAdded = SceneSubsystemRegistry::registerEntry( _pRegistration );
            SW_ASSERT( bAdded );
            (void)bAdded;
        }
        ~ScopedSubsystemRegistration() { SceneSubsystemRegistry::unregisterEntry( _pRegistration ); }
    };

    SceneSubsystemRegistration makeProbeLine( uint32 version )
    {
        SW_ASSERT( version <= 1 );
        const CreateSceneSubsystemFunction pCreate = version == 0 ? &createSceneSubsystem<StateProbeSubsystem> : &createSceneSubsystem<StateProbeV1Subsystem>;
        return SceneSubsystemRegistration{ "StateProbeSubsystem", pCreate, SceneFrameStep::Animation, SceneFrameAccess{}, SceneFrameStep::Count, SceneFrameAccess{} };
    }

    /** @brief 탐침이 든 매니저에서 값 @p value 를 실은 키를 뜹니다. */
    bool captureWithProbe( uint32 value, vector<uint8>& outBytes )
    {
        const SceneSubsystemRegistration  line = makeProbeLine( 0 );
        const ScopedSubsystemRegistration scope{ line };
        GameObjectManager                 manager;
        manager.getSubsystem<StateProbeSubsystem>()._value = value;
        return manager.writeSimulationState( outBytes );
    }
} // namespace

/** @brief [SceneSimulationStateTest] 등록한 덩이는 새 매니저로 왕복한다 */
SW_TEST_CASE( SceneSimulationStateTest, RegisteredChunkRoundTrips )
{
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( captureWithProbe( 0x5eedu, bytes ) );
    const SceneSubsystemRegistration    line = makeProbeLine( 0 );
    const ScopedSubsystemRegistration   scope{ line };
    GameObjectManager                   manager;
    const unordered_map<uint64, uint64> mapObjectID;
    SW_REQUIRE_TRUE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 0x5eedu, manager.getSubsystem<StateProbeSubsystem>()._value );
}

/** @brief [SceneSimulationStateTest] 이 빌드에 없는 서브시스템의 덩이는 모르는 덩이로 거절한다 */
SW_TEST_CASE( SceneSimulationStateTest, UnknownChunkIsRejected )
{
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( captureWithProbe( 7u, bytes ) );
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
    const SceneSubsystemRegistration  line = makeProbeLine( 0 );
    const ScopedSubsystemRegistration scope{ line };
    GameObjectManager                 manager;
    manager.getSubsystem<StateProbeSubsystem>()._value = 3u;
    const unordered_map<uint64, uint64> mapObjectID;
    SW_EXPECT_LOG( "SubsystemSimulationChunks.Missing" );
    SW_EXPECT_FALSE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 3u, manager.getSubsystem<StateProbeSubsystem>()._value );
}

/** @brief [SceneSimulationStateTest] 형식 선언이 `carried` 인 컬렉션 범위 서브시스템(엔진 · 게임 인스턴스 범위)의 덩이가 새 범위로 왕복한다 */
SW_TEST_CASE( SceneSimulationStateTest, ScopeCarriedChunkRoundTrips )
{
    vector<uint8> bytes;
    {
        SubsystemCollection recorded;
        recorded.emplaceSubsystem<InstanceStateProbeSubsystem>()._value = 0xbeefu;
        SW_REQUIRE_TRUE( recorded.initializeAll( SubsystemHostMask::All ) );
        SW_REQUIRE_TRUE( SubsystemSimulationChunks::write( collectScopeEntries( recorded ), bytes ) );
    }
    SubsystemCollection          restored;
    InstanceStateProbeSubsystem& probe = restored.emplaceSubsystem<InstanceStateProbeSubsystem>();
    SW_REQUIRE_TRUE( restored.initializeAll( SubsystemHostMask::All ) );
    SW_EXPECT_TRUE( probe.getSimulationState().isCarried() );
    const unordered_map<uint64, uint64> mapObjectID;
    SW_REQUIRE_TRUE( SubsystemSimulationChunks::restore( span<const uint8>{ bytes.data(), bytes.size() }, collectScopeEntries( restored ), SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 0xbeefu, probe._value );
}

/** @brief [SceneSimulationStateTest] 결함: 뒤 서브시스템이 복원을 거절해도 앞 서브시스템은 키의 상태로 바뀐 채 남았다(부분 복원). 거절하면 앞 것도 복원 전 상태다 */
SW_TEST_CASE( SceneSimulationStateTest, RefusedRestoreLeavesNoPartialState )
{
    InstanceStateProbeSubsystem      applied;
    RejectingStateProbeSubsystem     rejecting;
    vector<SubsystemSimulationEntry> listEntry;
    listEntry.push_back( SubsystemSimulationEntry{ &applied, InstanceStateProbeSubsystem::kSimulationState } );
    listEntry.push_back( SubsystemSimulationEntry{ &rejecting,RejectingStateProbeSubsystem::kSimulationState } );
    applied._value = 0xbeefu;
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( SubsystemSimulationChunks::write( listEntry, bytes ) );

    applied._value = 5u;
    const unordered_map<uint64, uint64> mapObjectID;
    SW_EXPECT_FALSE( SubsystemSimulationChunks::restore( span<const uint8>{ bytes.data(), bytes.size() }, listEntry, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 5u, applied._value );
}

/** @brief [SceneSimulationStateTest] 판 번호가 다른 덩이는 거절한다 */
SW_TEST_CASE( SceneSimulationStateTest, OtherVersionIsRejected )
{
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( captureWithProbe( 9u, bytes ) );
    const SceneSubsystemRegistration    line = makeProbeLine( 1 );
    const ScopedSubsystemRegistration   scope{ line };
    GameObjectManager                   manager;
    const unordered_map<uint64, uint64> mapObjectID;
    SW_EXPECT_LOG( "SubsystemSimulationChunks.Version" );
    SW_EXPECT_FALSE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
}
