// GameStateSnapshotTest — 상태 스냅샷 봉투: 왕복, 머리(SWST) · 판이 다른 버퍼, 잘린 버퍼, 실패한 읽기가 실어 둔 상태를 남기지 않고 씬을 건드리지 않는 것, 머리의 콘텐츠 구성(켠 모드) · 씬 정체(nogpu, 씬 테스트만 지역 씬 매니저).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/IContentConfiguration.h"
#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/AssetIndexTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/World/Object/Component/ScopedSceneStateRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/Serialization/HandleTargetTestComponent.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

#include <algorithm>

SW_TEST_FILE_BEGIN( TestGameStateSnapshot )

namespace
{
    /** @brief 봉투에 싣는 미니게임 바이트입니다 — 칸 바이트를 흉내 낸 셋 뒤에 넘기지 못한 결과 수 0(`MinigameStack::writeSaveState` 의 꼬리). */
    sw::vector<uint8> makeMinigameBytes()
    {
        return sw::vector<uint8>{ 7, 8, 9, 0, 0, 0, 0 };
    }

    /** @brief 씬 · 리플렉션 상태 없이 찍은 봉투입니다(커스텀 상태 없이도 지원하는 사용법). */
    sw::vector<uint8> captureEmptyEnvelope( sw::GameStateSnapshot& snapshot )
    {
        sw::vector<uint8> bytes;
        if ( snapshot.beginCapture() == false || snapshot.writeEnvelope( sw::SerializePurpose::Snapshot, nullptr, nullptr, 12.5, makeMinigameBytes(), bytes ) == false )
            bytes.clear();
        return bytes;
    }

    /** @brief 글 하나로 구성을 흉내 냅니다 — 같은 글의 세이브만 받는다(모드 키트의 판정은 TestModManifest 가 본다). */
    struct FakeContentConfiguration final : public sw::IContentConfiguration
    {
        sw::string _text;

        uint64     getContentConfigHash() const override { return _text.empty() ? 0u : 1u; }
        sw::string makeContentConfigText() const override { return _text; }
        bool       validateSaveCompatible( sw::string_view savedText ) const override
        {
            if ( savedText == _text )
                return true;
            SW_LOG_ERROR_ID( "GameStateSnapshotTest.ContentMismatch", "saved content '%#' is not '%#'", sw::string( savedText ).c_str(), _text.c_str() );
            return false;
        }
    };

    /** @brief @p manager 의 살아 있는 오브젝트 수입니다. */
    uint32 countObjects( const sw::GameObjectManager& manager )
    {
        uint32 count = 0;
        manager.forEachGameObject( sw::SceneIterationTestAccess::getKey(), [&count]( const sw::GameObject* )
        { ++count; } );
        return count;
    }

    /** @brief 지역 씬 매니저에 에셋 id @p pSceneID 의 빈 씬을 활성으로 세우고 오브젝트 하나를 둡니다. 실패하면 nullptr 입니다. */
    sw::GameObjectManager* openSceneWithOneObject( sw::SceneSubsystem& sceneManager, const utf8* pSceneID )
    {
        sw::Scene* const pScene = sceneManager.createEmptyActiveScene( pSceneID );
        if ( pScene == nullptr )
            return nullptr;
        pScene->setSourcePath( pSceneID );
        sw::GameObjectManager* const pManager = pScene->getObjectManager();
        if ( pManager == nullptr || pManager->createGameObject( sw::hashed_string( "Marker" ) ) == nullptr )
            return nullptr;
        return pManager;
    }

    /** @brief 오브젝트마다 다른 상태(주인 이름 첫 글자 한 바이트)를 싣는 `SceneComponent` 코덱의 함수들입니다 — 되돌린 상태가 제 오브젝트로 왔는지 본다. */
    struct OwnerByteState
    {
        /// 되돌릴 때마다 (받은 주인의 바이트, 되돌린 바이트) 둘을 차례로 붙인다.
        static inline sw::vector<uint8> s_listRestoredPair{};

        static uint8 makeOwnerByte( const sw::Component& component ) { return static_cast<uint8>( component.getOwner().getName().c_str()[0] ); }
        static bool  write( sw::Component& component, sw::vector<uint8>& outBytes, sw::vector<uint64>* /*pListObjectIDRecord*/ )
        {
            outBytes.assign( 1, makeOwnerByte( component ) );
            return true;
        }
        static void  restore( sw::Component& component, sw::vector<uint8>&& bytes, const sw::shared_ptr<const sw::ObjectIDRemap>& /*pRemap*/ )
        {
            s_listRestoredPair.push_back( makeOwnerByte( component ) );
            s_listRestoredPair.push_back( bytes.size() == 1 ? bytes[0] : uint8{ 0 } );
        }
        /** @brief 길이 한도를 넘어 쓰지 못한 코덱을 흉내 냅니다(`ComponentStateCodec::_pWrite` 의 false). */
        static bool writeFailing( sw::Component& /*component*/, sw::vector<uint8>& outBytes, sw::vector<uint64>* /*pListObjectIDRecord*/ )
        {
            outBytes.clear();
            return false;
        }
    };

    /** @brief 오브젝트 id 둘(주인, 씬에 없는 번호)을 상태 바이트에 싣는 `SceneComponent` 코덱의 함수들입니다. */
    struct ObjectIDState
    {
        static constexpr uint64         kUnknownID = 0x7fff0000u;
        static constexpr sw::StateFormatDesc kSection{ "OIDT" };

        static inline uint64 s_restoredOwnerID{ 0 };
        static inline uint64 s_restoredUnknownID{ 0 };

        static bool write( sw::Component& component, sw::vector<uint8>& outBytes, sw::vector<uint64>* /*pListObjectIDRecord*/ )
        {
            sw::Archive archive;
            sw::StateIO io( archive );
            uint64      ownerID   = component.getOwner().getObjectID();
            uint64      unknownID = kUnknownID;
            io.objectID( ownerID );
            io.section( kSection, [&unknownID]( sw::StateIO& body )
            { body.objectID( unknownID ); } );
            archive.writeData( outBytes );
            return archive.isOk();
        }
        static void restore( sw::Component& /*component*/, sw::vector<uint8>&& bytes, const sw::shared_ptr<const sw::ObjectIDRemap>& pRemap )
        {
            sw::Archive archive( bytes.data(), bytes.size() );
            archive.setObjectIDRemap( pRemap.get() );
            sw::StateIO io( archive );
            io.objectID( s_restoredOwnerID );
            io.section( kSection, []( sw::StateIO& body )
            { body.objectID( s_restoredUnknownID ); } );
        }
    };
} // namespace

SW_TEST_FILE_END()

