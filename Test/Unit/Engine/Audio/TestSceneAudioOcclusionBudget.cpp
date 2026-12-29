/**
 * @file TestSceneAudioOcclusionBudget.cpp
 * @brief 씬 오디오가 프레임마다 재는 가림 수가 엔진 설정(`_audio._occlusionChecksPerFrame`)을 따르는가입니다(오프라인 엔진 · 세는 가림 질의).
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Audio/Spatial/AudioSpatializer.h"
#include "Engine/Audio/Component/AudioEmitterComponent.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Audio/OfflineAudioEngine.h"
#include "Unit/Engine/Audio/Scene/SceneAudioSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSceneAudioOcclusionBudget )

using namespace sw;

namespace
{
    /** @struct AudioEmitterComponentTestAccess @brief `AudioEmitterComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AudioEmitterComponentTestAccess
    {
        static constexpr const utf8* kSetOcclusion = "setOcclusion";

        static void setOcclusion( AudioEmitterComponent& self, bool bOcclusion ) { test::ReflectedMethod<void( bool )>::call( self, kSetOcclusion, bOcclusion ); }
    };

    /** @brief 불린 수만 세고 늘 열림을 내는 가림 질의입니다. */
    class CountingOcclusionQuery final : public IAudioOcclusionQuery
    {
    public:
        mutable uint32          _callCount{ 0 };
        mutable vector<float32> _listEmitterX{}; ///< 잰 에미터의 월드 X(측정 순서)

        AudioPropagation computePropagation( const float3&, const float3& emitterPosition ) const override
        {
            ++_callCount;
            _listEmitterX.push_back( emitterPosition._x );
            return AudioPropagation::makeOcclusion( 0.0f );
        }
    };
} // namespace

/**
 * @brief [SceneAudioOcclusionBudgetTest] 프레임마다 재는 에미터 수가 엔진 설정의 예산이고, 설정을 제자리에서 바꾸면 다음 프레임부터 새 예산이다
 * @details 변이: 생성자에서 예산을 값으로 복사해 두면 둘째 단언(다시 읽은 설정)이 진다.
 */
SW_TEST_CASE( SceneAudioOcclusionBudgetTest, BudgetFollowsTheLiveEngineConfig )
{
    EngineConfig        config{};
    SubsystemCollection scope{ engine::EngineScopeUtil::getEngineSubsystems() };
    config._audio._occlusionChecksPerFrame = 1;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &config ) );
    SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    services._pEngineSubsystems    = &scope;

    test::OfflineAudioEngine offline;
    CountingOcclusionQuery   query;
    {
        GameObjectManager    manager{ services };
        SceneAudioSubsystem& sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
        SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
        SceneAudioSubsystemTestAccess::setOcclusionQuery( sceneAudio, &query );
        for ( uint32 index = 0; index < 3; ++index )
        {
            GameObject* const pObject = manager.createGameObject( hashed_string( "Emitter" ) );
            SW_REQUIRE_NOT_NULL( pObject );
            AudioEmitterComponent* const pEmitter = pObject->addComponent<AudioEmitterComponent>();
            SW_REQUIRE_NOT_NULL( pEmitter );
            AudioEmitterComponentTestAccess::setOcclusion( *pEmitter, true );
        }
        manager.mergePendingAdds();
        manager.beginPlay();
        manager.flushSceneTransforms(); // `update` 를 직접 부르면 프레임의 펼치기가 없다

        SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
        SW_EXPECT_EQUAL( 1u, query._callCount );

        config._audio._occlusionChecksPerFrame = 3; // 엔진 설정 주소는 수명 동안 같고 값만 바뀐다(`ConfigSubsystem::getHostEngineConfig`)
        query._callCount                       = 0;
        SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
        SW_EXPECT_EQUAL( 3u, query._callCount );

        SceneAudioSubsystemTestAccess::setOcclusionQuery( sceneAudio, nullptr );
        SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
    }
}

/**
 * @brief [SceneAudioOcclusionBudgetTest] 가림 측정 순환은 등록한 에미터를 컴포넌트 id 순으로 돈다(포인터 해시 순서가 아니다)
 * @details 변이: `collectEmitters` 의 정렬을 빼면 집합 순회 순서(주소 해시)를 따라 순서가 실행마다 달라진다.
 */
