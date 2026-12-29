/**
 * @file HubReplyState.h
 * @brief 온라인 창구(캐시 상점 · 거래소 · 채널)가 낸 요청의 답이 남기는 상태입니다. 화면의 안내 줄과 감시 값 `Hub.CashShopLastReply` 가 읽습니다.
 * @details 답은 이 상태를 약한 참조로 잡는다 — 컴포넌트가 먼저 사라지면 끊긴다. 판정은 서버 없이 테스트한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ChannelSettings.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 바꾸는 요청의 마지막 결과와 새로 고침(지갑 · 내역 · 거래소 · 채널 목록)의 거절입니다. */
    REFLECT( DevReflect )
    struct HubReplyState
    {
        REFLECT_BODY( DevReflect );
        string _lastResult{};     ///< 마지막 바꾸는 요청의 결과 이름(`Ok` · 업무 결과 · 공통 오류). 비면 알릴 것이 없다
        string _refreshRefusal{}; ///< 새로 고침의 읽기 요청이 거절된 까닭(공통 오류 이름). 비면 거절이 없다
        uint32 _replyCount{ 0 };  ///< 보이는 줄이 바뀌는 답마다 올라 화면이 줄을 다시 만든다

        /** @brief 새로 고침을 새로 냅니다. 앞 새로 고침의 거절은 지웁니다. */
        void beginRefresh() { _refreshRefusal.clear(); }
        /** @brief 바꾸는 요청의 답입니다. 이 답이 마지막 요청이 되므로 앞 새로 고침의 거절은 지웁니다. */
        void recordResult( string_view resultName )
        {
            _lastResult.assign( resultName.data(), resultName.size() );
            _refreshRefusal.clear();
            ++_replyCount;
        }
        /** @brief 채널 옮기기의 답입니다. `Ok` · `Queued`(대기열에 섰다)는 거절이 아니라 앞 까닭을 지웁니다. */
        void recordChannelMove( uint16 errorCode, ChannelResult result )
        {
            if ( errorCode != OnlineError::kOk )
                recordResult( OnlineError::getName( errorCode ) );
            else if ( result == ChannelResult::Ok || result == ChannelResult::Queued )
                recordResult( string_view{} );
            else
                recordResult( EnumNameCache::getEnumName( result ) );
        }
        /** @brief 안내 줄에 적을 이름입니다. 새로 고침이 거절됐으면 그 까닭이 마지막 결과보다 앞섭니다(보이는 잔액 · 목록이 낡았다). 비면 줄이 없습니다. */
        const string& getShownResult() const { return _refreshRefusal.empty() ? _lastResult : _refreshRefusal; }

        /**
         * @brief 읽기 요청을 보냅니다. 받은 값은 키트 클라이언트의 훅이 캐시에 넣고, 거절이면 까닭을 남겨 화면이 보입니다.
         * @details 답을 받지 않고 보내면 거절(빈도 제한 · 서버 내려감)이 사라져 낡은 잔액 · 목록이 까닭 없이 그대로 보인다.
         */
        template <typename TKey, typename TClient>
        static void sendRead( TClient& client, const typename TClient::template MethodOf<TKey>::Request& request, const weak_ptr<HubReplyState>& weakState )
        {
            const auto onReply = [weakState]( const OnlineResult<typename TClient::template MethodOf<TKey>::Reply>& result )
            {
                const shared_ptr<HubReplyState> state = weakState.lock();
                if ( state != nullptr && result._errorCode != OnlineError::kOk )
                    state->recordRefreshRefusal( OnlineError::getName( result._errorCode ) );
            };
            (void)client.template call<TKey>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<typename TClient::template MethodOf<TKey>::Reply>, onReply ) );
        }

    private:
        /** @brief 읽기 요청이 거절됐습니다. 받아들여진 답은 키트 클라이언트가 캐시에 넣으므로 여기 오지 않습니다. */
        FUNCTION( TestCallable )
        void recordRefreshRefusal( string_view errorName )
        {
            _refreshRefusal.assign( errorName.data(), errorName.size() );
            ++_replyCount;
        }
    };
} // namespace sw
