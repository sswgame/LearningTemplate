/**
 * @file IGameplayContextSource.h
 * @brief 엔진이 조건식(`ConditionExpr`)을 평가할 때 대상의 칸을 채우는 게임 층 창구입니다.
 * @details 태그 · 깃발 · 플레이어 상태의 칸 형식은 게임 층의 것이라 엔진은 만들 수 없다. 게임 층이 `SW_MODULE_PROVIDER( Engine, … )` 로 올리고
 *          엔진은 `engine::EngineScopeUtil::findSubsystem<IGameplayContextSource>()` 로 찾는다. 없으면(게임 모듈 없는 실행) 빈 문맥으로 평가한다.
 */
#pragma once

namespace sw
{
    class GameObject;
    class GameplayContext;

    /** @class IGameplayContextSource @brief 대상 하나의 조건 문맥을 채웁니다. 게임 스레드에서 틱 밖에 부릅니다. */
    class IGameplayContextSource
    {
    public:
        IGameplayContextSource()                                           = default;
        virtual ~IGameplayContextSource()                                  = default;
        IGameplayContextSource( const IGameplayContextSource& )            = delete;
        IGameplayContextSource& operator=( const IGameplayContextSource& ) = delete;

        /** @brief @p subject 가 주체인 칸을 @p outContext 에 채웁니다. */
        virtual void fillSubjectContext( const GameObject& subject, GameplayContext& outContext ) const = 0;
    };
} // namespace sw