namespace sw
{
    /** @brief 바이너리 · 열거 · 구조체 · 글 코덱이 하나도 없는 값 형식입니다. */
    struct SnapshotNoCodecValue
    {
        int32 _value{ 0 };
    };

    /** @brief 못 쓰는 칸을 든 컴포넌트입니다. 씬 오브젝트 쓰기 실패를 만든다. */
    REFLECT( HideInMenu )
    struct NoCodecSnapshotTestComponent : public Component
    {
        REFLECT_BODY();
        PROPERTY()
        SnapshotNoCodecValue _value;

        explicit NoCodecSnapshotTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }
    };

    /** @brief 세이브가 필드를 거르는 값 형식입니다(`SaveGame` 필드가 하나라도 있으면 세이브는 그 필드만 쓴다). */
    REFLECT()
    struct SaveFilteredSnapshotValue
    {
        REFLECT_BODY();
        PROPERTY( SaveGame )
        int32 _kept = 1;
        PROPERTY()
        int32 _dropped = 2;
    };

    /** @brief 세이브가 거르는 값을 품은 컴포넌트입니다. 갈리는 자리가 컴포넌트가 아니라 그 안의 구조체다. */
    REFLECT( HideInMenu )
    struct SaveFilteredSnapshotTestComponent : public Component
    {
        REFLECT_BODY();
        PROPERTY()
        SaveFilteredSnapshotValue _value;

        explicit SaveFilteredSnapshotTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestGameStateSnapshot )

using namespace sw;

/**
 * @brief [GameStateSnapshotTest] 같은 목적으로 쓴 봉투는 다시 읽히고, 머리가 플레이 시간을 싣는다. 저장 시각은 세이브에만 적고 스냅숏은 0 이다
 * @details 리플레이 키 · 미니게임 스냅숏은 같은 상태면 같은 바이트여야 키끼리 견줄 수 있어 벽시계를 싣지 않는다(`GameStateSnapshot::writeEnvelope`).
 */
SW_TEST_CASE( GameStateSnapshotTest, EnvelopeRoundTrips )
{
    GameStateSnapshot   snapshot;
    const vector<uint8> bytes = captureEmptyEnvelope( snapshot );
    SW_REQUIRE_TRUE( bytes.size() >= 16 ); // 머리(4 + 4 + 8) 뒤에 섹션 셋
    SW_EXPECT_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), static_cast<uint32>( bytes.size() ) ) );
    const optional<GameStateSnapshot::SaveHeader> info = GameStateSnapshot::readSaveHeader( bytes.data(), static_cast<uint32>( bytes.size() ) );
    SW_REQUIRE_TRUE( info.has_value() );
    SW_EXPECT_NEAR( 12.5, info->_playTime, 1.0e-9 );
    SW_EXPECT_TRUE( info->_savedTime == UnixMilliseconds{ 0 } );

    vector<uint8> saveBytes;
    SW_REQUIRE_TRUE( snapshot.beginCapture() );
    SW_REQUIRE_TRUE( snapshot.writeEnvelope( SerializePurpose::SaveGame, nullptr, nullptr, 12.5, makeMinigameBytes(), saveBytes ) );
    const optional<GameStateSnapshot::SaveHeader> saveInfo = GameStateSnapshot::readSaveHeader( saveBytes.data(), static_cast<uint32>( saveBytes.size() ) );
    SW_REQUIRE_TRUE( saveInfo.has_value() );
    SW_EXPECT_TRUE( saveInfo->_savedTime > UnixMilliseconds{ 0 } );
}

/**
 * @brief [GameStateSnapshotTest] 세이브 본문 하나를 칸 스택 · 월드 상태만 달리 감싼 봉투 둘은 머리의 그 칸들만 다르고 본문 바이트가 같으며, 둘 다 머리 읽기가 읽는다
 * @details 미니게임 앞의 자동 저장 · 넷 세션 앞 저장이 씬을 다시 직렬화하지 않고 본문을 다시 감싼다(`GameStateSnapshot::writeSaveBody` · `wrapSaveEnvelope`).
 *          머리 쓰기와 읽기가 같은 한 쌍(`GameStateSnapshotInternal`)이라 칸 하나를 더해도 이 테스트가 같이 본다.
 */
SW_TEST_CASE( GameStateSnapshotTest, WrappedSaveBodiesDifferOnlyInMinigameSection )
{
    GameStateSnapshot snapshot;
    SW_REQUIRE_TRUE( snapshot.beginCapture() );
    SaveBody body;
    SW_REQUIRE_TRUE( snapshot.writeSaveBody( nullptr, nullptr, body ) );
    SW_REQUIRE_FALSE( body._bytes.empty() );

    const vector<uint8> worldBytes{ uint8{ 1 }, uint8{ 2 } };
    const SaveEnvelope  emptyStack = GameStateSnapshot::wrapSaveEnvelope( 12.5, vector<uint8>{}, vector<uint8>{}, body );
    const SaveEnvelope  withStack  = GameStateSnapshot::wrapSaveEnvelope( 12.5, makeMinigameBytes(), worldBytes, body );
    SW_EXPECT_NEAR( 12.5, withStack._playTime, 1.0e-9 );
    SW_REQUIRE_TRUE( emptyStack._bytes.size() < withStack._bytes.size() );
    SW_EXPECT_TRUE( std::equal( body._bytes.begin(), body._bytes.end(), emptyStack._bytes.end() - static_cast<ptrdiff_t>( body._bytes.size() ) ) );
    SW_EXPECT_TRUE( std::equal( body._bytes.begin(), body._bytes.end(), withStack._bytes.end() - static_cast<ptrdiff_t>( body._bytes.size() ) ) );

    const optional<GameStateSnapshot::SaveHeader> before = GameStateSnapshot::readSaveHeader( emptyStack._bytes.data(), static_cast<uint32>( emptyStack._bytes.size() ) );
    const optional<GameStateSnapshot::SaveHeader> after  = GameStateSnapshot::readSaveHeader( withStack._bytes.data(), static_cast<uint32>( withStack._bytes.size() ) );
    SW_REQUIRE_TRUE( before.has_value() && after.has_value() );
    SW_EXPECT_TRUE( before->_minigameBytes.empty() );
    SW_EXPECT_TRUE( after->_minigameBytes == makeMinigameBytes() );
    SW_EXPECT_TRUE( before->_worldBytes.empty() );
    SW_EXPECT_TRUE( after->_worldBytes == worldBytes );
    SW_EXPECT_TRUE( after->_savedTime > UnixMilliseconds{ 0 } );
    SW_EXPECT_NEAR( before->_playTime, after->_playTime, 1.0e-9 );
    SW_EXPECT_TRUE( snapshot.readEnvelope( SerializePurpose::SaveGame, nullptr, nullptr, withStack._bytes.data(), static_cast<uint32>( withStack._bytes.size() ) ) );
}

