/**
 * @file CueNotifyHandler.cpp
 * @brief 알림을 게임플레이 큐 연출로 내는 처리기(`IAnimationNotifyHandler`) `Cue` 입니다.
 * @details `<Notify name="Trail" handler="Cue" cue="cue.weapon.trail" socket="blade"/>`: 길이 없는 알림은 큐를 한 번 내고, 구간 알림은 시작에서 내어 끝(클립이 끊겨도)에서
 *          끕니다. 연출 여러 벌은 큐의 항목이 맡습니다. 큐는 게임 층이 아는 것이라 엔진의 처리기 모음(`AnimationNotifyCatalog.cpp`)에 두지 않습니다.
 */
#include "pch.h"

#include "Core/Log/LogOnce.h"

#include "Engine/Animation/Core/IAnimationPlayable.h"
#include "Engine/Animation/Notify/AnimationNotifyCatalog.h"
#include "Engine/Animation/Notify/AnimationNotifyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Interface/IAbilityCueSink.h"

namespace sw
{
    namespace
    {
        /** @class CueNotifyHandler @brief 알림을 게임플레이 큐로 냅니다. 구간 알림의 큐는 그 구간이 쥡니다. */
        class CueNotifyHandler final : public IAnimationNotifyHandler
        {
        public:
            string_view                                      getEntryName() const override { return "Cue"; }
            vector_reference<const AnimationNotifyParamDesc> getParams() const override { return vector_reference<const AnimationNotifyParamDesc>{ kArrParam }; }
            bool                                             supportsState() const override { return true; }
            void                                             onNotify( Context& context ) const override { send( context, ActiveEffectHandle{}, true ); }
            void                                             onNotifyBegin( Context& context ) const override { send( context, makeHold( context ), true ); }
            void                                             onNotifyEnd( Context& context ) const override { send( context, makeHold( context ), false ); }

        private:
            static constexpr const utf8* kParamCue    = "cue";
            static constexpr const utf8* kParamSocket = "socket";

            /** @brief 구간이 큐를 쥐는 핸들입니다. 구간은 (재생할 것, 알림 번호)로 가려지고 시작과 끝이 같은 값입니다(산 객체의 주소는 아래 47 비트에서 갈린다). */
            static ActiveEffectHandle makeHold( const Context& context )
            {
                const uint64 source = reinterpret_cast<uint64>( context._fired._pSource );
                return ActiveEffectHandle{ AbilityCueTarget::kActionHoldBit | ( source << 16 ) | ( context._fired._eventIndex & 0xFFFFu ) };
            }

            static void send( Context& context, ActiveEffectHandle hold, bool bPresent )
            {
                static const hashed_string s_cue( kParamCue );
                static const hashed_string s_socket( kParamSocket );
                const float3               position = context._component.findSocketWorldPosition( context._entry.getNameParam( s_socket ) );
                const vector<TagID>&       listCue  = context._entry.getTagsParam( s_cue ).getTags();
                for ( const TagID cue : listCue )
                {
                    record( context, hashed_string( cue.getString() ), position, 0, context._fired._phase );
                }
                GameObjectManager* const pManager = context._owner.getMutableManager();
                IAbilityCueSink* const   pSink    = GameInstanceSubsystem::findSubsystem<IAbilityCueSink>(); // 전용 서버는 창구가 없다
                const AbilityCatalog*    pCatalog = pSink != nullptr ? GameInstanceSubsystem::findSubsystem<const AbilityCatalog>() : nullptr;
                if ( pManager == nullptr || pCatalog == nullptr )
                    return;
                const AbilityCueTarget target{ context._owner.getHandle(), position, hold };
                for ( const TagID cue : listCue )
                {
                    const AbilityCueDef* const pCueDef = pCatalog->findCue( cue );
                    if ( pCueDef == nullptr )
                    {
                        SW_LOG_ERROR_ONCE_FOR_ID( "AnimationNotify.CueNotFound", string_view( cue.getString() ), "알림 '%#' 이 부르는 게임플레이 큐 '%#' 가 카탈로그에 없다", context._entry._notify.c_str(),
                                                  cue.getString() );
                        continue;
                    }
                    if ( bPresent )
                        pSink->presentCue( *pManager, *pCueDef, target );
                    else
                        pSink->stopCue( *pManager, *pCueDef, target );
                }
            }

            static constexpr AnimationNotifyParamDesc kArrParam[] = {
                {   kParamCue, AnimationNotifyParamType::Tags,  true},
                {kParamSocket, AnimationNotifyParamType::Name, false},
            };
        };
        SW_STATIC_REGISTRATION( CueNotifyHandler, Cue, );
    } // namespace
} // namespace sw
