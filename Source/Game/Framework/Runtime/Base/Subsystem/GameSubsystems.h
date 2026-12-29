/**
 * @file GameSubsystems.h
 * @brief 게임 모듈과 키트가 서브시스템을 찾을 때(`GameInstanceSubsystem::findSubsystem<T>()`) include 하는 헤더입니다. 활성 씬 찾기와 테스트가 게임 범위를 거는 형식을 함께 둡니다.
 * @details 게임 범위는 게임 인스턴스(`GameInstance`)가 소유하고 기동 때 "지금 범위" 로 설정한다. 언리얼에서 게임 인스턴스가 `UGameInstanceSubsystem` 을 소유하는 것에 해당한다.
 *          게임이 쓰는 카탈로그와 설정은 그 범위에 등록한다(`GameInstance::registerScopedSubsystem`). 범위는 인스턴스와 함께 사라지므로 게임 모듈을 언로드할 때
 *          남는 항목이 없다. 테스트는 자기 범위를 만들어 `ScopedGameScope` 로 잠시 "지금 범위" 로 설정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw
{
    class GameObjectManager;
    class Scene;

    namespace game
    {
        /** @brief 게임 창구로 지금 활성 씬을 찾습니다. 짝은 `engine::ActiveSceneUtil` 이다. */
        struct SW_GAME_API ActiveSceneUtil
        {
            /** @brief 게임 창구로 찾은 씬 매니저(`SceneSubsystem`)의 활성 씬입니다. 씬 매니저나 활성 씬이 없으면 nullptr 입니다. 짝인 `engine::ActiveSceneUtil::findActiveScene()` 와 같은 계약이다. */
            static Scene* findActiveScene();

            /** @brief 게임 창구로 찾은 활성 씬의 오브젝트 매니저입니다. 씬 매니저나 활성 씬이 없으면 nullptr 입니다. */
            static GameObjectManager* findActiveObjectManager();
        };

        /** @brief 범위를 이 객체가 사는 동안 "지금 게임 범위" 로 겁니다. 게임 인스턴스 없이 도는 테스트가 쓴다(`ScopedSubsystemCollection`). */
        class ScopedGameScope : public ScopedSubsystemCollection
        {
        public:
            explicit ScopedGameScope( SubsystemCollection& scope )
                : ScopedSubsystemCollection{ scope, GameInstanceSubsystem::findGameScope(), &GameInstanceSubsystem::setGameScope }
            {
            }
        };
    } // namespace game
} // namespace sw