/** @brief [GameStateSnapshotTest] 머리가 없거나 판이 다른 버퍼는 이유를 대며 거절한다 — 옛 형식 리더를 두지 않는다 */
SW_TEST_CASE( GameStateSnapshotTest, RejectsForeignHeaderAndOtherVersion )
{
    GameStateSnapshot   snapshot;
    const vector<uint8> bytes = captureEmptyEnvelope( snapshot );
    SW_REQUIRE_TRUE( bytes.size() >= 16 );

    vector<uint8> foreign = bytes;
    foreign[0]            = static_cast<uint8>( foreign[0] ^ 0xFFu );
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_FALSE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, foreign.data(), static_cast<uint32>( foreign.size() ) ) );

    vector<uint8> otherVersion = bytes;
    otherVersion[4]            = static_cast<uint8>( otherVersion[4] + 1u ); // 판 번호(머리 둘째 칸)의 낮은 바이트
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_FALSE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, otherVersion.data(), static_cast<uint32>( otherVersion.size() ) ) );
}

/** @brief [GameStateSnapshotTest] 봉투는 컴포넌트 상태를 코덱 하나로 싣고 돌려준다 — 스트리밍 셀 · 씬 전환과 같은 길이다 */
SW_TEST_CASE( GameStateSnapshotTest, ComponentStatesTravelThroughTheCodec )
{
    const test::ScopedSceneStateRegistration codec;
    SubsystemCollection                      scope;
    SceneSubsystem&                          sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameStateSnapshot           snapshot;
    GameObjectManager* const    pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pManager );
    SW_REQUIRE_NOT_NULL( pManager->findGameObjectByName( hashed_string( "Marker" ) )->addComponent<SceneComponent>() );
    const vector<uint8> bytes = captureEmptyEnvelope( snapshot );
    test::ScopedSceneStateRegistration::s_listRestored.clear();
    SW_EXPECT_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), static_cast<uint32>( bytes.size() ) ) );
    SW_EXPECT_TRUE( ( test::ScopedSceneStateRegistration::s_listRestored == vector<uint8>{ test::ScopedSceneStateRegistration::kStateByte } ) );
}

/**
 * @brief [GameStateSnapshotTest] 상태를 가진 오브젝트가 여럿이고 사이에 상태 없는 오브젝트가 끼어도 되돌린 상태가 제 오브젝트로 온다
 * @details 뜬 상태는 오브젝트마다 제 칸에 들고 id 차례로 찾는다(`GameStateSnapshot::findCapturedState`). 찾기가 어긋나면 다른 오브젝트의 바이트가 실린다.
 */
SW_TEST_CASE( GameStateSnapshotTest, CapturedStatesReturnToTheirOwnObjects )
{
    OwnerByteState::s_listRestoredPair.clear();
    ComponentStateCodec codec{ "SceneComponent", &SceneComponent::StaticType, &OwnerByteState::write, &OwnerByteState::restore };
    Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec ); // 코덱 뒤에 선언해 먼저 풀린다
    SW_REQUIRE_TRUE( registration.isActive() );
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameStateSnapshot           snapshot;
    GameObjectManager* const    pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" ); // "Marker" 는 상태가 없다
    SW_REQUIRE_NOT_NULL( pManager );
    const utf8* const arrStatefulName[] = { "A", "C", "D" };
    SW_REQUIRE_NOT_NULL( pManager->createGameObject( hashed_string( "A" ) )->addComponent<SceneComponent>() );
    SW_REQUIRE_NOT_NULL( pManager->createGameObject( hashed_string( "B" ) ) ); // 상태 있는 둘 사이의 상태 없는 오브젝트
    SW_REQUIRE_NOT_NULL( pManager->createGameObject( hashed_string( "C" ) )->addComponent<SceneComponent>() );
    SW_REQUIRE_NOT_NULL( pManager->createGameObject( hashed_string( "D" ) )->addComponent<SceneComponent>() );
    pManager->mergePendingAdds();
    // 맨 앞의 Marker 를 지우면 저장소가 끝의 D 를 그 칸으로 옮긴다(`GameObjectManager::processDeferredDestruction`). 순회 차례(D · A · B · C)가 id 차례와 달라야
    // 칸의 정렬이 빠졌을 때 이 케이스가 진다.
    pManager->destroyGameObject( pManager->findGameObjectByName( hashed_string( "Marker" ) ) );
    pManager->processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    vector<uint8> listVisitByte;
    pManager->forEachGameObject( SceneIterationTestAccess::getKey(), [&listVisitByte]( const GameObject* pObject )
    { listVisitByte.push_back( static_cast<uint8>( pObject->getName().c_str()[0] ) ); } );
    SW_REQUIRE_TRUE( listVisitByte.empty() == false );
    SW_REQUIRE_EQUAL( static_cast<uint8>( 'D' ), listVisitByte[0] );

    const vector<uint8> bytes = captureEmptyEnvelope( snapshot );
    SW_REQUIRE_TRUE( bytes.empty() == false );
    OwnerByteState::s_listRestoredPair.clear();
    SW_REQUIRE_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), static_cast<uint32>( bytes.size() ) ) );

    const vector<uint8>& listPair = OwnerByteState::s_listRestoredPair;
    SW_REQUIRE_EQUAL( static_cast<size_t>( SW_COUNT_OF( arrStatefulName ) * 2 ), listPair.size() );
    vector<uint8> listOwnerByte;
    for ( size_t index = 0; index < listPair.size(); index += 2 )
    {
        SW_EXPECT_EQUAL( listPair[index], listPair[index + 1] ); // 제 오브젝트의 바이트다
        listOwnerByte.push_back( listPair[index] );
    }
    for ( const utf8* const pName : arrStatefulName )
    {
        SW_EXPECT_TRUE( VectorUtil::contains( listOwnerByte, static_cast<uint8>( pName[0] ) ) );
    }
    OwnerByteState::s_listRestoredPair = vector<uint8>{};
}

/**
 * @brief [GameStateSnapshotTest] 오브젝트를 워커에 나눠 뜬 봉투는 한 스레드로 뜬 봉투와 바이트가 같고, 파생 오브젝트의 상태는 따로 뜨지 않는다
 * @details 리플레이 키는 같은 상태면 같은 바이트여야 한다. 파생 몸은 주인이 뜨므로 여기서 또 뜨면 한 컴포넌트를 두 스레드가 쓴다(`GameStateSnapshot::beginCapture`).
 */
