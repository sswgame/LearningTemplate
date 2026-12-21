#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    void ServerDirectoryClient::onPush( ServerDirectoryMethod::Status, const ServerDirectoryStatus& body )
    {
        // 상태는 호출 응답 콜백이 받아 쓴다. 푸시는 보관하지 않는다.
        (void)body;
    }
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_CLIENT( ServerDirectoryClient );
} // namespace sw
