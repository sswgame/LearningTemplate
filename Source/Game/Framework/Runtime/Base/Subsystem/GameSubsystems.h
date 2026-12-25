/**
 * @file GameSubsystems.h
 * @brief GameFramework 가 제공하고 게임 모듈과 키트가 쓰는 서브시스템 찾기입니다. 게임 범위(`SubsystemCollection`)에서 찾고, 없으면 호스트(엔진) 서브시스템 표를 봅니다.
 * @details 게임 범위는 게임 인스턴스(`GameInstance`)가 소유하고 기동 때 "지금 범위" 로 설정한다. 언리얼에서 게임 인스턴스가 `UGameInstanceSubsystem` 을 소유하는 것에 해당한다.
 *          게임이 쓰는 카탈로그와 설정은 그 범위에 등록한다(`GameInstance::registerScopedSubsystem`). 범위는 인스턴스와 함께 사라지므로 게임 모듈을 언로드할 때
 *          남는 항목이 없다. 테스트는 자기 범위를 만들어 `ScopedGameScope` 로 잠시 "지금 범위" 로 설정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Subsystem/SubsystemCollection.h"

namespace sw
{
    class GameObjectManager;
    class Scene;

    namespace game
    {
        namespace internal
        {
            /** @brief App 이 넘긴 호스트 서브시스템 범위입니다(`linkGameSubsystems`). 묶이지 않았으면 엔진 범위를 `HostOnly` 칸을 거른 창구로 보이고, 엔진도 없으면 nullptr 입니다. */
            SW_GAME_API const ISubsystemLocator* findHostSubsystems();
        } // namespace internal

        // 게임 모듈 진입점 매크로(`GameModuleExports.h`)가 모듈 경계에서 부르는 함수라 C 링크다(이름이 컴파일러 맹글링에 묶이지 않는다).
        extern "C"
        {
            /** @brief App 이 넘긴 호스트 서브시스템 범위를 게임 서비스 조회에 연결합니다. 범위는 `unlinkGameSubsystems` 까지 살아 있어야 합니다(호스트가 소유). */
            SW_GAME_API void linkGameSubsystems( const ISubsystemLocator& hostServices );
            /** @brief 게임 서비스 로케이터의 연결을 끊습니다. 모듈을 언로드하기 전에 부릅니다. */
            SW_GAME_API void unlinkGameSubsystems();
        }

        /** @brief 지금 게임 범위입니다. 게임 인스턴스가 서기 전이나 내려간 뒤에는 nullptr 입니다. */
        SW_GAME_API SubsystemCollection* findGameScope();
        /**
         * @brief 지금 게임 범위를 겁니다(nullptr 이면 풉니다). 게임 인스턴스가 기동 · 종료에서 부른다.
         * @details 지금 범위는 프로세스에 하나이고 게임 인스턴스도 프로세스당 하나다(`GameInstance` — 호스트는 옛 인스턴스를 내린 뒤 새 것을 세운다). 그 위에 테스트 범위
         *          (`ScopedGameScope`)가 잠시 이어질 수 있으므로, 해제하는 쪽은 자기 범위가 설정돼 있을 때만 해제한다. 조회는 게임 스레드에서만 한다.
         */
        SW_GAME_API void setGameScope( SubsystemCollection* pScope );

        /** @brief 게임 수명의 찾기입니다. 지금 게임 범위(그 상위까지)에서 먼저 찾고, 없으면 호스트 서브시스템 표를 본다(`SubsystemLookup`). */
        struct GameSubsystemLookup : SubsystemLookup<GameSubsystemLookup>
        {
            static SubsystemCollection*     findCurrent() { return findGameScope(); }
            static void                     setCurrent( SubsystemCollection* pCollection ) { setGameScope( pCollection ); }
            static const ISubsystemLocator* findHost() { return internal::findHostSubsystems(); }
        };

        /** @brief 게임 서브시스템을 찾습니다. 없으면 nullptr 이므로 받는 쪽이 확인해야 합니다. 짝인 `editor::findSubsystem<T>()` · `engine::findSubsystem<T>()` 와 같은 계약이다. */
        template <typename T>
        T* findSubsystem()
        {
            return GameSubsystemLookup::find<T>();
        }

        /**
         * @brief 반드시 있어야 하는 게임 서브시스템 @p T 입니다(`findSubsystem<T>()` 와 같은 순서로 찾는다). 없으면 부른 쪽의 잘못이라 모든 구성에서 오류를 남기고 멈춥니다.
         * @details 서브시스템이 바인딩된 뒤에만 도는 경로(카탈로그 읽기, 타입 조회)가 쓴다. 없을 수 있는 곳에서는 `findSubsystem<T>()` 를 쓴다.
         */
        template <typename T>
        T& getSubsystem()
        {
            return GameSubsystemLookup::get<T>();
        }

        /** @brief 게임 창구로 지금 활성 씬을 찾습니다. 짝은 `engine::ActiveSceneUtil` 이다. */
        struct SW_GAME_API ActiveSceneUtil
        {
            /** @brief 게임 창구로 찾은 씬 매니저(`SceneSubsystem`)의 활성 씬입니다. 씬 매니저나 활성 씬이 없으면 nullptr 입니다. 짝인 `engine::ActiveSceneUtil::findActiveScene()` 와 같은 계약이다. */
            static Scene* findActiveScene();

            /** @brief 게임 창구로 찾은 활성 씬의 오브젝트 매니저입니다. 씬 매니저나 활성 씬이 없으면 nullptr 입니다. */
            static GameObjectManager* findActiveObjectManager();
        };

        /** @brief 범위를 이 객체가 사는 동안 "지금 게임 범위" 로 겁니다. 게임 인스턴스 없이 도는 테스트가 쓴다(`ScopedSubsystemCollection`). */
        using ScopedGameScope = ScopedSubsystemCollection<GameSubsystemLookup>;
    } // namespace game
} // namespace sw