SW_TEST_CASE( GameStateSnapshotTest, ParallelCaptureMatchesSerialBytes )
{
    const ComponentStateCodec codec{ "SceneComponent", &SceneComponent::StaticType, &OwnerByteState::write, &OwnerByteState::restore };
    const Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry( &codec );
    SW_REQUIRE_TRUE( registration.isActive() );
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pManager );
    constexpr uint32 kObjectCount = 200;
    for ( uint32 index = 0; index < kObjectCount; ++index )
    {
        utf8 arrName[constant::buffer::kMax64]{};
        formatstring( arrName, constant::buffer::kMax64, "%#_object", index );
        GameObject* const pObject = pManager->createGameObject( hashed_string( arrName ) );
        SW_REQUIRE_NOT_NULL( pObject->addComponent<SceneComponent>() );
    }
    GameObject* const pDerived = pManager->createGameObject( hashed_string( "Derived" ) );
    SW_REQUIRE_NOT_NULL( pDerived->addComponent<SceneComponent>() );
    pDerived->setTransient( true );
    pManager->mergePendingAdds();

    GameStateSnapshot   snapshot;
    const vector<uint8> parallelBytes = captureEmptyEnvelope( snapshot );
    vector<uint8>       serialBytes;
    {
        const ScopedParallelForWrapper serial{ &ParallelForTestUtil::runSerially };
        serialBytes = captureEmptyEnvelope( snapshot );
    }
    SW_REQUIRE_FALSE( parallelBytes.empty() );
    SW_EXPECT_TRUE( parallelBytes == serialBytes );

    OwnerByteState::s_listRestoredPair.clear();
    SW_REQUIRE_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, parallelBytes.data(), static_cast<uint32>( parallelBytes.size() ) ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( kObjectCount * 2 ), OwnerByteState::s_listRestoredPair.size() );
    SW_EXPECT_FALSE( VectorUtil::contains( OwnerByteState::s_listRestoredPair, static_cast<uint8>( 'D' ) ) );
    OwnerByteState::s_listRestoredPair = vector<uint8>{};
}

/**
 * @brief [GameStateSnapshotTest] 컴포넌트 상태를 한 번 떠 스냅숏 봉투와 세이브 본문을 이어 쓰면 따로 떠 쓴 것과 바이트가 같다
 * @details 미니게임이 덮는 씬은 같은 틱에 두 목적으로 찍는다(`GameInstance::captureSuspendedScene`). 첫 쓰기가 뜬 상태를 비우면 세이브 본문에서 컴포넌트 상태가 조용히 빠진다.
 */
SW_TEST_CASE( GameStateSnapshotTest, OneCaptureServesBothPurposes )
{
    const ComponentStateCodec codec{ "SceneComponent", &SceneComponent::StaticType, &OwnerByteState::write, &OwnerByteState::restore };
    const Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry( &codec );
    SW_REQUIRE_TRUE( registration.isActive() );
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pManager );
    SW_REQUIRE_NOT_NULL( pManager->createGameObject( hashed_string( "A" ) )->addComponent<SceneComponent>() );
    SW_REQUIRE_NOT_NULL( pManager->createGameObject( hashed_string( "B" ) )->addComponent<SceneComponent>() );
    pManager->mergePendingAdds();

    GameStateSnapshot   snapshot;
    const vector<uint8> separateSnapshot = captureEmptyEnvelope( snapshot );
    SaveBody            separateBody;
    SW_REQUIRE_TRUE( snapshot.beginCapture() );
    SW_REQUIRE_TRUE( snapshot.writeSaveBody( nullptr, nullptr, separateBody ) );

    const vector<uint8> sharedSnapshot = captureEmptyEnvelope( snapshot );
    SaveBody            sharedBody;
    SW_REQUIRE_TRUE( snapshot.writeSaveBody( nullptr, nullptr, sharedBody ) );
    SW_REQUIRE_FALSE( sharedSnapshot.empty() );
    SW_EXPECT_TRUE( separateSnapshot == sharedSnapshot );
    SW_EXPECT_TRUE( separateBody._bytes == sharedBody._bytes );
}

/**
 * @brief [GameStateSnapshotTest] 스냅숏 봉투가 쓴 오브젝트 바이트를 넘겨받은 세이브 본문은 따로 쓴 것과 같고, 목적에 따라 달라지는 오브젝트만 다시 직렬화한다
 * @details 달라지는 것은 비지 않은 컴포넌트 핸들과 `SaveGame` 필드를 가진 형식이다(`ObjectSaveParams::_pOutPurposeDependent`). 변이: 둘 가운데 하나라도 표시하지 않으면 스냅숏 꼴이 세이브에 실려
 *          본문이 다르고, 모두 다시 직렬화하면 두 쓰기 사이에 바꾼 값(8)이 실려 본문이 다르다.
 */
SW_TEST_CASE( GameStateSnapshotTest, SaveBodyReusesObjectsThatDoNotDependOnPurpose )
{
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pManager );
    HandleTargetTestComponent* const pPlain       = pManager->createGameObject( hashed_string( "Plain" ) )->addComponent<HandleTargetTestComponent>();
    HandleHolderTestComponent* const pHolder      = pManager->createGameObject( hashed_string( "Holder" ) )->addComponent<HandleHolderTestComponent>();
    HandleHolderTestComponent* const pEmptyHolder = pManager->createGameObject( hashed_string( "EmptyHolder" ) )->addComponent<HandleHolderTestComponent>();
    const bool                       bFiltered    = pManager->createGameObject( hashed_string( "Filtered" ) )->addComponent<SaveFilteredSnapshotTestComponent>() != nullptr;
    SW_REQUIRE_TRUE( pPlain != nullptr && pHolder != nullptr && pEmptyHolder != nullptr && bFiltered );
    pHolder->_target = TComponentHandle<HandleTargetTestComponent>{ pPlain };
    pManager->mergePendingAdds();

    GameStateSnapshot snapshot;
    SaveBody          separateBody;
    SW_REQUIRE_TRUE( snapshot.beginCapture() );
    SW_REQUIRE_TRUE( snapshot.writeSaveBody( nullptr, nullptr, separateBody ) );

    vector<GameStateSnapshot::ObjectWrite> listObject;
    vector<uint8>                          envelope;
    SW_REQUIRE_TRUE( snapshot.beginCapture() );
    SW_REQUIRE_TRUE( snapshot.writeEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, 0.0, vector<uint8>{}, envelope, &listObject ) );
    SW_REQUIRE_EQUAL( size_t{ 5 }, listObject.size() ); // Marker 와 위의 넷
    for ( const GameStateSnapshot::ObjectWrite& write : listObject )
    {
        const hashed_string name       = write._pObject->getName();
        const bool          bDependent = name == hashed_string( "Holder" ) || name == hashed_string( "Filtered" );
        SW_EXPECT_EQUAL( bDependent, write._bPurposeDependent );
    }

    pPlain->_value = 8; // 다시 직렬화했는지 드러내는 표시다. 실제 호출처는 두 쓰기 사이에 씬을 바꾸지 않는다
    SaveBody sharedBody;
    SW_REQUIRE_TRUE( snapshot.writeSaveBody( nullptr, nullptr, sharedBody, &listObject ) );
    SW_EXPECT_TRUE( separateBody._bytes == sharedBody._bytes );
}

