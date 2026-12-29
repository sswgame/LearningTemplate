#include "pch.h"

#include "Core/String/Name/TagID.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Character/AI/AIPerceptionTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestAIPerception )

using namespace sw;

// AIPerceptionTest — AI 판단 간격(`ControlFrameInterval`)과 감각의 공유 질의(자극 원천이 팀 · 종류별 씬 공간 색인에 오르고 감각이 직접 묻는다)를 본다(nogpu).

namespace
{
    struct AIPerceptionTestUtil
    {
        /** @brief @p position 에 선 자극 원천 하나를 만듭니다. 팀은 기본(0)입니다 — 팀은 등록 전에 정해야 해서 붙이는 순간 등록되는 테스트는 기본 팀을 쓴다. */
        static AIStimulusSourceComponent* makeSource( GameObjectManager& manager, const char* pName, const float3& position )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
            pObject->addComponent<SceneComponent>()->setLocalPosition( position );
            return pObject->addComponent<AIStimulusSourceComponent>();
        }
    };
    using Util = AIPerceptionTestUtil;
} // namespace

/**
 * @brief [AIPerceptionTest] 간격 N 이면 조종 프레임 N 번에 한 번 차례가 오고, 그 사이 프레임 시간을 모아 낸다. 간격 1 은 매 프레임이다
 */
SW_TEST_CASE( AIPerceptionTest, ThinkIntervalRunsOncePerInterval )
{
    ControlFrameInterval schedule;
    ControlFrameContext  context;
    context._deltaTime   = GameSeconds{ 0.1f };
    int32       runCount = 0;
    GameSeconds lastDelta{};
    for ( uint32 tick = 0; tick < 9; ++tick )
    {
        context._tick = tick;
        GameSeconds delta{};
        if ( schedule.advance( context, 3, 0, delta ) )
        {
            ++runCount;
            lastDelta = delta;
        }
    }
    SW_EXPECT_EQUAL( 3, runCount );                   // 틱 0 · 3 · 6
    SW_EXPECT_NEAR( 0.3f, lastDelta.count(), 1e-5f ); // 틱 4 · 5 · 6 을 모았다
    SW_EXPECT_NEAR( 0.2f, schedule._elapsed.count(), 1e-5f );

    ControlFrameInterval everyFrame;
    int32                everyCount = 0;
    for ( uint32 tick = 0; tick < 5; ++tick )
    {
        context._tick = tick;
        GameSeconds delta{};
        everyCount += everyFrame.advance( context, 1, 7, delta ) ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 5, everyCount );
}

/**
 * @brief [AIPerceptionTest] 등록한 자극 원천이 공유 질의로 잡히고(자기 팀 · 상자 밖은 빠진다), 지운 원천은 잡히지 않는다. 씬 판 감각이 그 질의로 본다
 */
SW_TEST_CASE( AIPerceptionTest, SharedQueryFindsRegisteredSources )
{
    GameObjectManager          manager;
    AIStimulusSourceComponent* pNear = Util::makeSource( manager, "Near", float3{ 3.0f, 0.0f, 0.0f } );
    (void)Util::makeSource( manager, "Far", float3{ 50.0f, 0.0f, 0.0f } );

    vector<AIStimulus> listStimulus;
    vector<Component*> listKey;
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listStimulus.size() );
    SW_EXPECT_EQUAL( pNear->getOwner().getObjectID(), listStimulus[0].getID() );
    SW_EXPECT_NEAR( 3.0f, listStimulus[0].getPosition()._x, 1e-5f );

    AIStimulusSourceComponent::collectStimuli( manager, 0, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() ); // 자기 팀은 묻지 않는다

    AIPerception perception;
    perception.sense( manager, 1, float3{}, float3{ 1.0f, 0.0f, 0.0f }, nullptr, 0.1f );
    const AIPerceivedTarget* pTarget = AIPerceptionTestAccess::findTarget( perception, pNear->getOwner().getObjectID() );
    SW_REQUIRE_NOT_NULL( pTarget );
    SW_EXPECT_TRUE( pTarget->_bSeen != SW_FALSE );

    const uint64 nearID = pNear->getOwner().getObjectID();
    SW_REQUIRE_TRUE( pNear->getOwner().removeComponent( pNear ) );
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() );
    perception.sense( manager, 1, float3{}, float3{ 1.0f, 0.0f, 0.0f }, nullptr, 0.1f );
    pTarget = AIPerceptionTestAccess::findTarget( perception, nearID );
    SW_REQUIRE_NOT_NULL( pTarget ); // 기억은 남는다
    SW_EXPECT_TRUE( pTarget->_bSeen == SW_FALSE );
}

