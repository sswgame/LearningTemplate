/**
 * @file HubOnlineDevContext.h
 * @brief 허브 온라인 개발 명령 · 감시 값(`hub.online.*` · `Hub.*`)이 함께 쓰는 세션 · 흐름 찾기입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 * @details 이 폴더의 클라이언트 명령 `.cpp` 와 서버 명령(`Server/Dev/OnlineSelfMailDevCommands.cpp`)이 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

namespace sw
{
    /** @brief 게임 범위의 온라인 세션과 허브 흐름을 찾는 개발 도우미입니다. */
    struct HubOnlineDevContext
    {
        /** @brief 세션 · 흐름이 없을 때의 명령 답입니다. */
        static constexpr const utf8* kNoGameReply = "hub.online: no Hub game instance";

        /** @brief 게임 범위의 세션과 흐름입니다. 하나라도 없으면 false 이고 부르는 쪽이 `kNoGameReply` 로 답한다. */
        [[nodiscard]] static bool tryGetContext( OnlineSessionSubsystem*& pOutSession, HubOnlineFlow*& pOutFlow )
        {
            pOutSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
            pOutFlow    = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
            return pOutSession != nullptr && pOutFlow != nullptr;
        }

        /** @brief 흐름에서 값(수 · bool · 열거 · 글) 하나를 읽는 감시 값입니다(`SW_AUTOMATION_WATCH`). @p TGetter 는 인자 없는 const 게터이거나 `f( const HubOnlineFlow& )` 입니다. 흐름이 없으면 값이 없다. */
        template <auto TGetter>
        [[nodiscard]] static bool readFlowGetter( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const HubOnlineFlow* const pFlow = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
            if ( pFlow == nullptr )
                return false;
            outValue.setValue( std::invoke( TGetter, *pFlow ) );
            return true;
        }

        /** @brief 온라인 세션(키트 클라이언트의 캐시)에서 값 하나를 읽는 감시 값입니다. @p TGetter 는 `f( const OnlineSessionSubsystem& )` 입니다. 세션이 없으면 값이 없다. */
        template <auto TGetter>
        [[nodiscard]] static bool readSessionGetter( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
        {
            const OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
            if ( pSession == nullptr )
                return false;
            outValue.setValue( std::invoke( TGetter, *pSession ) );
            return true;
        }

        /** @brief 흐름이 마지막으로 받은 서비스 답을 읽는 감시 값입니다. 실패면 `OnlineError` 이름, 아니면 결과 열거 이름이다(`SW_AUTOMATION_QUERY_WATCH`). @p TGetter 는 `readFlowGetter` 와 같습니다. */
        template <auto TGetter>
        [[nodiscard]] static bool readFlowResult( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
        {
            const HubOnlineFlow* const pFlow = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
            if ( pFlow == nullptr )
                return false;
            const auto& result = std::invoke( TGetter, *pFlow );
            if ( result.isFailed() )
                outValue.setText( OnlineError::getName( result._errorCode ) );
            else
                outValue.setEnum( result._result );
            return true;
        }
    };
} // namespace sw
