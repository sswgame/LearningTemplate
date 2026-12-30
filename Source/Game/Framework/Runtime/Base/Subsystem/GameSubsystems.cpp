#include "pch.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    // GameFramework 의 Runtime · Client 글(엔진 현지화 폴더의 `kits/game_framework/`) — 이 모듈이 올라온 동안 조회 사슬에 든다(언리얼 플러그인 현지화 타깃)
    SW_STATIC_REGISTRATION( LocalizationModuleProject, GameFrameworkText, "common/localization/kits/game_framework/game_framework.locproject.xml" );

    namespace
    {
        /** @brief App 이 넘긴 호스트 서브시스템 범위와 지금 게임 범위입니다. GameFramework.dll 의 정적이라 게임 · 키트 이미지보다 오래 산다. */
        struct GameSubsystemState
        {
            const ISubsystemLocator* _pHostSubsystems{ nullptr };
            SubsystemCollection*     _pGameScope{ nullptr };
        };

        GameSubsystemState s_gameSubsystemState{};

        /**
         * @class GameVisibleEngineLocator
         * @brief 호스트 범위를 받지 못한 실행의 게임 창구입니다 — 엔진 범위를 위로 올라가며 찾되 `HostOnly` 로 등록한 칸은 내주지 않는다.
         * @details 묶인 게임 모듈의 범위는 `GameVisible` 칸만 건다(`engine::EngineRegistrationList::linkModuleSubsystems`). 폴백이 엔진 범위를 그대로 보이면 묶인 실행에서 nullptr 인 서비스를
         *          테스트 · 체인 단계 사이(앞 단계가 묶기를 푼 뒤)에서만 찾아 결함이 가려진다(작업 풀 `TaskSubsystem` 가 그랬다). 노출 규칙을 두 길에서 같게 둔다.
         */
        class GameVisibleEngineLocator final : public ISubsystemLocator
        {
        public:
            void* findInScope( uint64 typeHash ) const override
            {
                if ( engine::EngineScopeUtil::getRegistrationList().isHostOnlySubsystem( typeHash ) )
                    return nullptr;
                for ( const ISubsystemLocator* pScope = engine::EngineScopeUtil::getEngineSubsystems(); pScope != nullptr; pScope = pScope->getParentScope() )
                {
                    void* const pFound = pScope->findInScope( typeHash );
                    if ( pFound != nullptr )
                        return pFound;
                }
                return nullptr;
            }
            const ISubsystemLocator* getParentScope() const override { return nullptr; } // 상위 범위는 `findInScope` 가 이미 걸었다
        };

        const GameVisibleEngineLocator s_gameVisibleEngineLocator{};
    } // namespace

    void GameInstanceSubsystem::linkGameSubsystems( const ISubsystemLocator& hostServices )
    {
        // 카탈로그의 공유 캐시는 그 카탈로그를 가진 모듈(GameFramework · 키트 · 게임)의 모듈 서브시스템이 서며 에셋 캐시 레지스트리에 스스로 오른다(`SW_MODULE_SHARED_ASSET_CACHE`).
        s_gameSubsystemState._pHostSubsystems = &hostServices;
    }

    void GameInstanceSubsystem::unlinkGameSubsystems()
    {
        s_gameSubsystemState._pHostSubsystems = nullptr;
    }

    SubsystemCollection* GameInstanceSubsystem::findGameScope()
    {
        return s_gameSubsystemState._pGameScope;
    }

    void GameInstanceSubsystem::setGameScope( SubsystemCollection* pScope )
    {
        s_gameSubsystemState._pGameScope = pScope;
    }

    const ISubsystemLocator* GameInstanceSubsystem::findHostSubsystems()
    {
        // 호스트가 게임 서비스를 묶지 않은 실행(쿠커 · 테스트 하네스 · 체인 단계 사이)은 엔진 범위를 보되, 묶인 게임 모듈과 같은 노출 규칙으로 거른다.
        if ( s_gameSubsystemState._pHostSubsystems == nullptr )
            return engine::EngineScopeUtil::getEngineSubsystems() != nullptr ? &s_gameVisibleEngineLocator : nullptr;
        return s_gameSubsystemState._pHostSubsystems;
    }

    namespace game
    {
        Scene* ActiveSceneUtil::findActiveScene()
        {
            const SceneSubsystem* const pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
            return pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
        }

        GameObjectManager* ActiveSceneUtil::findActiveObjectManager()
        {
            const SceneSubsystem* const pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
            return pSceneManager != nullptr ? pSceneManager->findActiveObjectManager() : nullptr;
        }
    } // namespace game
} // namespace sw