/**
 * @brief [AIPerceptionTest] 저장한 상태를 읽어 다시 만든 자극 원천은 읽은 팀의 층에 오른다(붙이는 순간의 기본 팀 층에 남지 않는다)
 */
SW_TEST_CASE( AIPerceptionTest, RestoredSourceUsesTheSavedTeam )
{
    GameObjectManager          manager;
    AIStimulusSourceComponent* pSource = Util::makeSource( manager, "Saved", float3{ 3.0f, 0.0f, 0.0f } );
    pSource->setTeam( 2 );
    const expected<string> state = ObjectStateSerializer::save( &pSource->getOwner(), SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Snapshot } );
    SW_REQUIRE_TRUE( state.has_value() );

    GameObjectManager restoredManager;
    GameObject*       pRestored = restoredManager.createGameObject( hashed_string( "Restored" ) );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRestored, *state, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Snapshot } ) );

    vector<AIStimulus> listStimulus;
    vector<Component*> listKey;
    AIStimulusSourceComponent::collectStimuli( restoredManager, 2, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() ); // 자기 팀이다
    AIStimulusSourceComponent::collectStimuli( restoredManager, 0, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_EQUAL( size_t{ 1 }, listStimulus.size() );
}

/** @brief [AIPerceptionTest] 열린 링크 너머의 원천은 문 너머의 겉보기 자리로 보이고, 닫힌 문 너머는 잡히지 않는다 */
SW_TEST_CASE( AIPerceptionTest, SeesSourcesThroughAnOpenLink )
{
    GameObjectManager          manager;
    AIStimulusSourceComponent* pSource = Util::makeSource( manager, "Beyond", float3{ 20.0f, 0.0f, 3.0f } );
    SceneLinkComponent*        pLink   = manager.createGameObject( hashed_string( "Door" ) )->addComponent<SceneLinkComponent>();
    GameObject*                pExit   = manager.createGameObject( hashed_string( "Exit" ) );
    pExit->addComponent<SceneComponent>()->setLocalPosition( float3{ 20.0f, 0.0f, 0.0f } );
    pLink->setDestination( pExit->getHandle() );
    const uint64 id = pSource->getOwner().getObjectID();
    const float3 eye{ 0.0f, 0.0f, 2.0f };
    const float3 forward{ 0.0f, 0.0f, -1.0f };

    AIPerception closed;
    closed.sense( manager, 1, eye, forward, nullptr, 0.1f );
    SW_EXPECT_NULL( AIPerceptionTestAccess::findTarget( closed, id ) );

    test::ReflectedFieldRead::write( *pLink, "_state", SceneLinkState::Open );
    AIPerception open;
    open.sense( manager, 1, eye, forward, nullptr, 0.1f );
    const AIPerceivedTarget* pTarget = AIPerceptionTestAccess::findTarget( open, id );
    SW_REQUIRE_NOT_NULL( pTarget );
    SW_EXPECT_TRUE( pTarget->_bSeen != SW_FALSE );
    SW_EXPECT_NEAR( -3.0f, pTarget->_lastKnownPosition._z, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, pTarget->_lastKnownPosition._x, 1.0e-3f );
}

/** @brief [AIPerceptionTest] 안개의 시야 배율(날씨 — 모래폭풍)이 씬 판 감각의 시야 거리를 줄인다 */
SW_TEST_CASE( AIPerceptionTest, FogSightScaleShortensSight )
{
    GameObjectManager          manager;
    AIStimulusSourceComponent* pSource = Util::makeSource( manager, "Near", float3{ 5.0f, 0.0f, 0.0f } );
    FogComponent*              pFog    = manager.createGameObject( hashed_string( "Fog" ) )->addComponent<FogComponent>();
    SW_REQUIRE_NOT_NULL( pFog );
    const uint64 id = pSource->getOwner().getObjectID();

    pFog->setSightScale( 0.25f ); // 시야 12 m → 3 m
    AIPerception inFog;
    inFog.sense( manager, 1, float3{}, float3{ 1.0f, 0.0f, 0.0f }, nullptr, 0.1f );
    SW_EXPECT_NULL( AIPerceptionTestAccess::findTarget( inFog, id ) );

    pFog->setSightScale( 1.0f );
    AIPerception inClearAir;
    inClearAir.sense( manager, 1, float3{}, float3{ 1.0f, 0.0f, 0.0f }, nullptr, 0.1f );
    SW_EXPECT_NOT_NULL( AIPerceptionTestAccess::findTarget( inClearAir, id ) );
}

