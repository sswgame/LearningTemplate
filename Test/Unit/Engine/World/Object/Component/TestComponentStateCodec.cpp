// ComponentStateCodecTest — 코덱 표: 형식 이름으로 올라 같은 이름이 두 번 오면 거절 로그를 남기고 먼저 것을 둔다.
// 코드가 붙인 컴포넌트의 상태는 같은 차례로 다시 세운 오브젝트에서 짝을 찾는다.
#include "pch.h"

#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SpawnedChildRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/Component/SpawnInitTestComponent.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/Serialization/HandleTargetTestComponent.h"

SW_TEST_FILE_BEGIN( TestComponentStateCodec )

using namespace sw;

namespace
{
    struct ComponentStateCodecTestUtil
    {
        static constexpr const utf8* kProbeName = "ComponentStateCodecTestProbe";

        static bool                write( Component& /*component*/, vector<uint8>& outBytes, vector<uint64>* /*pListObjectIDRecord*/ )
        {
            outBytes.clear();
            return true;
        }
        static void                restore( Component& /*component*/, vector<uint8>&& /*bytes*/, const shared_ptr<const ObjectIDRemap>& /*pRemap*/ ) {}
        static ComponentStateCodec makeCodec() { return ComponentStateCodec{ kProbeName, &SceneComponent::StaticType, &write, &restore }; }

        /** @brief 길이 한도를 넘어 쓰지 못한 코덱을 흉내 냅니다(`ComponentStateCodec::_pWrite` 의 false). */
        static bool writeFailing( Component& /*component*/, vector<uint8>& outBytes, vector<uint64>* /*pListObjectIDRecord*/ )
        {
            outBytes.clear();
            return false;
        }

        /** @brief `_value` 를 한 바이트로 싣습니다. */
        static bool writeValue( Component& component, vector<uint8>& outBytes, vector<uint64>* /*pListObjectIDRecord*/ )
        {
            outBytes.assign( 1, static_cast<uint8>( static_cast<HandleTargetTestComponent&>( component )._value ) );
            return true;
        }
        static void restoreValue( Component& component, vector<uint8>&& bytes, const shared_ptr<const ObjectIDRemap>& /*pRemap*/ )
        {
            if ( bytes.empty() == false )
                static_cast<HandleTargetTestComponent&>( component )._value = bytes[0];
        }

        /** @brief `SpawnInitTestComponent::_value` 를 한 바이트로 싣습니다. */
        static bool writeSpawnValue( Component& component, vector<uint8>& outBytes, vector<uint64>* /*pListObjectIDRecord*/ )
        {
            outBytes.assign( 1, static_cast<uint8>( static_cast<SpawnInitTestComponent&>( component )._value ) );
            return true;
        }
        static void restoreSpawnValue( Component& component, vector<uint8>&& bytes, const shared_ptr<const ObjectIDRemap>& /*pRemap*/ )
        {
            if ( bytes.empty() == false )
                static_cast<SpawnInitTestComponent&>( component )._value = bytes[0];
        }

        /** @brief `_value` 를 오브젝트 id 로 보고 표로 옮겨 입힙니다. */
        static void restoreRemappedSpawnValue( Component& component, vector<uint8>&& bytes, const shared_ptr<const ObjectIDRemap>& pRemap )
        {
            if ( bytes.empty() == false )
                static_cast<SpawnInitTestComponent&>( component )._value = static_cast<int32>( pRemap != nullptr ? pRemap->translate( bytes[0] ) : bytes[0] );
        }

        /** @brief 실행 중 코드가 세우는 오브젝트(되살린 조종자 자리)입니다. 같은 형식 둘을 차례로 붙인다. */
        static GameObject* createRuntimeObject( GameObjectManager& manager, vector<HandleTargetTestComponent*>& outListTarget )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( "Controller" ) );
            if ( pObject == nullptr )
                return nullptr;
            outListTarget.push_back( pObject->addComponent<HandleTargetTestComponent>() );
            outListTarget.push_back( pObject->addComponent<HandleTargetTestComponent>() );
            const bool bAllAdded = outListTarget[0] != nullptr && outListTarget[1] != nullptr;
            return bAllAdded ? pObject : nullptr;
        }
    };
    using Util = ComponentStateCodecTestUtil;
} // namespace

