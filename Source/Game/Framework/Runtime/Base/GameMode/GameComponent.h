/**
 * @file GameComponent.h
 * @brief 게임 모드(`GameModeComponent`)를 핸들로 보는 뷰 · 컨트롤러 컴포넌트의 베이스입니다.
 * @details 게임 모드를 읽는 컴포넌트의 `_gameMode` 칸 · 매니저 찾기 · `resolve` 를 한 곳에 둔다. 언리얼의 `GetWorld()->GetAuthGameMode<T>()` 자리다(비교는 기억에 의존한다).
 *          리플렉션이 템플릿 기반을 다루지 못해(`REFLECT` 형식은 템플릿 인자로 칸을 낼 수 없다) 게임 모드 형식은 찾을 때 받는다. 칸 이름 `_gameMode` 가 씬 · 프리팹의 키이므로 바꾸지 않는다.
 *          다른 기반을 잇는 형식(`AIControllerComponent` 파생)은 다중 상속을 하지 않고 `GameModeComponent::resolve` 를 그대로 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class GameComponent
     * @brief 게임 모드가 있는 오브젝트의 핸들을 들고, 매 프레임 찾아 씁니다. 포인터를 보관하지 않습니다(게임 모드가 먼저 사라질 수 있다).
     * @details 언리얼 `UGameFrameworkComponent` 자리다. 이름 앞머리는 이 형식이 놓인 Game 층 이름을 쓴다.
     */
    REFLECT( Abstract, Category = "Framework", DisplayName = "Game Mode Bound", Tooltip = "Base of the components that read a game mode through a handle" )
    class SW_GAME_API GameComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit GameComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        GameObjectHandle getGameMode() const { return _gameMode; }

        /**
         * @brief 칸의 오브젝트에 붙은 @p TGameMode 를 @p manager 에서 쓰기로 찾습니다. 없으면 nullptr 입니다.
         * @details 틱 밖(게임 스레드 · 서버 걸음 · 개발 명령)에서 게임 모드를 바꾸는 쪽이 쓴다. 틱 안의 읽기는 `findGameMode` 다(남 읽기의 길).
         */
        template <typename TGameMode, typename TManager>
        TGameMode* findMutableGameMode( TManager& manager ) const
        {
            auto* pObject = manager.resolveGameObject( _gameMode );
            return pObject != nullptr ? pObject->template getComponent<TGameMode>() : nullptr;
        }

    protected:
        /**
         * @brief 칸의 오브젝트에 붙은 @p TGameMode 입니다. 오브젝트 · 매니저 · 게임 모드가 없으면 nullptr 입니다.
         * @details 읽기 매니저만 쓴다. 틱에서 부르고, 쓰기 매니저는 틱 단언에 걸린다.
         */
        template <typename TGameMode>
        const TGameMode* findGameMode() const
        {
            const GameObjectManager* pManager = findManager();
            return pManager != nullptr ? GameModeComponent::resolve<TGameMode>( *pManager, _gameMode ) : nullptr;
        }

        /** @brief 따르는 게임 모드의 오브젝트를 정합니다. 스폰한 게임 모드가 부르거나 씬 데이터(PROPERTY)가 적습니다. */
        void linkGameMode( GameObjectHandle gameMode ) { _gameMode = gameMode; }

    private:
        friend struct GameComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        PROPERTY( Category = "Game Mode", DisplayName = "Game Mode", Tooltip = "Object with the game's game mode component" )
        GameObjectHandle _gameMode{};
    };
} // namespace sw