/**
 * @brief [GameStateSnapshotTest] 읽기는 찍을 때 오브젝트 id → 지금 id 표를 내준다. 같은 프로세스는 원래 id 를 되살리고, 머리의 프로세스 토큰이 다르면(다른 실행) 새 id 를 받는다
 * @details 리플레이 키의 물리 상태는 바디를 주인 오브젝트 id 로 짝짓는다. 다른 실행에서 찍은 키를 되돌릴 때 그 짝을 이 표로 옮긴다(`ScenePhysicsSubsystem::restoreSimulationState`).
 */
SW_TEST_CASE( GameStateSnapshotTest, ReadReportsObjectIDMap )
{
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameStateSnapshot           snapshot;
    GameObjectManager* const    pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pManager );
    const uint64        savedID = pManager->findGameObjectByName( hashed_string( "Marker" ) )->getObjectID();
    const vector<uint8> bytes   = captureEmptyEnvelope( snapshot );

    unordered_map<uint64, uint64> mapObjectID;
    SW_REQUIRE_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), static_cast<uint32>( bytes.size() ), &mapObjectID ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), mapObjectID.size() );
    SW_EXPECT_EQUAL( savedID, mapObjectID[savedID] );

    vector<uint8> otherRun = bytes;
    otherRun[8]            = static_cast<uint8>( otherRun[8] ^ 0xFFu ); // 머리의 프로세스 토큰 첫 바이트(형식 머리 4 + 4 바이트 뒤)
    SW_REQUIRE_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, otherRun.data(), static_cast<uint32>( otherRun.size() ), &mapObjectID ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), mapObjectID.size() );
    const uint64 liveID = mapObjectID[savedID];
    SW_EXPECT_TRUE( liveID != savedID ); // 번호 공간은 되돌아가지 않는다(`ObjectIDAllocatorSubsystem`) — 새 id 다
    SW_EXPECT_NOT_NULL( pManager->findGameObjectByID( liveID ) );
}

/**
 * @brief [GameStateSnapshotTest] 컴포넌트 상태 바이트에 실린 오브젝트 id 는 지금 id 로 옮겨 읽는다. 다른 실행의 세이브는 짝이 없는 id 를 0 으로 버린다
 * @details 변이: 표를 넘기지 않으면 다른 실행에서 찍을 때 id 가 그대로 읽혀 블랙보드 · 박힌 탄 · 붙잡은 바디가 남의 오브젝트를 가리킨다.
 */
SW_TEST_CASE( GameStateSnapshotTest, ComponentStateObjectIDsFollowTheNewIDs )
{
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    const ComponentStateCodec   codec{ "SceneComponent", &SceneComponent::StaticType, &ObjectIDState::write, &ObjectIDState::restore };
    const Subscription          registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec );
    SW_REQUIRE_TRUE( registration.isActive() );
    GameStateSnapshot        snapshot;
    GameObjectManager* const pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pManager );
    GameObject* const pMarker = pManager->findGameObjectByName( hashed_string( "Marker" ) );
    SW_REQUIRE_NOT_NULL( pMarker );
    SW_REQUIRE_NOT_NULL( pMarker->addComponent<SceneComponent>() );
    pManager->mergePendingAdds();
    const uint64        savedID = pMarker->getObjectID();
    const vector<uint8> bytes   = captureEmptyEnvelope( snapshot );

    SW_REQUIRE_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), static_cast<uint32>( bytes.size() ) ) );
    SW_EXPECT_EQUAL( savedID, ObjectIDState::s_restoredOwnerID );
    SW_EXPECT_EQUAL( ObjectIDState::kUnknownID, ObjectIDState::s_restoredUnknownID );

    vector<uint8> otherRun = bytes;
    otherRun[8]            = static_cast<uint8>( otherRun[8] ^ 0xFFu ); // 머리의 프로세스 토큰 첫 바이트(`ReadReportsObjectIDMap`)
    unordered_map<uint64, uint64> mapObjectID;
    SW_REQUIRE_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, otherRun.data(), static_cast<uint32>( otherRun.size() ), &mapObjectID ) );
    SW_EXPECT_TRUE( mapObjectID[savedID] != savedID );
    SW_EXPECT_EQUAL( mapObjectID[savedID], ObjectIDState::s_restoredOwnerID );
    SW_EXPECT_EQUAL( uint64{ 0 }, ObjectIDState::s_restoredUnknownID );
}

/** @brief [GameStateSnapshotTest] 잘린 버퍼는 어디서 잘렸든 거절한다 */
SW_TEST_CASE( GameStateSnapshotTest, RejectsTruncatedBuffers )
{
    GameStateSnapshot   snapshot;
    const vector<uint8> bytes = captureEmptyEnvelope( snapshot );
    SW_REQUIRE_TRUE( bytes.size() >= 16 );
    SW_EXPECT_FALSE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, nullptr, 0 ) );
    SW_EXPECT_FALSE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), 8 ) ); // 머리만 반
    for ( uint32 size = 16; size < static_cast<uint32>( bytes.size() ); ++size )
    {
        SW_EXPECT_FALSE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), size ) );
    }
}

/**
 * @brief [GameStateSnapshotTest] 봉투 머리는 이 세이브를 만든 콘텐츠 구성(켠 모드)을 싣고, 읽을 때 구성이 맞지 않으면 씬을 건드리기 전에 거절한다
 * @details 구성이 없는 실행은 모드를 켠 세이브를 받지 않는다(없는 에셋을 가리킨다). 모드 없는 세이브는 구성이 있는 실행에서도 구성의 판정을 지난다.
 */