SW_TEST_CASE( SceneAudioOcclusionBudgetTest, MeasuresEmittersInComponentIDOrder )
{
    EngineConfig        config{};
    SubsystemCollection scope{ engine::EngineScopeUtil::getEngineSubsystems() };
    config._audio._occlusionChecksPerFrame = 1;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &config ) );
    SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    services._pEngineSubsystems    = &scope;

    test::OfflineAudioEngine offline;
    CountingOcclusionQuery   query;
    {
        GameObjectManager    manager{ services };
        SceneAudioSubsystem& sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
        SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
        SceneAudioSubsystemTestAccess::setOcclusionQuery( sceneAudio, &query );
        constexpr uint32 kEmitterCount = 8;
        for ( uint32 index = 0; index < kEmitterCount; ++index )
        {
            GameObject* const pObject = manager.createGameObject( hashed_string( "Emitter" ) );
            SW_REQUIRE_NOT_NULL( pObject );
            AudioEmitterComponent* const pEmitter = pObject->addComponent<AudioEmitterComponent>();
            SW_REQUIRE_NOT_NULL( pEmitter );
            AudioEmitterComponentTestAccess::setOcclusion( *pEmitter, true );
            pEmitter->setWorldPosition( float3{ static_cast<float32>( index + 1 ), 0.0f, 0.0f } ); // X = 만든 순서 + 1
        }
        manager.mergePendingAdds();
        manager.beginPlay();
        manager.flushSceneTransforms();

        for ( uint32 frame = 0; frame < kEmitterCount; ++frame )
        {
            SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
        }
        SW_REQUIRE_EQUAL( kEmitterCount, static_cast<uint32>( query._listEmitterX.size() ) );
        for ( uint32 index = 0; index < kEmitterCount; ++index )
        {
            SW_EXPECT_EQUAL( static_cast<float32>( index + 1 ), query._listEmitterX[index] );
        }

        SceneAudioSubsystemTestAccess::setOcclusionQuery( sceneAudio, nullptr );
        SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
    }
}

/**
 * @brief [SceneAudioOcclusionBudgetTest] 열린 링크 너머의 에미터는 리스너 → 입구, 출구 → 에미터 두 구간을 잰다
 * @details 변이: `findShortestPath` 갈래를 빼면 측정이 한 번이고 에미터 X 는 20 하나다.
 */
SW_TEST_CASE( SceneAudioOcclusionBudgetTest, OcclusionThroughALinkMeasuresBothSides )
{
    EngineConfig        config{};
    SubsystemCollection scope{ engine::EngineScopeUtil::getEngineSubsystems() };
    config._audio._occlusionChecksPerFrame = 1;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &config ) );
    SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    services._pEngineSubsystems    = &scope;

    test::OfflineAudioEngine offline;
    CountingOcclusionQuery   query;
    {
        GameObjectManager    manager{ services };
        SceneAudioSubsystem& sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
        SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
        SceneAudioSubsystemTestAccess::setOcclusionQuery( sceneAudio, &query );

        SceneLinkComponent* pLink = manager.createGameObject( hashed_string( "Door" ) )->addComponent<SceneLinkComponent>();
        pLink->setLocalPosition( float3{ 0.0f, 0.0f, -2.0f } );
        GameObject* pExit = manager.createGameObject( hashed_string( "Exit" ) );
        pExit->addComponent<SceneComponent>()->setLocalPosition( float3{ 20.0f, 0.0f, 0.0f } );
        pLink->setDestination( pExit->getHandle() );
        test::ReflectedFieldRead::write( *pLink, "_state", SceneLinkState::Open );

        AudioEmitterComponent* pEmitter = manager.createGameObject( hashed_string( "Emitter" ) )->addComponent<AudioEmitterComponent>();
        AudioEmitterComponentTestAccess::setOcclusion( *pEmitter, true );
        pEmitter->setWorldPosition( float3{ 20.0f, 0.0f, 3.0f } );
        manager.mergePendingAdds();
        manager.beginPlay();
        manager.flushSceneTransforms();

        SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
        SW_REQUIRE_EQUAL( 2u, query._callCount );
        SW_EXPECT_NEAR( 0.0f, query._listEmitterX[0], 1.0e-3f );  // 입구
        SW_EXPECT_NEAR( 20.0f, query._listEmitterX[1], 1.0e-3f ); // 에미터

        SceneAudioSubsystemTestAccess::setOcclusionQuery( sceneAudio, nullptr );
        SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
    }
}

SW_TEST_FILE_END()