/** @brief [ComponentStateCodecTest] `addComponent` 는 이름 · 순번에서 정한 지역 id 를 붙일 때 적는다. 같은 차례로 두 번 세우면 같고, 이름으로 만드는 길(`GameObjectManager::addComponentByName`)과도 같다 */
SW_TEST_CASE( ComponentStateCodecTest, RuntimeAddedComponentGetsSameLocalIDWhenRebuilt )
{
    GameObjectManager                  first;
    GameObjectManager                  second;
    vector<HandleTargetTestComponent*> listFirst;
    vector<HandleTargetTestComponent*> listSecond;
    SW_REQUIRE_NOT_NULL( Util::createRuntimeObject( first, listFirst ) );
    SW_REQUIRE_NOT_NULL( Util::createRuntimeObject( second, listSecond ) );

    SW_EXPECT_TRUE( listFirst[0]->getStoredLocalID() != 0 );
    SW_EXPECT_TRUE( listFirst[0]->getStoredLocalID() != listFirst[1]->getStoredLocalID() );
    SW_EXPECT_EQUAL( listFirst[0]->getStoredLocalID(), listSecond[0]->getStoredLocalID() );
    SW_EXPECT_EQUAL( listFirst[1]->getStoredLocalID(), listSecond[1]->getStoredLocalID() );

    GameObjectManager third;
    GameObject*       pByName = third.createGameObject( hashed_string( "Controller" ) );
    SW_REQUIRE_NOT_NULL( pByName );
    const Component* pFirstByName  = third.addComponentByName( pByName, hashed_string( "sw::HandleTargetTestComponent" ) );
    const Component* pSecondByName = third.addComponentByName( pByName, hashed_string( "sw::HandleTargetTestComponent" ) );
    SW_EXPECT_EQUAL( listFirst[0]->getStoredLocalID(), ComponentStableKey::getLocalID( pFirstByName ) );
    SW_EXPECT_EQUAL( listFirst[1]->getStoredLocalID(), ComponentStableKey::getLocalID( pSecondByName ) );
}

/** @brief [ComponentStateCodecTest] 실행 중 붙인 컴포넌트의 상태를 싣고 같은 차례로 다시 세운 오브젝트에 되돌리면 각자 제 짝에 든다(6b930d5ea3 의 AI 조종자 결함) */
SW_TEST_CASE( ComponentStateCodecTest, RuntimeAddedComponentStateRestoresIntoRebuiltObject )
{
    GameObjectManager                  saved;
    GameObjectManager                  rebuilt;
    vector<HandleTargetTestComponent*> listSaved;
    vector<HandleTargetTestComponent*> listRebuilt;
    GameObject*                        pSaved   = Util::createRuntimeObject( saved, listSaved );
    GameObject*                        pRebuilt = Util::createRuntimeObject( rebuilt, listRebuilt );
    SW_REQUIRE_NOT_NULL( pSaved );
    SW_REQUIRE_NOT_NULL( pRebuilt );
    listSaved[0]->_value = 11;
    listSaved[1]->_value = 22;

    const ComponentStateCodec codec{ "HandleTargetTestComponent", &HandleTargetTestComponent::StaticType, &Util::writeValue, &Util::restoreValue };
    vector<uint8> bytes;
    {
        const Subscription registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec );
        SW_EXPECT_TRUE( registration.isActive() );
        SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( *pSaved, bytes ) );
        ComponentStateCodec::restoreObject( *pRebuilt, bytes );
    }

    SW_EXPECT_FALSE( bytes.empty() );
    SW_EXPECT_EQUAL( int32{ 11 }, listRebuilt[0]->_value );
    SW_EXPECT_EQUAL( int32{ 22 }, listRebuilt[1]->_value );
}

/**
 * @brief [ComponentStateCodecTest] 등록 없는 이름이 같은 컴포넌트의 같은 바이트를 한 번 더 실은 옛 세이브는 로그 없이 읽는다
 * @details 바탕 코덱과 파생 등록이 함께 있던 `HousingPlotComponent` 세이브의 꼴이다. 겹친 기록을 거르지 않으면 `ComponentStateCodec.TargetMissing` 경고가 난다.
 */
