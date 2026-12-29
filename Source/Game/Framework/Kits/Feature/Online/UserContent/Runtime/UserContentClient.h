/**
 * @file UserContentClient.h
 * @brief UserContent 키트의 클라이언트입니다. 요청은 `call<UserContentUploadMethod>( request, onReply )` 이고, 이 클래스는 마지막 첫 쪽 목록을 보관합니다.
 * @details 커서 없는 목록 응답이 캐시를 바꾸고, 지우기가 성공하면 그 줄을 뺀다. 받은 바이트는 캐시에 두지 않는다 — 부른 쪽이 그 종류의 읽기로 검사해 쓴다.
 *          요청 · 응답 규칙은 `OnlineProtocolClient` 에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Runtime/UserContentProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    /**
     * @class UserContentClient
     * @brief UserContent 클라이언트입니다.
     */
    class SW_KIT_API UserContentClient final : public OnlineProtocolClient<UserContentClient, UserContentProtocol>
    {
    public:
        UserContentClient();

        /** @brief 마지막 첫 쪽 목록(최근 것부터)에 그 뒤의 지우기를 반영한 것입니다. 종류는 그 목록 요청의 것입니다. */
        const vector<UserContentView>& getViews() const { return _listContent; }

        // OnlineProtocolClient 의 훅 — 캐시를 고치는 메서드만 오버로드한다
        using OnlineProtocolClient::onCallSucceeded;
        void onCallSucceeded( NetMessageKey<UserContentListMethod>, const UserContentListRequest& request, const UserContentListReply& reply );
        void onCallSucceeded( NetMessageKey<UserContentDeleteMethod>, const UserContentKeyRequest& request, const UserContentResultReply& reply );
        // OnlineClientService — 내 것 표시(`_bMine`)가 계정마다 다르다
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override { _listContent.clear(); }

    private:
        vector<UserContentView> _listContent;
    };
} // namespace sw