SW_TEST_CASE( GameStateSnapshotTest, HeaderCarriesTheContentConfiguration )
{
    FakeContentConfiguration modded;
    modded._text = "lantern@1.0.0#000000000000abcd";
    SubsystemCollection moddedScope;
    SW_REQUIRE_TRUE( moddedScope.registerBorrowed<IContentConfiguration>( &modded ) );
    GameStateSnapshot snapshot;
    vector<uint8>     moddedSave;
    {
        const game::ScopedGameScope scoped{ moddedScope };
        moddedSave = captureEmptyEnvelope( snapshot );
        SW_REQUIRE_TRUE( moddedSave.empty() == false );
        SW_EXPECT_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, moddedSave.data(), static_cast<uint32>( moddedSave.size() ) ) ); // 같은 구성
    }

    FakeContentConfiguration other;
    other._text = "lantern@2.0.0#000000000000abcd";
    SubsystemCollection otherScope;
    SW_REQUIRE_TRUE( otherScope.registerBorrowed<IContentConfiguration>( &other ) );
    {
        const game::ScopedGameScope scoped{ otherScope };
        SW_EXPECT_LOG( "GameStateSnapshotTest.ContentMismatch" );
        SW_EXPECT_FALSE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, moddedSave.data(), static_cast<uint32>( moddedSave.size() ) ) );
    }

    SubsystemCollection plainScope; // 구성 없음 — 모드를 켠 세이브를 받지 않는다
    {
        const game::ScopedGameScope scoped{ plainScope };
        SW_EXPECT_LOG( "GameStateSnapshot.SaveNeedsContent" );
        SW_EXPECT_FALSE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, moddedSave.data(), static_cast<uint32>( moddedSave.size() ) ) );
    }
}

/**
 * @brief [GameStateSnapshotTest] 봉투 머리는 찍은 씬의 에셋 id 를 싣고, 다른 씬 위에서 읽으면 그 씬을 비우지 않고 거절한다 — 같은 씬이면 지금처럼 복원한다
 * @details 언리얼 게임은 세이브의 맵을 연 뒤 적용한다. 씬 전환 뒤 적용 흐름이 들어오기 전까지 다른 씬의 세이브는 섞지 않고 거절한다.
 */
SW_TEST_CASE( GameStateSnapshotTest, RestoreInAnotherSceneDoesNotMix )
{
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameStateSnapshot           snapshot;

    // 같은 씬: 찍은 씬 위에서 읽으면 복원한다.
    GameObjectManager* pSceneA = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pSceneA );
    const vector<uint8> saveA = captureEmptyEnvelope( snapshot );
    SW_REQUIRE_TRUE( saveA.empty() == false );
    SW_EXPECT_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, saveA.data(), static_cast<uint32>( saveA.size() ) ) );
    SW_EXPECT_EQUAL( 1u, countObjects( *pSceneA ) );

    // 다른 씬: 씬 A 의 세이브를 씬 B 에서 읽으면 거절하고 B 의 오브젝트는 그대로다.
    GameObjectManager* pSceneB = openSceneWithOneObject( sceneManager, "scenes/b.scene" );
    SW_REQUIRE_NOT_NULL( pSceneB );
    SW_EXPECT_LOG( "GameStateSnapshot.SceneMismatch" );
    SW_EXPECT_FALSE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, saveA.data(), static_cast<uint32>( saveA.size() ) ) );
    SW_EXPECT_EQUAL( 1u, countObjects( *pSceneB ) );
    SW_EXPECT_NOT_NULL( pSceneB->findGameObjectByName( hashed_string( "Marker" ) ) );
}

/**
 * @brief [GameStateSnapshotTest] 머리만 읽기(`readSaveHeader`)는 찍은 씬의 에셋 id 를 돌려주고 활성 씬을 건드리지 않는다 — 머리가 틀리거나 잘린 버퍼는 없음이다(감사 G-7)
 * @details 슬롯 불러오기는 이 값으로 그 씬을 먼저 연 뒤 적용한다(언리얼 게임이 세이브의 맵으로 `OpenLevel` 한 뒤 적용하는 것과 같다).
 */
SW_TEST_CASE( GameStateSnapshotTest, ReadSaveInfoPeeksTheHeaderOnly )
{
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameStateSnapshot           snapshot;

    SW_REQUIRE_NOT_NULL( openSceneWithOneObject( sceneManager, "scenes/a.scene" ) );
    const vector<uint8> saveA = captureEmptyEnvelope( snapshot );
    SW_REQUIRE_TRUE( saveA.empty() == false );

    // 다른 씬 위에서 머리만 읽는다 — 값은 찍은 씬이고 지금 씬의 오브젝트는 그대로다.
    GameObjectManager* pSceneB = openSceneWithOneObject( sceneManager, "scenes/b.scene" );
    SW_REQUIRE_NOT_NULL( pSceneB );
    const optional<GameStateSnapshot::SaveHeader> info = GameStateSnapshot::readSaveHeader( saveA.data(), static_cast<uint32>( saveA.size() ) );
    SW_REQUIRE_TRUE( info.has_value() );
    SW_EXPECT_TRUE( info->_sceneID == "scenes/a.scene" );
    SW_EXPECT_TRUE( info->_minigameBytes == makeMinigameBytes() ); // 찍은 미니게임 칸 스택도 머리에서 읽는다
    SW_EXPECT_EQUAL( 1u, countObjects( *pSceneB ) );

    // 머리가 없는 버퍼 · 머리 앞에서 잘린 버퍼는 없음이다.
    vector<uint8> foreign = saveA;
    foreign[0]            = static_cast<uint8>( foreign[0] ^ 0xFFu );
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_FALSE( GameStateSnapshot::readSaveHeader( foreign.data(), static_cast<uint32>( foreign.size() ) ).has_value() );
    SW_EXPECT_FALSE( GameStateSnapshot::readSaveHeader( nullptr, 0 ).has_value() );
    SW_EXPECT_FALSE( GameStateSnapshot::readSaveHeader( saveA.data(), 18 ).has_value() ); // 씬 정체 글의 길이 칸에서 잘렸다
}

/**
 * @brief [GameStateSnapshotTest] 진 복원은 씬을 건드리지 않는다 — 끝이 잘린 봉투는 씬 섹션이 온전해도 활성 씬을 비우기 전에 거절된다(감사 P0-6)
 * @details 예전에는 씬 오브젝트를 먼저 풀고(활성 씬을 비우고) 뒤 섹션을 읽다 졌다. 지금은 섹션을 모두 읽고 분리된 매니저 · 사본에 풀어 본 뒤에만 교체한다.
 */
SW_TEST_CASE( GameStateSnapshotTest, FailedRestoreKeepsScene )
{
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameStateSnapshot           snapshot;

    GameObjectManager* pScene = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    const vector<uint8> save = captureEmptyEnvelope( snapshot );
    SW_REQUIRE_TRUE( save.size() > 16 );
    SW_REQUIRE_NOT_NULL( pScene->createGameObject( hashed_string( "AfterSave" ) ) ); // 찍은 뒤에 선 오브젝트 — 복원이 씬을 갈았다면 사라진다

    // 마지막 섹션(씬 몫)의 끝이 잘린 봉투 — 앞의 씬 섹션은 온전하다.
    const expected<GameStateSnapshot::SaveHeader, SnapshotRestoreFailure> result =
        snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, save.data(), static_cast<uint32>( save.size() - 1 ) );
    SW_REQUIRE_TRUE( result.has_value() == false );
    SW_EXPECT_TRUE( result.error() == SnapshotRestoreFailure::Rejected );
    SW_EXPECT_EQUAL( 2u, countObjects( *pScene ) );
    SW_EXPECT_NOT_NULL( pScene->findGameObjectByName( hashed_string( "Marker" ) ) );
    SW_EXPECT_NOT_NULL( pScene->findGameObjectByName( hashed_string( "AfterSave" ) ) );

    // 온전한 봉투는 지금처럼 교체한다 — 찍은 뒤에 선 오브젝트가 사라진다.
    SW_EXPECT_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, save.data(), static_cast<uint32>( save.size() ) ) );
    SW_EXPECT_EQUAL( 1u, countObjects( *pScene ) );
    SW_EXPECT_NULL( pScene->findGameObjectByName( hashed_string( "AfterSave" ) ) );
}

