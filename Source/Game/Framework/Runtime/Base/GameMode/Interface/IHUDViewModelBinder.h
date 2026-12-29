/**
 * @file IHUDViewModelBinder.h
 * @brief 게임이 든 HUD 뷰모델을 오브젝트의 HUD 에 거는 창구입니다 — 게임 코드는 HUD 컴포넌트(UI)를 모르고 뷰모델만 들고 값을 넣습니다.
 * @details 언리얼에서 게임 코드가 값을 폰 · 플레이어 상태에 두고 HUD(클라이언트에만 있다)가 읽는 갈림과 같은 자리다(기억). 구현은 클라이언트 전용 소스
 *          (`Game/Framework/Client/HUD`)의 모듈 서브시스템이고, 전용 서버에는 없어 `GameInstanceSubsystem::findSubsystem` 이 nullptr 이다 — 값은 넣어도 보일 곳이 없다.
 *          뷰모델은 게임이 소유한다. HUD 는 빌려 쓰고, 뷰모델이 먼저 지워지면 스스로 뗀다(`IUIViewModelListener`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    class GameObject;
    class UIViewModel;

    /** @class IHUDViewModelBinder @brief HUD 뷰모델을 거는 쪽입니다. 게임 스레드에서 부릅니다. */
    class IHUDViewModelBinder
    {
    public:
        virtual ~IHUDViewModelBinder() = default;

        /**
         * @brief @p owner 의 HUD 에 @p pViewModel 을 겁니다(nullptr 이면 뗍니다). 같은 뷰모델이면 아무 일도 하지 않습니다.
         * @return 오브젝트에 HUD 가 없거나 다른 뷰모델이 이미 걸려 있으면 false 입니다(오류는 HUD 가 남긴다).
         */
        virtual bool bindHUDViewModel( GameObject& owner, UIViewModel* pViewModel ) = 0;

        /** @brief 바인더가 있으면(전용 서버에는 없다) 겁니다. 걸지 못한 까닭은 HUD 가 남긴다. */
        static void bindIfPresent( GameObject& owner, UIViewModel* pViewModel )
        {
            if ( IHUDViewModelBinder* const pBinder = GameInstanceSubsystem::findSubsystem<IHUDViewModelBinder>() )
                (void)pBinder->bindHUDViewModel( owner, pViewModel );
        }

        /**
         * @brief @p viewModel 이 없으면 만들고 @p owner 의 HUD 에 겁니다(같은 뷰모델이면 아무 일도 하지 않는다). 값은 건 뒤에 넣어도 된다(`set` 이 알린다).
         * @return 걸려 있으면 true 입니다. 전용 서버(창구 없음) · HUD 없는 오브젝트는 false 입니다.
         */
        template <typename TViewModel>
        static bool ensureBound( GameObject& owner, unique_ptr<TViewModel>& viewModel )
        {
            if ( viewModel == nullptr )
                viewModel = make_unique<TViewModel>();
            IHUDViewModelBinder* const pBinder = GameInstanceSubsystem::findSubsystem<IHUDViewModelBinder>();
            return pBinder != nullptr && pBinder->bindHUDViewModel( owner, viewModel.get() );
        }

        /** @brief @p viewModel 이 있으면 HUD 에서 먼저 떼고 지웁니다. 뷰모델을 든 컴포넌트의 `onEndPlay` 가 부른다. */
        template <typename TViewModel>
        static void release( GameObject& owner, unique_ptr<TViewModel>& viewModel )
        {
            if ( viewModel != nullptr )
                bindIfPresent( owner, nullptr );
            viewModel.reset();
        }
    };
} // namespace sw