SW_TEST_CASE( ComponentStateCodecTest, RepeatedEntryOfARemovedRegistrationReadsSilently )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Plot" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    HandleTargetTestComponent* pTarget = pObject->addComponent<HandleTargetTestComponent>();
    SW_REQUIRE_NOT_NULL( pTarget );
    pTarget->_value = 11;

    const ComponentStateCodec codec{ "HandleTargetTestComponent", &HandleTargetTestComponent::StaticType, &Util::writeValue, &Util::restoreValue };
    const Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry( &codec );
    SW_REQUIRE_TRUE( registration.isActive() );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( *pObject, bytes ) );

    Archive       repeated;
    const string  stableKey = ComponentStableKey::makeKey( pTarget );
    vector<uint8> stateBytes{ 11 };
    repeated << string_view( "RemovedDerivedTestComponent" ) << string_view( stableKey ) << stateBytes;
    vector<uint8> repeatedBytes;
    repeated.writeData( repeatedBytes );
    bytes.insert( bytes.end(), repeatedBytes.begin(), repeatedBytes.end() );

    pTarget->_value = 0;
    ComponentStateCodec::restoreObject( *pObject, bytes );
    SW_EXPECT_EQUAL( int32{ 11 }, pTarget->_value );
}

/**
 * @brief [ComponentStateCodecTest] 되살린 파생 몸의 시작(onBeginPlay)이 스폰 초기화로 입힌 칸을 덮어도, 시작 뒤에 그 기록만 다시 입혀 읽은 값이 남는다
 * @details 결함 모양: 폰의 조종 회전(7412aa5b9c) · AI 조종자(shooter3dreplay)처럼 시작이 입힌 상태를 바꿔 `GameObjectManager.DerivedStateOverwritten` 이 났고 컴포넌트마다 때웠다.
 *          매니저가 시작 뒤에 다시 입히므로 컴포넌트는 "되살린 것인가" 를 묻지 않는다.
 */
SW_TEST_CASE( ComponentStateCodecTest, RestoredDerivedBodyKeepsItsStateThroughItsStart )
{
    const ComponentStateCodec codec{ "SpawnInitTestComponent", &SpawnInitTestComponent::StaticType, &Util::writeSpawnValue, &Util::restoreSpawnValue };
    Subscription registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec );
    SW_REQUIRE_TRUE( registration.isActive() );
    const SpawnedChildKey orderKey = SpawnedChildKey::make( 1, 0 );

    GameObjectManager saved;
    GameObject*       pSavedBody = saved.createGameObject( hashed_string( "Body" ) );
    SW_REQUIRE_NOT_NULL( pSavedBody );
    SpawnInitTestComponent* pSavedValue = pSavedBody->addComponent<SpawnInitTestComponent>();
    SW_REQUIRE_NOT_NULL( pSavedValue );
    pSavedValue->_value = 11;
    SpawnedChildState body;
    body._key = orderKey;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( *pSavedBody, body._bytes ) );
    SW_REQUIRE_FALSE( body._bytes.empty() );

    GameObjectManager manager;
    GameObject*       pOwner = manager.createGameObject( hashed_string( "Spawner" ) );
    SW_REQUIRE_NOT_NULL( pOwner );
    const HandleTargetTestComponent* pSpawner = pOwner->addComponent<HandleTargetTestComponent>();
    SW_REQUIRE_NOT_NULL( pSpawner );
    manager.beginPlay();
    vector<SpawnedChildState> listBody;
    listBody.push_back( std::move( body ) );
    manager.restoreDerivedStates( *pSpawner, std::move( listBody ) );
    GameObject* pBody = manager.createGameObject( hashed_string( "Body" ) );
    SW_REQUIRE_NOT_NULL( pBody );
    const SpawnInitTestComponent* pValue = pBody->addComponent<SpawnInitTestComponent>();
    SW_REQUIRE_NOT_NULL( pValue );
    pSpawner->recordSpawnedChild( *pBody, orderKey );
    int32 passCount = 0;
    while ( passCount < 4 && manager.dispatchPendingBeginPlay() ) // 상태 복원(`GameStateSnapshot`)처럼 false 가 될 때까지 부른다
    {
        ++passCount;
    }
    registration.reset();

    SW_EXPECT_TRUE( pValue->hasBegunPlay() );
    SW_EXPECT_EQUAL( int32{ 11 }, pValue->_value ); // 시작이 kSpawnValue 로 덮은 뒤 읽은 값으로 돌아왔다
}

/**
 * @brief [ComponentStateCodecTest] 주인의 상태와 함께 읽은 파생 몸의 상태는, 몸이 나중에 설 때에도 오브젝트 id 표를 받는다
 * @details 변이: 몸 상태에 표를 함께 쥐지 않으면 다른 실행에서 디렉터가 세운 적의 블랙보드가 찍을 때 id 를 읽는다.
 */