/**
 * @brief [GameStateSnapshotTest] 여러 번에 나눠 되살린 씬은 한 번에 되살린 씬과 같다 — 다시 찍은 바이트와 컴포넌트 상태를 돌려준 차례가 같다
 * @details 이미 닳은 예산으로 불러 부를 때마다 나눌 수 있는 가장 작은 일만 한다. 자식을 부모보다 먼저 만들어 부착이 오브젝트를 다 읽은 뒤에 이어지는 것까지 본다.
 */
SW_TEST_CASE( GameStateSnapshotTest, SlicedRestoreMatchesAFullRestore )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    OwnerByteState::s_listRestoredPair.clear();
    ComponentStateCodec codec{ "SceneComponent", &SceneComponent::StaticType, &OwnerByteState::write, &OwnerByteState::restore };
    const Subscription  registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry( &codec ); // 코덱 뒤에 선언해 먼저 풀린다
    SW_REQUIRE_TRUE( registration.isActive() );
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameStateSnapshot           snapshot;
    GameObjectManager* const    pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pManager );
    SceneComponent* const pChild  = pManager->createGameObject( hashed_string( "Child" ) )->addComponent<SceneComponent>();
    SceneComponent* const pParent = pManager->createGameObject( hashed_string( "Parent" ) )->addComponent<SceneComponent>();
    pParent->setLocalPosition( float3{ 1.0f, 2.0f, 3.0f } );
    pChild->setLocalPosition( float3{ 4.0f, 0.0f, 0.0f } );
    SW_REQUIRE_TRUE( pChild->attachToComponent( pParent ) );
    pManager->mergePendingAdds();
    sceneManager.setScenePlaying( true );
    const vector<uint8> bytes = captureEmptyEnvelope( snapshot );
    SW_REQUIRE_FALSE( bytes.empty() );
    const uint32 size = static_cast<uint32>( bytes.size() );

    OwnerByteState::s_listRestoredPair.clear();
    SW_REQUIRE_TRUE( snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), size ).has_value() );
    const vector<uint8> fullPair  = OwnerByteState::s_listRestoredPair;
    const vector<uint8> fullBytes = captureEmptyEnvelope( snapshot );
    SW_EXPECT_EQUAL( size_t{ 4 }, fullPair.size() ); // 상태를 가진 둘(자식 · 부모)
    SW_REQUIRE_FALSE( fullBytes.empty() );

    SW_REQUIRE_NOT_NULL( pManager->createGameObject( hashed_string( "AfterSave" ) ) ); // 찍은 뒤에 선 오브젝트 — 나눠 되살려도 사라진다
    OwnerByteState::s_listRestoredPair.clear();
    ManualClock clock{ MonotonicMilliseconds{ 0 } };
    snapshot.beginRestore( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), size );
    uint32 callCount = 0;
    while ( snapshot.findRestorePurpose().has_value() )
    {
        FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( 1, clock );
        budget.start();
        clock.advance( Duration::fromMilliseconds( 1 ) );
        const expected<bool, SnapshotRestoreFailure> advanced = snapshot.advanceRestore( budget );
        SW_REQUIRE_TRUE( advanced.has_value() );
        SW_EXPECT_TRUE( *advanced != snapshot.findRestorePurpose().has_value() ); // 다 했으면 읽기를 놓는다
        ++callCount;
        SW_REQUIRE_TRUE( callCount < 1000 ); // 나아가지 않는 결함이 테스트를 매달지 않게 한다
    }
    SW_EXPECT_TRUE( callCount > countObjects( *pManager ) ); // 오브젝트마다 끊긴다
    SW_EXPECT_NULL( pManager->findGameObjectByName( hashed_string( "AfterSave" ) ) );
    SW_EXPECT_TRUE( OwnerByteState::s_listRestoredPair == fullPair );
    SW_EXPECT_TRUE( captureEmptyEnvelope( snapshot ) == fullBytes );
    sceneManager.setScenePlaying( false );
    OwnerByteState::s_listRestoredPair = vector<uint8>{};
}

/** @brief [GameStateSnapshotTest] 나눠 하는 복원도 깨진 봉투는 씬을 건드리지 않고 거절하고, 도는 동안 활성 씬이 바뀌면 남은 읽기를 버린다(새 씬에 섞지 않는다) */
SW_TEST_CASE( GameStateSnapshotTest, SlicedRestoreRejectsAndForgets )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    SubsystemCollection                      scope;
    SceneSubsystem&                          sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameStateSnapshot           snapshot;
    GameObjectManager*          pScene = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    const vector<uint8> bytes = captureEmptyEnvelope( snapshot );
    SW_REQUIRE_TRUE( bytes.size() > 16 );

    // 끝이 잘린 봉투.
    snapshot.beginRestore( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), static_cast<uint32>( bytes.size() - 1 ) );
    SW_REQUIRE_TRUE( snapshot.findRestorePurpose().has_value() );
    const expected<bool, SnapshotRestoreFailure> rejected = snapshot.advanceRestore( FrameTimeBudget{} );
    SW_REQUIRE_FALSE( rejected.has_value() );
    SW_EXPECT_TRUE( rejected.error() == SnapshotRestoreFailure::Rejected );
    SW_EXPECT_FALSE( snapshot.findRestorePurpose().has_value() );
    SW_EXPECT_NOT_NULL( pScene->findGameObjectByName( hashed_string( "Marker" ) ) );

    // 도는 동안 같은 경로의 씬이 다시 섰다 — 경로가 같아도 다른 씬이다.
    ManualClock     clock{ MonotonicMilliseconds{ 0 } };
    FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( 1, clock );
    budget.start();
    clock.advance( Duration::fromMilliseconds( 1 ) );
    snapshot.beginRestore( SerializePurpose::Snapshot, nullptr, nullptr, bytes.data(), static_cast<uint32>( bytes.size() ) );
    const expected<bool, SnapshotRestoreFailure> advanced = snapshot.advanceRestore( budget );
    SW_REQUIRE_TRUE( advanced.has_value() );
    SW_EXPECT_FALSE( *advanced );
    pScene = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    SW_EXPECT_FALSE( snapshot.findRestorePurpose().has_value() );
    SW_EXPECT_EQUAL( 1u, countObjects( *pScene ) );
}

