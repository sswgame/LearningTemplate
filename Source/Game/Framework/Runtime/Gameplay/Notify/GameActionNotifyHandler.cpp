/**
 * @file GameActionNotifyHandler.cpp
 * @brief 알림을 받은 오브젝트에게 등록된 게임 동작 하나를 부르는 처리기(`IAnimationNotifyHandler`) `GameAction` 입니다.
 * @details `<Notify name="Open" handler="GameAction" action="flag.set(gateOpen, 1)"/>`: 알림을 받은 오브젝트를 대상 · 출처로 동작을 부릅니다. 동작은 게임 상태를 바꿀 수 있어
 *          권위 있는 쪽(서버 · 혼자 하는 게임)만 부릅니다(언리얼 AnimNotify 의 `HasAuthority`, `HitWindow` 의 맞음 전달과 같은 규칙). 모두에게 보일 연출은 `Cue` 입니다.
 */
#include "pch.h"

#include "Engine/Animation/Notify/AnimationNotifyCatalog.h"
#include "Engine/Animation/Notify/AnimationNotifyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

namespace sw
{
    namespace
    {
        /** @class GameActionNotifyHandler @brief 알림을 받은 오브젝트에게 등록된 게임 동작 하나를 부릅니다. */
        class GameActionNotifyHandler final : public IAnimationNotifyHandler
        {
        public:
            string_view                                      getEntryName() const override { return "GameAction"; }
            vector_reference<const AnimationNotifyParamDesc> getParams() const override { return vector_reference<const AnimationNotifyParamDesc>{ kArrParam }; }
            void                                             onNotify( Context& context ) const override
            {
                if ( MeleeHit::getProcessAuthority() != MeleeHitAuthority::Authority )
                    return;
                static const hashed_string s_action( kParamAction );
                const GameActionCall&      call = context._entry.getActionParam( s_action );
                record( context, hashed_string( call.getName() ), context._component.findSocketWorldPosition( hashed_string{} ), context._owner.getObjectID(), context._fired._phase );
                PlayerConditions::invokeForPlayer( context._owner, context._owner.getManager(), vector<GameActionCall>{ call } );
            }

        private:
            static constexpr const utf8*              kParamAction = "action";
            static constexpr AnimationNotifyParamDesc kArrParam[]  = {
                { kParamAction, AnimationNotifyParamType::Action, true },
            };
        };
        SW_STATIC_REGISTRATION( GameActionNotifyHandler, GameAction, );
    } // namespace
} // namespace sw