/** @brief [AIPerceptionTest] 숨은 대상(`State.Hidden`)은 보이지 않고 소리는 들린다. 나오면 다시 보인다 */
SW_TEST_CASE( AIPerceptionTest, HiddenObjectIsHeardButNotSeen )
{
    GameObjectManager          manager;
    AIStimulusSourceComponent* pSource = Util::makeSource( manager, "Near", float3{ 3.0f, 0.0f, 0.0f } );
    GameObject&                owner   = pSource->getOwner();
    vector<AIStimulus>         listStimulus;
    vector<Component*>         listKey;
    owner.addTag( TargetFilter::getHiddenTag() );
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() );
    pSource->reportNoise( 5.0f );
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_EQUAL( size_t{ 1 }, listStimulus.size() );
    pSource->clearNoise();
    owner.removeTag( TargetFilter::getHiddenTag() );
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_EQUAL( size_t{ 1 }, listStimulus.size() );
}

/** @brief [AIPerceptionTest] 쓰러졌거나(`State.Dead`) 꺼진 대상은 보이지 않는다 — 시체 · 풀에 돌아간 몸을 쫓지 않는다 */
SW_TEST_CASE( AIPerceptionTest, DeadOrInactiveObjectIsNotSeen )
{
    GameObjectManager          manager;
    AIStimulusSourceComponent* pSource = Util::makeSource( manager, "Near", float3{ 3.0f, 0.0f, 0.0f } );
    GameObject&                owner   = pSource->getOwner();
    vector<AIStimulus>         listStimulus;
    vector<Component*>         listKey;
    owner.addTag( TargetFilter::getDeadTag() );
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() );
    owner.removeTag( TargetFilter::getDeadTag() );
    owner.setActive( false );
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() );
    owner.setActive( true );
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_EQUAL( size_t{ 1 }, listStimulus.size() );
}

/**
 * @brief [AIPerceptionTest] 월드 원점을 옮기면 안 보이게 된 대상의 마지막 자리도 같은 만큼 옮겨진다 — 수색이 옛 원점의 엉뚱한 자리로 가지 않는다
 */
SW_TEST_CASE( AIPerceptionTest, RememberedPositionFollowsTheWorldOrigin )
{
    GameObjectManager          manager;
    AIStimulusSourceComponent* pSource = Util::makeSource( manager, "Near", float3{ 3.0f, 0.0f, 4.0f } );
    const uint64               id      = pSource->getOwner().getObjectID();
    manager.setWorldOrigin( double3{ 500.0, 0.0, 0.0 } ); // 감각이 생기기 전의 이동은 기억과 상관없다

    AIPerception perception;
    perception.sense( manager, 1, float3{}, float3{ 1.0f, 0.0f, 0.0f }, nullptr, 0.1f );
    SW_REQUIRE_NOT_NULL( AIPerceptionTestAccess::findTarget( perception, id ) );
    SW_EXPECT_NEAR( 3.0f, AIPerceptionTestAccess::findTarget( perception, id )->_lastKnownPosition._x, 1e-4f );

    SW_REQUIRE_TRUE( pSource->getOwner().removeComponent( pSource ) ); // 대상이 사라졌다 — 기억만 남는다
    manager.setWorldOrigin( double3{ 1500.0, 0.0, 500.0 } );
    perception.sense( manager, 1, float3{ -1000.0f, 0.0f, -500.0f }, float3{ 1.0f, 0.0f, 0.0f }, nullptr, 0.1f );
    const AIPerceivedTarget* pTarget = AIPerceptionTestAccess::findTarget( perception, id );
    SW_REQUIRE_NOT_NULL( pTarget );
    SW_EXPECT_NEAR( -997.0f, pTarget->_lastKnownPosition._x, 1e-3f );
    SW_EXPECT_NEAR( -496.0f, pTarget->_lastKnownPosition._z, 1e-3f );
}