SW_TEST_CASE( ComponentStateCodecTest, DerivedBodyStateKeepsTheObjectIDRemap )
{
    const ComponentStateCodec codec{ "SpawnInitTestComponent", &SpawnInitTestComponent::StaticType, &Util::writeSpawnValue, &Util::restoreRemappedSpawnValue };
    const Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec );
    SW_REQUIRE_TRUE( registration.isActive() );
    const SpawnedChildKey orderKey = SpawnedChildKey::make( 1, 0 );

    GameObjectManager saved;
    GameObject*       pSavedOwner = saved.createGameObject( hashed_string( "Spawner" ) );
    GameObject*       pSavedBody  = saved.createGameObject( hashed_string( "Body" ) );
    SW_REQUIRE_NOT_NULL( pSavedOwner );
    SW_REQUIRE_NOT_NULL( pSavedBody );
    const HandleTargetTestComponent* pSavedSpawner = pSavedOwner->addComponent<HandleTargetTestComponent>();
    SpawnInitTestComponent*          pSavedValue   = pSavedBody->addComponent<SpawnInitTestComponent>();
    SW_REQUIRE_NOT_NULL( pSavedSpawner );
    SW_REQUIRE_NOT_NULL( pSavedValue );
    pSavedValue->_value = 11;
    saved.mergePendingAdds();
    pSavedSpawner->recordSpawnedChild( *pSavedBody, orderKey );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( *pSavedOwner, bytes ) );

    GameObjectManager manager;
    GameObject*       pOwner = manager.createGameObject( hashed_string( "Spawner" ) );
    SW_REQUIRE_NOT_NULL( pOwner );
    const HandleTargetTestComponent* pSpawner = pOwner->addComponent<HandleTargetTestComponent>();
    SW_REQUIRE_NOT_NULL( pSpawner );
    manager.beginPlay();
    const shared_ptr<ObjectIDRemap> pRemap = make_shared<ObjectIDRemap>();
    pRemap->_mapObjectID.emplace( uint64{ 11 }, uint64{ 22 } );
    ComponentStateCodec::restoreObject( *pOwner, bytes, pRemap );
    GameObject* pBody = manager.createGameObject( hashed_string( "Body" ) );
    SW_REQUIRE_NOT_NULL( pBody );
    const SpawnInitTestComponent* pValue = pBody->addComponent<SpawnInitTestComponent>();
    SW_REQUIRE_NOT_NULL( pValue );
    pSpawner->recordSpawnedChild( *pBody, orderKey );
    int32 passCount = 0;
    while ( passCount < 4 && manager.dispatchPendingBeginPlay() )
    {
        ++passCount;
    }

    SW_EXPECT_EQUAL( int32{ 22 }, pValue->_value );
}

/**
 * @brief [ComponentStateCodecTest] 코덱 하나가 쓰지 못하면 오브젝트 상태를 뜨지 못한 것이다 — false 이고 일부만 뜬 바이트를 남기지 않는다
 * @details 변이: 실패한 컴포넌트를 빼고 이어 가면 true 와 나머지 컴포넌트만 실린 바이트가 나가 저장 · 리플레이 키로 새어 나간다.
 */
SW_TEST_CASE( ComponentStateCodecTest, CaptureObjectFailsWhenACodecCannotWrite )
{
    SW_EXPECT_LOG( "ComponentStateCodec.WriteFailed" );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Object" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<HandleTargetTestComponent>() );
    const ComponentStateCodec codec{ "HandleTargetTestComponent", &HandleTargetTestComponent::StaticType, &Util::writeFailing, &Util::restoreValue };
    const Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec );
    SW_REQUIRE_TRUE( registration.isActive() );

    vector<uint8> bytes{ 1, 2, 3 };
    SW_EXPECT_FALSE( ComponentStateCodec::captureObject( *pObject, bytes ) );
    SW_EXPECT_TRUE( bytes.empty() );
}

/**
 * @brief [ComponentStateCodecTest] 주인이 세운 몸 하나의 상태를 못 뜨면 주인의 상태도 뜨지 못한 것이다 — 몸을 빼고 주인만 싣지 않는다
 * @details 변이: 못 뜬 몸을 건너뛰면 주인은 몸 없이 성공으로 실려, 되돌린 쪽의 몸이 데이터의 처음 상태로 선다.
 */
