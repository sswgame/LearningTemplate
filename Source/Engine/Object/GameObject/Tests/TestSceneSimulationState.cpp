// SceneSimulationStateTest — 등록 줄이 `carried` 를 고른 씬 서브시스템의 상태가 키 덩이로 왕복하고, 모르는 · 빠진 · 판이 다른 덩이는 복원이 거절하는지 본다.
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/Object/GameObject/Subsystem/SceneSimulationState.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

using namespace sw;

namespace
{
    /** @brief 값 하나를 키에 싣는 서브시스템입니다. */
    class StateProbeSubsystem final : public ISceneSubsystem
    {
    public:
        uint32 _value{ 0 }; ///< 키에 싣는 값

        explicit StateProbeSubsystem( GameObjectManager& manager ) { (void)manager; }
        const utf8* getSubsystemName() const override { return "StateProbeSubsystem"; }
        void        update( float32 deltaTime ) override { (void)deltaTime; }
        void        onSceneCleared() override {}

        bool writeSimulationState( vector<uint8>& outBytes ) const override
        {
            outBytes.clear();
            ByteOrderCodec::appendUint32( outBytes, _value );
            return true;
        }
        bool restoreSimulationState( span<const uint8> bytes, const SceneSimulationRestoreContext& context ) override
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

    /** @brief 싣는 것이 없는 서브시스템입니다(형식 검사의 짝). */
    class QuietProbeSubsystem final : public ISceneSubsystem
    {
    public:
        explicit QuietProbeSubsystem( GameObjectManager& manager ) { (void)manager; }
        const utf8* getSubsystemName() const override { return "QuietProbeSubsystem"; }
        void        update( float32 deltaTime ) override { (void)deltaTime; }
        void        onSceneCleared() override {}
    };

    // 등록 매크로가 거는 형식 검사: 재정의했으면 `carried`, 아니면 다른 둘만 고를 수 있다.
    static_assert( SceneSimulationState::isDeclaredBy<StateProbeSubsystem>(), "a subsystem overriding the simulation state hooks is detected" );
    static_assert( SceneSimulationState::isDeclaredBy<QuietProbeSubsystem>() == false, "a subsystem without the hooks is not detected" );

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
        return SceneSubsystemRegistration{ "StateProbeSubsystem", &createSceneSubsystem<StateProbeSubsystem>, SceneFrameStep::Animation, SceneFrameAccess{}, SceneFrameStep::Count, SceneFrameAccess{}, SceneSimulationState::carried( version ) };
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
    SW_REQUIRE_TRUE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SceneSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 0x5eedu, manager.getSubsystem<StateProbeSubsystem>()._value );
}

/** @brief [SceneSimulationStateTest] 이 빌드에 없는 서브시스템의 덩이는 모르는 덩이로 거절한다 */
SW_TEST_CASE( SceneSimulationStateTest, UnknownChunkIsRejected )
{
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( captureWithProbe( 7u, bytes ) );
    GameObjectManager                   manager; // 탐침이 없다
    const unordered_map<uint64, uint64> mapObjectID;
    SW_EXPECT_LOG( "GameObjectManager.SimulationStateUnknown" );
    SW_EXPECT_FALSE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SceneSimulationRestoreContext{ mapObjectID } ) );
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
    SW_EXPECT_LOG( "GameObjectManager.SimulationStateMissing" );
    SW_EXPECT_FALSE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SceneSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( 3u, manager.getSubsystem<StateProbeSubsystem>()._value );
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
    SW_EXPECT_LOG( "GameObjectManager.SimulationStateVersion" );
    SW_EXPECT_FALSE( manager.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SceneSimulationRestoreContext{ mapObjectID } ) );
}