/**
 * @brief [AIPerceptionTest] 시야 격자는 절대 자리다 — 월드 원점을 옮긴 뒤에도 눈 · 대상(씬 자리)을 같은 칸에서 읽는다
 * @details 변이: `canSee` 가 씬 자리를 그대로 격자에 물으면 격자 밖이라 트인 곳도 막힌 것으로 읽는다.
 */
SW_TEST_CASE( AIPerceptionTest, SightGridIsAbsolute )
{
    GameObjectManager manager;
    NavGrid           grid;
    SW_REQUIRE_TRUE( grid.initialize( 8, 8, 1.0f, float3{ 500.0f, 0.0f, 0.0f } ) );
    manager.setWorldOrigin( double3{ 500.0, 0.0, 0.0 } );
    AIPerception perception;
    const float3 eye{ 0.5f, 0.0f, 0.5f };
    const float3 forward{ 1.0f, 0.0f, 0.0f };
    const float3 target{ 7.5f, 0.0f, 0.5f };
    perception.sense( manager, 1, eye, forward, &grid, 0.1f ); // 지금 월드 원점을 받는다
    SW_EXPECT_TRUE( perception.canSee( eye, forward, target, &grid, false ) );
    grid.setBlocked( 4, 0, true );
    SW_EXPECT_FALSE( perception.canSee( eye, forward, target, &grid, false ) );
}

/**
 * @brief [AIPerceptionTest] 소리는 반경만큼 색인 상자를 넓혀 시야 상자 밖에서도 들린다. 거두면 다시 들리지 않는다
 */
SW_TEST_CASE( AIPerceptionTest, NoiseWidensTheHearingEntry )
{
    GameObjectManager          manager;
    AIStimulusSourceComponent* pLoud = Util::makeSource( manager, "Loud", float3{ 15.0f, 0.0f, 0.0f } );
    vector<AIStimulus>         listStimulus;
    vector<Component*>         listKey;
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() );

    pLoud->reportNoise( 8.0f ); // 틱 밖이라 바로 고친다
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listStimulus.size() );
    SW_EXPECT_NEAR( 8.0f, listStimulus[0].getNoiseRadius(), 1e-5f );

    pLoud->reportNoise( 4.0f ); // 보통 귀의 상자(10 + 4 m)에는 들지 않는 소리(15 m) — 밝은 귀는 반경 × 배율까지 후보를 넓힌다
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() );
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 3.0f, listStimulus, listKey );
    SW_EXPECT_EQUAL( size_t{ 1 }, listStimulus.size() );

    pLoud->clearNoise();
    AIStimulusSourceComponent::collectStimuli( manager, 1, float3{}, 10.0f, 1.0f, listStimulus, listKey );
    SW_EXPECT_TRUE( listStimulus.empty() );
}

/**
 * @brief [AIPerceptionTest] 소리 자극은 시야 안이어도 보이지 않고 들리기만 한다. 보이던 대상이 시야에서 나가 소리만 내면 들리되 보이지 않는다
 */
SW_TEST_CASE( AIPerceptionTest, SoundIsHeardNotSeen )
{
    const float3 eye{};
    const float3 forward{ 1.0f, 0.0f, 0.0f };
    const float3 ahead{ 3.0f, 0.0f, 0.0f };
    AIPerception perception;
    perception.sense( eye, forward, vector<AIStimulus>{ AIStimulus::makeHearing( ahead, 7, 8.0f ) }, nullptr, 0.1f );
    const AIPerceivedTarget* pTarget = AIPerceptionTestAccess::findTarget( perception, 7 );
    SW_REQUIRE_NOT_NULL( pTarget );
    SW_EXPECT_TRUE( pTarget->_bHeard == SW_TRUE );
    SW_EXPECT_TRUE( pTarget->_bSeen == SW_FALSE );
    SW_EXPECT_NULL( perception.findNearestSeen( eye ) );

    perception.sense( eye, forward, vector<AIStimulus>{ AIStimulus::makeSight( ahead, 7 ) }, nullptr, 0.1f );
    pTarget = AIPerceptionTestAccess::findTarget( perception, 7 );
    SW_REQUIRE_NOT_NULL( pTarget );
    SW_EXPECT_TRUE( pTarget->_bSeen == SW_TRUE );
    SW_EXPECT_TRUE( pTarget->_bHeard == SW_FALSE );

    perception.sense( eye, forward, vector<AIStimulus>{ AIStimulus::makeHearing( ahead, 7, 8.0f ) }, nullptr, 0.1f );
    pTarget = AIPerceptionTestAccess::findTarget( perception, 7 );
    SW_REQUIRE_NOT_NULL( pTarget );
    SW_EXPECT_TRUE( pTarget->_bSeen == SW_FALSE );
    SW_EXPECT_TRUE( pTarget->_bHeard == SW_TRUE );
    SW_EXPECT_NEAR( 0.0f, pTarget->_age, 1.0e-6f );
}