SW_TEST_CASE( ComponentStateCodecTest, CaptureObjectFailsWhenASpawnedBodyCannotWrite )
{
    SW_EXPECT_LOG( "ComponentStateCodec.WriteFailed" );
    SW_EXPECT_LOG( "ComponentStateCodec.DerivedBodiesNotCaptured" );
    const ComponentStateCodec ownerCodec{ "HandleTargetTestComponent", &HandleTargetTestComponent::StaticType, &Util::writeValue, &Util::restoreValue };
    const ComponentStateCodec bodyCodec{ "SpawnInitTestComponent", &SpawnInitTestComponent::StaticType, &Util::writeFailing, &Util::restoreSpawnValue };
    const Subscription        ownerRegistration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&ownerCodec );
    const Subscription        bodyRegistration  = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&bodyCodec );
    SW_REQUIRE_TRUE( ownerRegistration.isActive() );
    SW_REQUIRE_TRUE( bodyRegistration.isActive() );

    GameObjectManager manager;
    GameObject*       pOwner = manager.createGameObject( hashed_string( "Spawner" ) );
    GameObject*       pBody  = manager.createGameObject( hashed_string( "Body" ) );
    SW_REQUIRE_NOT_NULL( pOwner );
    SW_REQUIRE_NOT_NULL( pBody );
    const HandleTargetTestComponent* pSpawner = pOwner->addComponent<HandleTargetTestComponent>();
    SW_REQUIRE_NOT_NULL( pSpawner );
    SW_REQUIRE_NOT_NULL( pBody->addComponent<SpawnInitTestComponent>() );
    manager.mergePendingAdds();
    pSpawner->recordSpawnedChild( *pBody, SpawnedChildKey::make( 1, 0 ) );

    vector<uint8> bytes{ 9 };
    SW_EXPECT_FALSE( ComponentStateCodec::captureObject( *pOwner, bytes ) );
    SW_EXPECT_TRUE( bytes.empty() );
}

/**
 * @brief [ComponentStateCodecTest] 놓인 파생은 지연 파괴의 소멸 알림이 장부에서 지운다. 남은 파생이 없는 주인은 파생 상태가 없다
 * @details 변이: 알림을 받지 않으면 놓인 파생이 주인 목록에 남아 `SpawnedChildRegistry::hasStateOf` 가 true 로 남는다.
 */
SW_TEST_CASE( ComponentStateCodecTest, ReleasedDerivedIsForgottenByLedger )
{
    GameObjectManager manager;
    GameObject*       pOwner = manager.createGameObject( hashed_string( "Spawner" ) );
    SW_REQUIRE_NOT_NULL( pOwner );
    const HandleTargetTestComponent* pSpawner = pOwner->addComponent<HandleTargetTestComponent>();
    SW_REQUIRE_NOT_NULL( pSpawner );
    GameObject* pFirst  = manager.createGameObject( hashed_string( "Body" ) );
    GameObject* pSecond = manager.createGameObject( hashed_string( "Body" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    pSpawner->recordSpawnedChild( *pFirst, SpawnedChildKey::make( 1, 0 ) );
    pSpawner->recordSpawnedChild( *pSecond, SpawnedChildKey::make( 1, 1 ) );
    vector<SpawnedChildRecord> listRecord;
    manager.getSpawnedChildren().collectOf( pSpawner->getHandle(), listRecord );
    SW_EXPECT_EQUAL( size_t{ 2 }, listRecord.size() );

    manager.destroyGameObject( pFirst );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    manager.getSpawnedChildren().collectOf( pSpawner->getHandle(), listRecord );
    SW_EXPECT_EQUAL( size_t{ 1 }, listRecord.size() );
    SW_EXPECT_TRUE( manager.getSpawnedChildren().hasStateOf( pSpawner->getHandle() ) );

    manager.destroyGameObject( pSecond );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_FALSE( manager.getSpawnedChildren().hasStateOf( pSpawner->getHandle() ) );
}

/** @brief [ComponentStateCodecTest] 같은 형식 이름의 코덱을 두 번 올리면 공용 겹침 로그를 남기고 거절한다. 먼저 오른 코덱이 남는다 */
SW_TEST_CASE( ComponentStateCodecTest, DuplicateTypeNameIsRejectedWithLog )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    const ComponentStateCodec first  = ComponentStateCodecTestUtil::makeCodec();
    const ComponentStateCodec second = ComponentStateCodecTestUtil::makeCodec();
    const Subscription        firstBinding = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry( &first );
    SW_EXPECT_TRUE( firstBinding.isActive() );
    SW_EXPECT_FALSE( NamedEntryRegistry<ComponentStateCodec>::subscribeEntry( &second ).isActive() );
    SW_EXPECT_TRUE( ComponentStateCodec::getEntries().findByName( ComponentStateCodecTestUtil::kProbeName ) == &first );
}

SW_TEST_FILE_END()