/**
 * @brief [GameStateSnapshotTest] 세이브는 찍은 씬을 GUID 로 적는다 — 저장한 뒤 씬을 옮겨도 지금 경로로 풀리고, 색인에서 사라진 씬의 세이브는 까닭을 대며 거절한다
 */
SW_TEST_CASE( GameStateSnapshotTest, SavedSceneFollowsTheAssetWhenItMoves )
{
    const AssetGUID guid    = *AssetGUID::tryParse( "0000000000000000000000000005ce4e" );
    const auto      makeOne = [&guid]( const utf8* pAssetID )
    { return std::move( *AssetIndex::merge( vector<AssetIndexLayer>{
          AssetIndexLayer{ "one", { AssetIndexEntry{ guid, pAssetID } } }
 } ) ); };
    const test::ScopedAssetIndex index{ makeOne( "scenes/a.scene.xml" ) };

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    vector<uint8> bytes;
    {
        const game::ScopedGameScope scoped{ scope };
        SW_REQUIRE_NOT_NULL( openSceneWithOneObject( sceneManager, "scenes/a.scene.xml" ) );
        GameStateSnapshot snapshot;
        bytes = captureEmptyEnvelope( snapshot );
        SW_REQUIRE_TRUE( bytes.empty() == false );
    }
    (void)AssetIndexTestAccess::install( makeOne( "scenes/moved/b.scene.xml" ) );
    const optional<GameStateSnapshot::SaveHeader> moved = GameStateSnapshot::readSaveHeader( bytes.data(), static_cast<uint32>( bytes.size() ) );
    (void)AssetIndexTestAccess::install( AssetIndex{} );
    SW_EXPECT_LOG( "GameStateSnapshot.SceneNotInIndex" );
    const optional<GameStateSnapshot::SaveHeader> gone = GameStateSnapshot::readSaveHeader( bytes.data(), static_cast<uint32>( bytes.size() ) );
    SW_REQUIRE_TRUE( moved.has_value() );
    SW_EXPECT_EQUAL( string( "scenes/moved/b.scene.xml" ), moved->_sceneID );
    SW_EXPECT_FALSE( gone.has_value() );
}

/**
 * @brief [GameStateSnapshotTest] 씬 오브젝트 하나라도 바이너리로 못 쓰면 봉투를 내지 않는다(`GameObjectWrite::ObjectFailed`)
 * @details 빈 씬 섹션으로 성공하면 불러올 때 씬이 통째로 빈다. 코덱이 없는 값 형식의 칸을 든 컴포넌트로 실패를 만든다.
 */
SW_TEST_CASE( GameStateSnapshotTest, GameObjectWithoutCodecFailsTheEnvelope )
{
    SW_EXPECT_LOG( "BinarySerializer.CannotWrittenValueInside" );
    SW_EXPECT_LOG( "GameStateSnapshot.GameObjectCouldNot" );
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pManager );
    SW_REQUIRE_NOT_NULL( pManager->findGameObjectByName( hashed_string( "Marker" ) )->addComponent<NoCodecSnapshotTestComponent>() );

    GameStateSnapshot snapshot;
    vector<uint8>     bytes{ 1, 2, 3 };
    SW_REQUIRE_TRUE( snapshot.beginCapture() );
    SW_EXPECT_FALSE( snapshot.writeEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, 0.0, makeMinigameBytes(), bytes ) );
    SW_EXPECT_TRUE( ( bytes == vector<uint8>{ 1, 2, 3 } ) ); // 반쯤 쓴 봉투를 내주지 않는다
}

/**
 * @brief [GameStateSnapshotTest] 컴포넌트 상태를 못 뜬 오브젝트가 하나라도 있으면 뜨기가 거절한다 — 그 오브젝트를 빈 상태 섹션으로 두고 봉투를 내지 않는다
 * @details 코덱 하나가 쓰지 못한 채(`ComponentStateCodec::_pWrite` 가 false) 이어 가면 그 컴포넌트가 빠진 세이브 · 리플레이 키가 성공으로 나간다. 코덱을 내리면 다시 뜬다(실패가 스냅샷에 남지 않는다).
 */
SW_TEST_CASE( GameStateSnapshotTest, CaptureRefusesWhenAnObjectStateCannotBeWritten )
{
    SW_EXPECT_LOG( "ComponentStateCodec.WriteFailed" );
    ComponentStateCodec codec{ "SceneComponent", &SceneComponent::StaticType, &OwnerByteState::writeFailing, &OwnerByteState::restore };
    Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec ); // 코덱 뒤에 선언해 먼저 풀린다
    SW_REQUIRE_TRUE( registration.isActive() );
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openSceneWithOneObject( sceneManager, "scenes/a.scene" );
    SW_REQUIRE_NOT_NULL( pManager );
    SW_REQUIRE_NOT_NULL( pManager->findGameObjectByName( hashed_string( "Marker" ) )->addComponent<SceneComponent>() );

    GameStateSnapshot snapshot;
    SW_EXPECT_FALSE( snapshot.beginCapture() );
    registration.reset();
    SW_EXPECT_TRUE( snapshot.beginCapture() );
}

/** @brief [GameStateSnapshotTest] 게임을 끈 시간은 다른 실행의 세이브만 세고, 이 실행의 세이브 · 시각 없는 세이브 · 거꾸로 간 시계는 0 이다 */
SW_TEST_CASE( GameStateSnapshotTest, AwayTimeCountsOnlyAcrossRuns )
{
    GameStateSnapshot::SaveHeader header;
    header._savedTime = UnixMilliseconds{ 10000 };
    SW_EXPECT_NEAR( 5.0, header.computeAwayTime( UnixMilliseconds{ 15000 } ).toSeconds(), 1.0e-9 );
    SW_EXPECT_NEAR( 0.0, header.computeAwayTime( UnixMilliseconds{ 9000 } ).toSeconds(), 1.0e-9 );
    header._bSameProcess = true;
    SW_EXPECT_NEAR( 0.0, header.computeAwayTime( UnixMilliseconds{ 15000 } ).toSeconds(), 1.0e-9 );
    header._bSameProcess = false;
    header._savedTime    = UnixMilliseconds{ 0 };
    SW_EXPECT_NEAR( 0.0, header.computeAwayTime( UnixMilliseconds{ 15000 } ).toSeconds(), 1.0e-9 );
}

SW_TEST_FILE_END()

#include "TestGameStateSnapshot.cpp.gen.inl"