/** @brief [AIPerceptionTest] 기억한 대상은 상태로 남는다 — 되살린 감각이 같은 자리 · 나이를 기억하고 이어서 잊는다 */
SW_TEST_CASE( AIPerceptionTest, MemorySurvivesRestore )
{
    AIPerceptionSettings settings;
    settings._memoryDuration = Duration::fromSeconds( 2 );
    AIPerception perception;
    perception.setSettings( settings );
    const float3 eye{ 0.0f, 1.6f, 0.0f };
    const float3 forward{ 0.0f, 0.0f, 1.0f };
    perception.sense( eye, forward, { AIStimulus::makeHearing( float3{ 3.0f, 0.0f, 2.0f }, 7u, 10.0f ) }, nullptr, 0.1f );
    perception.sense( eye, forward, {}, nullptr, 1.0f );
    SW_REQUIRE_EQUAL( size_t( 1 ), perception.getTargets().size() );
    Archive written;
    perception.writeState( written );

    AIPerception restored;
    restored.setSettings( settings );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    const AIPerceivedTarget* pTarget = AIPerceptionTestAccess::findTarget( restored, 7u );
    SW_REQUIRE_NOT_NULL( pTarget );
    SW_EXPECT_TRUE( ( pTarget->_lastKnownPosition == float3{ 3.0f, 0.0f, 2.0f } ) );
    SW_EXPECT_TRUE( pTarget->_age == AIPerceptionTestAccess::findTarget( perception, 7u )->_age );
    restored.sense( eye, forward, {}, nullptr, 1.5f );
    SW_EXPECT_NULL( AIPerceptionTestAccess::findTarget( restored, 7u ) );
}

/** @brief [AIPerceptionTest] 기억한 자리가 유한하지 않은 상태는 읽기가 거절한다 — 그 자리가 블랙보드를 지나 이동 목적지가 된다 */
SW_TEST_CASE( AIPerceptionTest, RestoreRefusesANonFiniteRememberedPosition )
{
    AIPerception perception;
    perception.sense( float3{}, float3{ 0.0f, 0.0f, 1.0f }, { AIStimulus::makeHearing( float3{ 3.0f, 0.0f, 2.0f }, 7u, 10.0f ) }, nullptr, 0.1f );
    Archive written;
    perception.writeState( written );
    vector<uint8>     listByte( written.getData(), written.getData() + written.getSize() );
    constexpr float32 kRememberedX = 3.0f;
    const float32     nan          = std::numeric_limits<float32>::quiet_NaN();
    uint8             arrRememberedX[sizeof( float32 )]; // 상태 바이트끼리 견준다
    Memory::copy( arrRememberedX, &kRememberedX, sizeof( arrRememberedX ) );
    size_t foundAt = listByte.size();
    for ( size_t offset = 0; offset + sizeof( float32 ) <= listByte.size(); ++offset )
    {
        if ( foundAt == listByte.size() && Memory::compare( listByte.data() + offset, arrRememberedX, sizeof( arrRememberedX ) ) == 0 )
            foundAt = offset;
    }
    SW_REQUIRE_TRUE( foundAt < listByte.size() );

    AIPerception intact;
    Archive      intactReading( listByte.data(), listByte.size() );
    SW_EXPECT_TRUE( intact.readState( intactReading ) );

    Memory::copy( listByte.data() + foundAt, &nan, sizeof( float32 ) );
    AIPerception restored;
    Archive      patchedReading( listByte.data(), listByte.size() );
    SW_EXPECT_FALSE( restored.readState( patchedReading ) );
    SW_EXPECT_NULL( AIPerceptionTestAccess::findTarget( restored, 7u ) );
}

SW_TEST_FILE_END()
