/**
 * @file TestSceneAudioOcclusionBudget.cpp
 * @brief 씬 오디오가 프레임마다 재는 가림 수가 엔진 설정(`_audio._occlusionChecksPerFrame`)을 따르는가입니다(오프라인 엔진 · 세는 가림 질의).
 */
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Audio/AudioSpatializer.h"
#include "Engine/Audio/Component/AudioEmitterComponent.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Audio/OfflineAudioEngine.h"

SW_TEST_FILE_BEGIN( TestSceneAudioOcclusionBudget )

using namespace sw;

namespace
{
    /** @brief 불린 수만 세고 늘 열림을 내는 가림 질의입니다. */
    class CountingOcclusionQuery final : public IAudioOcclusionQuery
    {
    public:
        mutable uint32 _callCount{ 0 };

        AudioPropagation computePropagation( const float3&, const float3& ) const override
        {
            ++_callCount;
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
    SubsystemCollection scope{ engine::getEngineSubsystems() };
    config._audio._occlusionChecksPerFrame = 1;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &config ) );
    SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    services._pEngineSubsystems    = &scope;

    test::OfflineAudioEngine offline;
    CountingOcclusionQuery   query;
    {
        GameObjectManager    manager{ services };
        SceneAudioSubsystem& sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
        sceneAudio.setAudioEngine( &offline.getEngine() );
        sceneAudio.setOcclusionQuery( &query );
        for ( uint32 index = 0; index < 3; ++index )
        {
            GameObject* const pObject = manager.createGameObject( hashed_string( "Emitter" ) );
            SW_REQUIRE_NOT_NULL( pObject );
            AudioEmitterComponent* const pEmitter = pObject->addComponent<AudioEmitterComponent>();
            SW_REQUIRE_NOT_NULL( pEmitter );
            pEmitter->setOcclusion( true );
        }
        manager.mergePendingAdds();
        manager.beginPlay();

        sceneAudio.update( 0.016f, nullptr, nullptr );
        SW_EXPECT_EQUAL( 1u, query._callCount );

        config._audio._occlusionChecksPerFrame = 3; // 엔진 설정 주소는 수명 동안 같고 값만 바뀐다(`ConfigSubsystem::getHostEngineConfig`)
        query._callCount                       = 0;
        sceneAudio.update( 0.016f, nullptr, nullptr );
        SW_EXPECT_EQUAL( 3u, query._callCount );

        sceneAudio.setOcclusionQuery( nullptr );
        sceneAudio.setAudioEngine( nullptr );
    }
}

SW_TEST_FILE_END()
