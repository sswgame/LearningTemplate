#include "pch.h"

#include "Core/File/PathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Rendering/Renderer/Extension/RenderExtensionRegistrySubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/IGame.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/Client/Dev/StressTestPrefabField.h"
#include "Game/Samples/Hub/Client/Dev/StressTestScene.h"
#include "Game/Samples/Hub/Client/Dev/StressTestSceneSettings.h"
#include "Game/Samples/Hub/Client/Dev/TestbedRenderDemo.h"

namespace sw
{
    /**
     * @class HubClientSubsystem
     * @brief 빈 게임의 클라이언트 전용 부분입니다 — 측정 벤치(`StressTestScene`)와 모듈 렌더 확장 시연(`TestbedRenderDemo`)을 든다.
     * @details 게임 인스턴스가 기동에 하나 만들어 들고(`IGameClientSubsystem`), 같이 사라진다. 전용 서버와 배포 구성은 이 소스(Client/Dev/)를 짓지 않는다.
     */
    class HubClientSubsystem final : public IGameClientSubsystem
    {
    public:
        bool initialize() override
        {
            // 모듈 렌더 확장 시연(ExtensionRenderPass M3 · M4): 렌더 스레드 확장 객체(패스 둘)와 큐브 프록시를 등록한다. 패스의 셰이더는 파이프라인
            // `dev/engine/pipelines/extension_pass_pipeline.xml` 의 `_listExtensionShader` 가 선언한다 — 확장 셰이더를 선언하지 않은 파이프라인에서는 확장이 쉰다(오류 아님).
            // 소멸(핫 리로드 · 종료)은 렌더 스레드의 모듈 구간이 끝나기를 기다린 뒤 등록을 푼다.
            RenderExtensionRegistrySubsystem* pPassRegistry = GameInstanceSubsystem::findSubsystem<RenderExtensionRegistrySubsystem>();
            StressTestSceneSettings           settings{};
            if ( pPassRegistry != nullptr && StressTestSceneSettings::loadForGame( settings ) )
                _renderDemo = make_unique<TestbedRenderDemo>( *pPassRegistry, settings );

            _benchScene = make_unique<StressTestScene>();
            // 첫 씬을 함께 준 프리팹 벤치는 그 씬(바닥 · 내비메시)을 무대로 쓴다. 지금 세우면 씬이 열리며 함께 내려가므로, 씬이 선 뒤 세우고 첫 씬은 게임이 열게 한다.
            _stageScenePath = StressTestPrefabField::isRequested() ? GameSceneSubsystem::getFirstSceneOverride() : string{};
            if ( _stageScenePath.empty() == false )
                return false;
            if ( _benchScene->spawnFromGlobals() == false )
                _benchScene.reset();
            return _benchScene != nullptr;
        }

        void update( GameSeconds deltaTime ) override
        {
            if ( _stageScenePath.empty() == false && spawnOnStage() == false )
                return;
            if ( _benchScene != nullptr )
                _benchScene->update( deltaTime );
        }

        void onBeforeStateSerialize() override
        {
            // 벤치는 절차적으로 생성한 오브젝트입니다. 스냅샷에 실으면 복원된 오브젝트가 기존 핸들과 다른 오브젝트가 되고 메시도 없습니다.
            // 미리 정리해 두면(pending destroy 상태는 스냅샷이 건너뜁니다) 복원한 뒤 onAfterStateDeserialize 가 다시 만듭니다.
            if ( _benchScene != nullptr )
                _benchScene->despawn();
        }

        void onAfterStateDeserialize() override
        {
            // 모듈 리로드나 RHI 교체는 새 인스턴스를 만들고(initialize 가 벤치를 한 번 만듭니다) 곧바로 상태를 복원합니다.
            // 무대를 기다리는 벤치는 아직 세운 것이 없으니 다음 update 가 복원된 씬에 세운다.
            if ( _stageScenePath.empty() == false )
                return;
            // 복원은 씬을 지우고 스냅샷대로 다시 만드는데, 벤치는 스냅샷에 없고 방금 만든 벤치는 지워집니다. 그래서 여기서 다시 만듭니다.
            if ( _benchScene != nullptr && _benchScene->spawnFromGlobals() == false )
                _benchScene.reset();
        }

    private:
        /** @brief 무대 씬이 활성이고 플레이를 시작했으면 벤치를 세웁니다. 아직이면 false 입니다. */
        [[nodiscard]] bool spawnOnStage()
        {
            const Scene* const pScene = game::ActiveSceneUtil::findActiveScene();
            if ( pScene == nullptr || PathUtil::isSameAssetID( pScene->getSourcePath(), _stageScenePath ) == false )
                return false;
            const GameObjectManager* const pObjects = pScene->getObjectManager();
            if ( pObjects == nullptr || pObjects->hasBegunPlay() == false )
                return false;
            _stageScenePath.clear();
            if ( _benchScene->spawnFromGlobals() == false )
                _benchScene.reset();
            return true;
        }

    private:
        string                        _stageScenePath; ///< 프리팹 벤치가 설 씬(`-gv_firstScene`). 세웠거나 무대가 없으면 비었다
        unique_ptr<StressTestScene>   _benchScene;     ///< 벤치 스위치(`-gv_stressTest…`)가 세운 벤치. 세운 것이 없으면 널이다(무대를 기다리는 동안은 빈 벤치를 든다)
        unique_ptr<TestbedRenderDemo> _renderDemo;     ///< 렌더 확장 시연의 등록 수명 — 사라지면 flush 한 뒤 등록이 풀린다(핫 리로드 때 남지 않는다)
    };

    /** @class HubClientSubsystemFactory @brief 빈 게임의 클라이언트 전용 부분을 만드는 모듈 창구입니다(`SW_MODULE_PROVIDER`). 이름 해시가 함수 서명 글이라 `sw` 에 둔다. */
    class HubClientSubsystemFactory final : public IGameClientSubsystemFactory
    {
    public:
        static constexpr const utf8* kModuleProviderName = "HubClientSubsystemFactory";

        unique_ptr<IGameClientSubsystem> createClientSubsystem() override { return make_unique<HubClientSubsystem>(); }
    };

    SW_MODULE_PROVIDER( Engine, HubClientSubsystemFactory, IGameClientSubsystemFactory );
} // namespace sw
